#include "lsp/completion.h"
#include "lsp/symbol_resolution.h"
#include "lsp/symbol_utils.h"
#include "lsp/fuzzy_match.h"
#include "lsp/sv_keywords.h"
#include "lsp/sv_builtin_methods.h"
#include <algorithm>
#include <functional>
#include <map>
#include <optional>
#include <cstdio>
#include <set>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace {

// A completion candidate, independent of its source (a DB symbol row or a
// synthetic SV keyword) -- lets keyword and symbol candidates share one
// fuzzy-score/sort/build pipeline.
struct Candidate {
    std::string              name;
    lsp::CompletionItemKind  kind;
    std::string              detail; // empty = omit item.detail
    std::optional<SymbolRow> row{};  // the DB symbol, for resolve's `data`
    int                      rank = 0; // lower sorts first, before the score
};

// What the formals of the classes candidates were reached through stand
// for, by the scope a member is declared in (classMemberBindings; plan.md
// §6.45 leftover). Computed only when an item kept needs it: walking the
// class chain costs more than the rest of a typical completion.
using ScopeBindings = std::map<std::string, TypeBindings>;
using Binder        = std::function<ScopeBindings()>;

// One candidate per (name, kind): an extern method's prototype and its
// out-of-class body are both visible inside the class (plan.md §6.30 step
// D), and a shadowed name would otherwise be offered once per scope.
// Constructor rows are skipped: `obj.new` isn't legal, and the `new`
// keyword is already offered where it is. A forward typedef is offered
// only when no other row has its name. Blocks are offered only with
// `namedBlocks` (after a module or block receiver: `u_sub.g_blk.w`), and
// then only named ones -- an unnamed block's "@<line>.<col>" can't be
// written.
std::vector<Candidate> candidatesFromRows(const std::vector<SymbolRow>& rows,
                                          bool namedBlocks = false)
{
    std::vector<Candidate> out;
    out.reserve(rows.size());
    std::set<std::string> declared;
    for (auto& row : rows)
        if (!isForwardTypedef(row)) declared.insert(row.name);
    std::set<std::pair<std::string, std::string>> seen;
    for (auto& row : rows)
        if (!(row.kind == "Function" && row.name == "new") &&
            (row.kind != "Block" || (namedBlocks && row.name.rfind('@', 0) != 0)) &&
            !(isForwardTypedef(row) && declared.count(row.name)) &&
            seen.emplace(row.name, row.kind).second)
            out.push_back({row.name, completionKindFor(row), displayDetail(row), row});
    return out;
}

// Legal keywords at `scopeKind` (a SymbolDatabase::scopeKindAtPosition()
// result) as candidates, for merging into the non-dot completion pool.
std::vector<Candidate> candidatesFromKeywords(const std::string& scopeKind)
{
    const unsigned bit = contextBitFor(scopeKind);
    std::vector<Candidate> out;
    for (const auto& kw : SV_KEYWORDS) {
        if (kw.contexts & bit)
            out.push_back({std::string(kw.text), lsp::CompletionItemKind::Keyword, ""});
    }
    return out;
}

std::vector<Candidate> candidatesFromMethods(std::span<const BuiltinMethod> methods)
{
    std::vector<Candidate> out;
    out.reserve(methods.size());
    for (auto& m : methods)
        out.push_back({std::string(m.name), m.kind, std::string(m.detail)});
    return out;
}

// Filters and (when `fuzzyEnabled`) ranks `candidates` against `prefix`,
// then builds the LSP item list. With no prefix every candidate stays in,
// unranked, regardless of `fuzzyEnabled`. Returns nullptr if `candidates`
// is empty, or if every candidate fails to match a non-empty prefix.
//
// `fuzzyEnabled` (plan.md §6.11): true (default, today's unchanged
// behavior) fuzzy-filters via `fuzzyScore` (subsequence match, typo/skip
// tolerant) and sorts by descending score. false restores the pre-fuzzy
// semantics §3.6 documents as the prior state: a strict, case-sensitive
// prefix filter (`compare(0, prefix.size(), prefix) != 0` to reject), no
// re-sort (candidate/DB order preserved), no `sortText` assigned -- a real
// fuzzy match can legitimately score low, which isn't the same thing as
// "no ranking should apply", so this is a distinct code path rather than a
// special-cased score threshold.
// A completion list's argument list past this many bytes is cut with `…`
// (plan.md §6.46 S3).
constexpr size_t kMaxLabelParams = 60;

std::string cutParamList(const std::string& list)
{
    if (list.size() <= kMaxLabelParams) return list;
    size_t n = kMaxLabelParams - 4;
    while (n > 0 && (static_cast<unsigned char>(list[n]) & 0xC0) == 0x80) --n; // UTF-8
    return list.substr(0, n) + "…)";
}

bool isCallableRow(const SymbolRow& row) { return row.kind == "Function" || row.kind == "Task"; }

std::string qualifiedName(const SymbolRow& row)
{
    return row.scope.empty() ? row.name : row.scope + "::" + row.name;
}

// `labelDetails` (the client's labelDetailsSupport): a Function/Task item
// gets its argument list there and keeps its return type in `detail`
// (plan.md §6.46 S3); without it, `detail` is the whole signature line.
// The ports of every item kept come from one portsOfScopes call. When an
// item kept is declared in a class with type parameters, `binder`'s
// bindings are substituted in both, and the ones used travel in
// `data.bindings` for resolve.
lsp::TextDocument_CompletionResult buildCompletionItems(
    SymbolDatabase& db, const std::vector<Candidate>& candidates, const std::string& prefix,
    bool fuzzyEnabled, bool labelDetails, const Binder& binder = {})
{
    if (candidates.empty()) return nullptr;

    struct Scored { const Candidate* candidate; int score; };
    std::vector<Scored> scored;
    scored.reserve(candidates.size());
    for (auto& c : candidates) {
        int score = 0;
        if (!prefix.empty()) {
            if (fuzzyEnabled) {
                auto s = fuzzyScore(c.name, prefix);
                if (!s) continue;
                score = *s;
            } else if (c.name.compare(0, prefix.size(), prefix) != 0) {
                continue;
            }
        }
        scored.push_back({&c, score});
    }
    if (scored.empty()) return nullptr;

    // A rank (plan.md §6.44 S5) groups before the score does, and needs a
    // sortText even with no prefix: clients sort by label otherwise.
    const bool ranked = std::any_of(scored.begin(), scored.end(),
                                    [](const Scored& s) { return s.candidate->rank != 0; });
    if (fuzzyEnabled) {
        std::sort(scored.begin(), scored.end(), [](const Scored& a, const Scored& b) {
            if (a.candidate->rank != b.candidate->rank)
                return a.candidate->rank < b.candidate->rank;
            if (a.score != b.score) return a.score > b.score;
            return a.candidate->name < b.candidate->name;
        });
    } else if (ranked) {
        std::stable_sort(scored.begin(), scored.end(), [](const Scored& a, const Scored& b) {
            return a.candidate->rank < b.candidate->rank;
        });
    }

    std::vector<std::string> callableScopes;
    for (const auto& sc : scored)
        if (sc.candidate->row && isCallableRow(*sc.candidate->row))
            callableScopes.push_back(qualifiedName(*sc.candidate->row));
    const auto ports = callableScopes.empty()
                           ? std::unordered_map<std::string, std::vector<SymbolRow>>{}
                           : db.portsOfScopes(callableScopes);
    static const std::vector<SymbolRow> noPorts;

    ScopeBindings scopeBindings;
    if (binder) {
        std::vector<std::string> scopes;
        for (const auto& sc : scored)
            if (sc.candidate->row && !sc.candidate->row->scope.empty())
                scopes.push_back(sc.candidate->row->scope);
        if (!scopes.empty() && !db.scopesWithTypeParameters(scopes).empty())
            scopeBindings = binder();
    }

    lsp::Array<lsp::CompletionItem> items;
    items.reserve(scored.size());
    for (size_t i = 0; i < scored.size(); ++i) {
        const auto& c = *scored[i].candidate;

        lsp::CompletionItem item;
        item.label = c.name;
        item.kind  = c.kind;
        std::vector<std::pair<std::string, std::string>> used;
        static const TypeBindings noBindings;
        const auto bit = c.row ? scopeBindings.find(c.row->scope) : scopeBindings.end();
        const TypeBindings& bindings = bit == scopeBindings.end() ? noBindings : bit->second;
        std::string detail = substituteFormals(c.detail, bindings, &used);
        if (c.row && isCallableRow(*c.row)) {
            const auto it = ports.find(qualifiedName(*c.row));
            CallableSignature sig = callableSignature(*c.row, it == ports.end() ? noPorts : it->second);
            sig.ret = substituteFormals(sig.ret, bindings, &used);
            for (auto& p : sig.params) p = substituteFormals(p, bindings, &used);
            if (labelDetails)
                item.labelDetails = lsp::CompletionItemLabelDetails{.detail = cutParamList(paramList(sig))};
            else
                detail = signatureLine(sig);
        }
        if (!detail.empty())
            item.detail = std::move(detail);
        if (c.row) {
            lsp::json::Object data;
            data["path"]  = lsp::json::String(c.row->filePath);
            data["line"]  = lsp::json::Integer(c.row->line);
            data["col"]   = lsp::json::Integer(c.row->col);
            data["kind"]  = lsp::json::String(c.row->kind);
            data["scope"] = lsp::json::String(c.row->scope);
            if (!used.empty()) {
                lsp::json::Object b;
                for (auto& [formal, actual] : used) b[formal] = lsp::json::String(actual);
                data["bindings"] = lsp::json::Value(std::move(b));
            }
            item.data = lsp::json::Value(std::move(data));
        }
        if ((fuzzyEnabled && !prefix.empty()) || ranked) {
            // Zero-padded rank so clients that re-sort by sortText (rather
            // than trusting response order) preserve our fuzzy ranking.
            char buf[24];
            std::snprintf(buf, sizeof(buf), "%05zu", i);
            item.sortText = std::string(buf);
        }
        items.push_back(std::move(item));
    }

    return items;
}

// The members of class `classScope` (qualified; `$unit::C` for a top-level
// one) and its `extends` ancestors that a cursor inside `cursorClasses`
// (enclosingClassScopesAt) may name, nearest declaration of each name only.
// `seenNames` gets every member name, accessible or not. nullopt when
// `classScope` isn't a class. Shared by `obj.` and `C::` completion.
//
// Access (LRM 8.18): a `local` member is reachable only from inside its own
// class, a `protected` one from its class or a subclass. A nested class has
// its containing class's access rights (LRM 8.23), so every enclosing class
// counts. Applied after the first-name-wins dedup: if the nearest `x` up the
// chain is inaccessible, `obj.x` names it all the same, so a farther `x`
// isn't offered in its place.
// Every class scope on the cursor's class hierarchy: each enclosing class
// (`cursorClasses`) and its `extends` ancestors.
std::unordered_set<std::string> cursorHierarchy(SymbolDatabase& db,
                                                const std::vector<std::string>& cursorClasses,
                                                const std::string& curPath)
{
    std::unordered_set<std::string> scopes;
    for (const auto& cls : cursorClasses)
        for (auto& scope : db.baseClassChain(cls.find("::") == std::string::npos
                                                 ? "$unit::" + cls : cls, curPath))
            scopes.insert(std::move(scope));
    return scopes;
}

std::optional<std::vector<SymbolRow>> accessibleClassMembers(
    SymbolDatabase& db, const std::string& classScope, const std::string& curPath,
    const std::vector<std::string>& cursorClasses, std::unordered_set<std::string>& seenNames)
{
    const auto chain = db.baseClassChain(classScope, curPath);
    if (chain.empty()) return std::nullopt;

    const auto protectedVisible = cursorHierarchy(db, cursorClasses, curPath);
    auto accessible = [&](const std::string& scope, const std::string& access) {
        if (access == "local")
            return std::find(cursorClasses.begin(), cursorClasses.end(), scope) !=
                   cursorClasses.end();
        if (access == "protected") return protectedVisible.count(scope) > 0;
        return true;
    };

    std::vector<SymbolRow> memberRows;
    for (auto& scope : chain) {
        const auto access = db.memberAccess(scope);
        for (auto& row : db.findSymbolsInScope(scope)) {
            if (!seenNames.insert(row.name).second) continue;
            const auto it = access.find(row.name);
            if (it == access.end() || accessible(scope, it->second)) memberRows.push_back(row);
        }
    }
    return memberRows;
}

// What `A::B::` offers (plan.md §6.44 S1), or nullopt when the qualifier
// names nothing -- never the bare-name list, which would be wrong rather
// than empty.
//   - `std::` -- the built-in package's items (no DB rows);
//   - `$unit::` -- compilation-unit declarations (the top level, minus
//     design units and packages, which live in their own name spaces);
//   - a package -- its own declarations (26.3: `p::x` never reaches what
//     `p` imports);
//   - a class -- its and its ancestors' members, access applied as for
//     `obj.` (no built-in methods: `randomize` and friends are instance
//     methods). From outside the class's hierarchy only what 8.23 allows
//     there (§6.44 S2): `static` properties and methods, and types,
//     parameters and enum constants. From inside it (the class itself, a
//     subclass, a class nested in either), every accessible member:
//     `Base::method()` calls the base version.
// The methods an out-of-block body may define (plan.md §6.44 S5; LRM 8.24):
// `classScope`'s own prototypes (not an ancestor's), Function rows (with
// `new`) after `function`, Task rows after `task`. A prototype is a leaf row
// (endLine 0: extern, pure virtual, `extern function new`); a name with no
// prototype is defined in the class and can't be defined again. A name with
// no body row yet ranks first, the rest after it: a body may be in a file
// not compiled yet, so none are hidden. Pure virtual prototypes can't be
// told from extern ones and are offered too.
std::vector<Candidate> candidatesForOutOfBlockBody(SymbolDatabase& db,
                                                   const std::string& classScope,
                                                   const std::string& keyword)
{
    const std::string kind = keyword == "task" ? "Task" : "Function";
    std::vector<SymbolRow> prototypes;
    std::unordered_set<std::string> bodies;
    for (auto& row : db.findSymbolsInScope(classScope)) {
        if (row.kind != kind) continue;
        if (row.endLine == 0) prototypes.push_back(std::move(row));
        else bodies.insert(row.name);
    }
    std::vector<Candidate> out;
    std::unordered_set<std::string> seen;
    for (auto& row : prototypes) {
        if (!seen.insert(row.name).second) continue;
        const int rank = bodies.count(row.name) ? 1 : 0;
        std::string name = row.name;
        out.push_back({std::move(name), completionKindFor(row), displayDetail(row), row, rank});
    }
    return out;
}

std::optional<std::vector<Candidate>> candidatesForQualifier(
    SymbolDatabase& db, const std::string& path, const std::string& docText,
    const std::vector<std::string>& qualifier, SrcPos at, const std::string& outOfBlock,
    Binder& binder)
{
    if (qualifier.size() == 1 && qualifier[0] == "std")
        return candidatesFromMethods(STD_PACKAGE_ITEMS);

    const auto q = resolveQualifier(db, path, docText, qualifier, at);
    if (!q) return std::nullopt;

    if (q->isClass && !outOfBlock.empty())
        return candidatesForOutOfBlockBody(db, q->scope, outOfBlock);

    if (q->isClass) {
        std::unordered_set<std::string> seenNames;
        const std::string classScope =
            q->scope.find("::") == std::string::npos ? "$unit::" + q->scope : q->scope;
        const auto cursorClasses = db.enclosingClassScopesAt(path, at);
        auto rows = accessibleClassMembers(db, classScope, path, cursorClasses, seenNames);
        if (!rows) return std::nullopt;
        binder = [&db, &path, &docText, classScope, b = q->bindings] {
            return classMemberBindings(db, path, docText, classScope, b);
        };
        const auto chain = db.baseClassChain(classScope, path);
        if (!chain.empty() && !cursorHierarchy(db, cursorClasses, path).count(chain.front())) {
            std::unordered_map<std::string, std::unordered_set<std::string>> statics; // by scope
            std::erase_if(*rows, [&](const SymbolRow& r) {
                if (r.kind == "Typedef" || r.kind == "Class" || r.kind == "Parameter" ||
                    r.kind == "TypeParameter" || r.kind == "EnumLiteral")
                    return false;
                if (r.kind != "Signal" && r.kind != "Function" && r.kind != "Task") return true;
                auto it = statics.find(r.scope);
                if (it == statics.end()) it = statics.emplace(r.scope, db.staticMembers(r.scope)).first;
                return !it->second.count(r.name);
            });
        }
        return candidatesFromRows(*rows);
    }

    auto rows = db.findSymbolsInScope(q->scope);
    if (q->scope.empty())
        std::erase_if(rows, [](const SymbolRow& r) {
            return r.kind == "Module" || r.kind == "Interface" || r.kind == "Program" ||
                   r.kind == "Package";
        });
    return candidatesFromRows(rows);
}

// Builds the candidate list for whatever a dot-completion chain resolved
// to -- shared by every chain length (a 1-segment chain reproduces
// §6.10/§6.13's original single-hop behavior exactly; this is the only
// place that logic lives now). Guards against `detail.empty()` internally:
// "" is not "unknown type" in this schema, it's the literal top-level
// scope value every top-level symbol is stored under, so
// findSymbolsInScope("") would wrongly return the whole project's
// top-level symbols instead of nothing (plan.md §6.14's own documented
// landmine).
std::vector<Candidate> candidatesForResolvedType(SymbolDatabase& db, const std::string& detail,
                                                  const std::string& curPath,
                                                  const std::vector<std::string>& cursorClasses)
{
    if (detail.empty()) return {};

    // Built-in container/type methods (plan.md §6.13, §6.15): queues,
    // associative/dynamic/fixed-size arrays, mailbox, semaphore, process,
    // string, event -- none of these are ParseRecordKinds, so
    // findSymbolsInScope would return nothing for them. Resolved from a
    // static table alone, no DB call. Dispatches on the outermost layer
    // only -- a container's own method set doesn't depend on its element
    // type (§6.15's "q." on "MyClass q[$]" still means the queue's own
    // methods, not MyClass's).
    if (auto methods = builtinMethodsFor(firstTypeLayer(detail)); !methods.empty())
        return candidatesFromMethods(methods);

    // Otherwise, a real DB Class/Interface/whatever scope lookup, unioned
    // across `detail`'s own class and every ancestor via `extends`
    // (baseClassChain, plan.md §6.26 -- also handles a class declared
    // inside a package or nested inside another class, same as
    // qualifiedClassScope's own §6.17 handling, since baseClassChain builds
    // each qualified scope name the same way). A non-empty chain here
    // already proves `detail` names a genuine Class, so it doubles as the
    // gate for unioning in the randomize-family methods below -- no
    // separate findSymbolsByName scan needed for that.
    std::unordered_set<std::string> seenNames;
    auto memberRows = accessibleClassMembers(db, detail, curPath, cursorClasses, seenNames);
    if (!memberRows) return {};
    auto candidates = candidatesFromRows(*memberRows);

    // Union the randomize-family methods the LRM implicitly grants every
    // class. A user class that declares its own `randomize` override
    // keeps the real (DB) one -- skip the synthetic entry on a name
    // collision rather than duplicating it (seenNames: an inaccessible
    // override still replaces the built-in).
    for (auto& m : RANDOMIZE_METHODS)
        if (!seenNames.count(std::string(m.name)))
            candidates.push_back({std::string(m.name), m.kind, std::string(m.detail)});

    return candidates;
}

// `super.` inside a constructor body, where `super.new` is legal (LRM 8.15).
bool isSuperInConstructor(SymbolDatabase& db, const std::string& path, SrcPos at,
                          const std::vector<ChainSegment>& segments)
{
    if (segments.size() != 1 || segments[0].name != "super" || segments[0].isCall ||
        segments[0].indexDepth != 0)
        return false;
    const std::string scope = db.scopeAtPosition(path, at, /*withBlocks=*/false);
    return scope == "new" || (scope.size() > 5 && scope.compare(scope.size() - 5, 5, "::new") == 0);
}

// `new` for `super.`: the parent's own constructor (its first declaration,
// for resolve's doc), else the implicit one every class has.
Candidate superNewCandidate(SymbolDatabase& db, const std::string& parentScope,
                            const std::string& curPath)
{
    const auto chain = db.baseClassChain(parentScope, curPath);
    std::optional<SymbolRow> ctor;
    if (!chain.empty())
        for (auto& row : db.findSymbolsInScope(chain.front()))
            if (row.kind == "Function" && row.name == "new" &&
                (!ctor || row.line < ctor->line ||
                 (row.line == ctor->line && row.col < ctor->col)))
                ctor = row;
    if (ctor) return {"new", completionKindFor("Function"), displayDetail(*ctor), ctor};
    return {"new", completionKindFor("Function"), ""};
}

} // namespace

lsp::TextDocument_CompletionResult CompletionProvider::getCompletion(
    const lsp::CompletionParams& params, SymbolDatabase& db, const std::string& docText,
    bool fuzzyEnabled, bool labelDetails)
{
    const std::string path{params.textDocument.uri.path()};
    // LSP lines are 0-based; scope lookups use 1-based lines.
    const SrcPos at{static_cast<int>(params.position.line) + 1,
                    static_cast<int>(params.position.character)};

    // Typing inside a comment or a string literal is prose, not code.
    if (auto offset = offsetForPosition(docText, params.position.line, params.position.character);
        offset && insideCommentOrString(docText, *offset))
        return nullptr;

    // Only what is typed before the cursor filters: in `m_|children` or
    // `obj.|get_name` the rest of the word is not part of the prefix.
    const std::string prefix =
        wordBeforePosition(docText, params.position.line, params.position.character);

    if (auto sc = scopeCompletionContext(docText, params.position.line, params.position.character)) {
        Binder binder;
        auto candidates = candidatesForQualifier(db, path, docText, sc->qualifier, at,
                                                 sc->outOfBlock, binder);
        if (!candidates) return nullptr;
        return buildCompletionItems(db, *candidates, prefix, fuzzyEnabled, labelDetails, binder);
    }

    if (auto dot = dotCompletionContext(docText, params.position.line, params.position.character)) {
        auto recv = resolveReceiverType(db, path, docText, dot->segments, at);
        if (!recv) return nullptr;
        std::vector<Candidate> candidates;
        Binder binder;
        if (recv->builtin == "$root") {
            candidates = candidatesFromRows(topLevelDesignUnits(db));
        } else if (recv->owner && recv->owner->kind != "Class") {
            // A struct, interface, module or named block: its own rows; a
            // modport or clocking block: what it exposes.
            const auto& o = *recv->owner;
            candidates = candidatesFromRows(
                o.kind == "Modport" || o.kind == "Clocking"
                    ? viewMembers(db, o)
                    : db.findSymbolsInScope(o.scope.empty() ? o.name : o.scope + "::" + o.name),
                /*namedBlocks=*/true);
        } else {
            // A class by its qualified name (`$unit::` for a top-level one,
            // so baseClassChain never picks a same-named class elsewhere),
            // else the built-in/container type text.
            const std::string type = !recv->owner ? recv->builtin
                                   : recv->owner->scope.empty()
                                       ? "$unit::" + recv->owner->name
                                       : recv->owner->scope + "::" + recv->owner->name;
            if (recv->owner)
                binder = [&db, &path, &docText, type, b = recv->bindings] {
                    return classMemberBindings(db, path, docText, type, b);
                };
            candidates =
                candidatesForResolvedType(db, type, path, db.enclosingClassScopesAt(path, at));
            if (isSuperInConstructor(db, path, at, dot->segments))
                candidates.push_back(superNewCandidate(db, type, path));
        }
        return buildCompletionItems(db, candidates, prefix, fuzzyEnabled, labelDetails, binder);
    }

    // A trigger character (`.`, `:`) opens member and scope completion only
    // (plan.md §6.44 S3): `a ? b :`, `[3:`, `begin :`, `.port(`, `1.` and the
    // first `:` of `::` get nothing, not the whole bare-name list.
    if (params.context &&
        params.context->triggerKind == lsp::CompletionTriggerKind::TriggerCharacter)
        return nullptr;

    // Merge DB symbol rows with whatever SV keywords are legal at this
    // scope (plan.md §6.9) before scoring/emptiness-checking, so a file
    // with zero DB symbols (e.g. a brand-new buffer) still offers top-level
    // keywords instead of returning null.
    // Inside a class (or an out-of-class method body), its ancestors'
    // members are in scope too, except the ones they declare `local`.
    // Appended after the visible set, so the (name, kind) dedup lets a
    // class's own member shadow an inherited one.
    // The class's own members are appended too: the visible set's local
    // chain only covers the cursor's file, and an out-of-class body may live
    // in another one.
    auto rows = db.findSymbolsVisibleAt(path, at);
    Binder binder; // an inherited member's formals, as the cursor's class binds them
    if (const auto classes = db.enclosingClassScopesAt(path, at); !classes.empty()) {
        const std::string& cls = classes.front();
        binder = [&db, &path, &docText, cls] {
            return classMemberBindings(db, path, docText, cls, {});
        };
        const auto chain = db.baseClassChain(
            cls.find("::") == std::string::npos ? "$unit::" + cls : cls, path);
        for (size_t i = 0; i < chain.size(); ++i) {
            const auto access = db.memberAccess(chain[i]);
            for (auto& row : db.findSymbolsInScope(chain[i])) {
                const auto it = access.find(row.name);
                if (i == 0 || it == access.end() || it->second != "local")
                    rows.push_back(std::move(row));
            }
        }
    }
    auto candidates = candidatesFromRows(rows);
    auto keywords    = candidatesFromKeywords(db.scopeKindAtPosition(path, at));
    candidates.insert(candidates.end(),
                       std::make_move_iterator(keywords.begin()),
                       std::make_move_iterator(keywords.end()));
    return buildCompletionItems(db, candidates, prefix, fuzzyEnabled, labelDetails, binder);
}

lsp::CompletionItem CompletionProvider::resolve(lsp::CompletionItem item, SymbolDatabase& db)
{
    if (!item.data || !item.data->isObject()) return item;
    const auto& data = item.data->object();
    const auto* path  = data.find("path");
    const auto* line  = data.find("line");
    const auto* col   = data.find("col");
    const auto* kind  = data.find("kind");
    const auto* scope = data.find("scope");
    if (!path || !path->isString() || !line || !line->isInteger() || !col || !col->isInteger() ||
        !kind || !kind->isString() || !scope || !scope->isString())
        return item;

    SymbolRow row{};
    row.name     = item.label;
    row.kind     = kind->string();
    row.filePath = path->string();
    row.line     = static_cast<int>(line->integer());
    row.col      = static_cast<int>(col->integer());
    row.scope    = scope->string();
    if (std::string doc = symbolDoc(db, row); !doc.empty())
        item.documentation = lsp::MarkupContent{lsp::MarkupKind::Markdown, docMarkdown(doc)};

    // A Function/Task's detail becomes its whole signature line (plan.md
    // §6.46 S3), with the formals the list substituted substituted again.
    if (row.kind == "Function" || row.kind == "Task") {
        std::optional<SymbolRow> full;
        for (auto& r : db.findSymbolsInScope(row.scope, row.name))
            if (r.kind == row.kind && r.filePath == row.filePath && r.line == row.line &&
                r.col == row.col) {
                full = std::move(r);
                break;
            }
        if (full) {
            TypeBindings bindings;
            if (const auto* b = data.find("bindings"); b && b->isObject())
                for (const auto& [formal, actual] : b->object().keyValueMap())
                    if (actual.isString())
                        bindings.emplace(formal, TypeBinding{actual.string(), "", SrcPos{}});
            CallableSignature sig = callableSignature(*full, db.portsOf(qualifiedName(*full)));
            sig.ret = substituteFormals(sig.ret, bindings);
            for (auto& p : sig.params) p = substituteFormals(p, bindings);
            item.detail = signatureLine(sig);
        }
    }
    return item;
}
