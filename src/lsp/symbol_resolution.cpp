#include "lsp/symbol_resolution.h"
#include "compiler/sv_coverage_options.h"
#include "lsp/block_context.h"
#include "lsp/symbol_utils.h"
#include <algorithm>
#include <cctype>
#include <map>
#include <set>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <vector>

namespace {

// Recursion guard: resolving a named connection's owner (the instantiated
// module, or the called function) re-enters resolution at another position.
constexpr int kMaxDepth = 4;

bool isIdChar(char c)
{
    return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '$';
}

std::string qualifiedScopeOf(const SymbolRow& r)
{
    return r.scope.empty() ? r.name : r.scope + "::" + r.name;
}

bool isCallable(const SymbolRow& r) { return r.kind == "Function" || r.kind == "Task"; }
bool isDesignUnit(const SymbolRow& r)
{
    return r.kind == "Module" || r.kind == "Interface" || r.kind == "Program";
}

// A modport or named clocking block: a view of its enclosing scope's rows.
bool isView(const SymbolRow& r) { return r.kind == "Modport" || r.kind == "Clocking"; }

std::optional<size_t> offsetOf(const std::string& text, unsigned line, unsigned character)
{
    size_t offset = 0;
    for (unsigned l = 0; l < line; ++l) {
        size_t nl = text.find('\n', offset);
        if (nl == std::string::npos) return std::nullopt;
        offset = nl + 1;
    }
    size_t lineEnd = text.find('\n', offset);
    if (lineEnd == std::string::npos) lineEnd = text.size();
    if (offset + character > lineEnd) return std::nullopt;
    return offset + character;
}

// The built-in classes (`std::process` and friends) no file declares.
bool isBuiltinClass(const std::string& name)
{
    return name == "process" || name == "semaphore" || name == "mailbox";
}

// Whether `name` is written at (1-based `line`, `col`) in `text` -- not, as
// for a name a macro expanded to, somewhere else.
bool nameAt(const std::string& text, int line, int col, const std::string& name)
{
    if (line < 1 || col < 0) return false;
    auto offset = offsetOf(text, static_cast<unsigned>(line - 1), static_cast<unsigned>(col));
    if (!offset) return false;
    const size_t end = *offset + name.size();
    const char next = end < text.size() ? text[end] : ' ';
    return text.compare(*offset, name.size(), name) == 0 &&
           !(std::isalnum(static_cast<unsigned char>(next)) || next == '_' || next == '$');
}

SrcPos posAt(const std::string& text, size_t offset)
{
    const size_t lineStart = offset == 0 ? 0 : text.rfind('\n', offset - 1) + 1; // npos + 1 == 0
    return {static_cast<int>(std::count(text.begin(), text.begin() + offset, '\n')) + 1,
            static_cast<int>(offset - lineStart)};
}

SrcPos posOf(const SymbolRow& r) { return {r.line, r.col}; }

// Moves `i` left past whitespace (newlines included).
void skipWsBack(const std::string& text, size_t& i)
{
    while (i > 0 && std::isspace(static_cast<unsigned char>(text[i - 1]))) --i;
}

size_t skipWsFwd(const std::string& text, size_t i)
{
    while (i < text.size() && std::isspace(static_cast<unsigned char>(text[i]))) ++i;
    return i;
}

// Reads the identifier ending at `end` (exclusive); returns its start, or
// `end` when there is none.
size_t identStartBefore(const std::string& text, size_t end)
{
    size_t i = end;
    while (i > 0 && isIdChar(text[i - 1])) --i;
    return i;
}

// The '(' matching the ')' at `close`, walking left; npos if unbalanced.
size_t matchingOpenParen(const std::string& text, size_t close)
{
    int depth = 0;
    for (size_t i = close + 1; i-- > 0; ) {
        if (text[i] == ')') ++depth;
        else if (text[i] == '(' && --depth == 0) return i;
    }
    return std::string::npos;
}

// True if the two characters before `i` are a `::` scope operator.
bool scopeOpBefore(const std::string& text, size_t i)
{
    return i >= 2 && text[i - 1] == ':' && text[i - 2] == ':' && (i < 3 || text[i - 3] != ':');
}

// Value: anything a `.` can follow -- a variable, a struct member, an
// instance, a named block or a design unit named from the top
// (`top.u_sub.sig`).
enum class KindFilter { Any, ScopeLike, Callable, Value, Typedef, TypeParameter, TypeLike };

bool kindMatches(const SymbolRow& r, KindFilter f)
{
    switch (f) {
    case KindFilter::Any:       return true;
    case KindFilter::ScopeLike: return r.kind == "Package" || r.kind == "Class";
    case KindFilter::Callable:  return isCallable(r);
    case KindFilter::Value:
        return r.kind == "Signal" || r.kind == "Parameter" || r.kind == "Port" ||
               r.kind == "Member" || r.kind == "Instance" || r.kind == "Block" ||
               isView(r) || isDesignUnit(r) ||
               r.kind == "Covergroup" || // an embedded one is its instance (§6.70 S5)
               r.kind == "Constraint";   // `obj.c.constraint_mode(0)` (§6.70 S4)
    case KindFilter::Typedef:   return r.kind == "Typedef";
    case KindFilter::TypeParameter: return r.kind == "TypeParameter";
    case KindFilter::TypeLike: // what a declared type name may name (plan.md §6.21 step 3)
        return r.kind == "Class" || r.kind == "Typedef" || r.kind == "TypeParameter" ||
               r.kind == "Interface" || r.kind == "Covergroup";
    }
    return true;
}

// Earliest-declared row, so a stable choice among same-scope duplicates.
const SymbolRow* earliest(const std::vector<const SymbolRow*>& rows)
{
    const SymbolRow* best = nullptr;
    for (auto* r : rows)
        if (!best || r->line < best->line || (r->line == best->line && r->col < best->col))
            best = r;
    return best;
}

// The last of `rows` declared at or before `at`, else the earliest: the
// nearest preceding declaration in a non-class scope -- an out-of-class
// body's own argument rather than the extern prototype's same-named one,
// both in scope `C::m` (plan.md §6.30 step D).
const SymbolRow* closestBefore(const std::vector<const SymbolRow*>& rows, SrcPos at)
{
    const SymbolRow* best = nullptr;
    for (auto* r : rows)
        if ((r->line < at.line || (r->line == at.line && r->col <= at.col)) &&
            (!best || r->line > best->line || (r->line == best->line && r->col > best->col)))
            best = r;
    return best ? best : earliest(rows);
}

// What checkTypeRefs has found visible so far in one compile unit: a name
// declared in a scope on a later reference's chain is visible there too
// (references are checked in the order they are written, so declare-before-
// use can't hide it). Top-level ("") declarations count only in their file.
struct TypeRefCache {
    std::map<std::string, std::set<std::string>> declaredIn; // name -> declaring scopes
    std::set<std::tuple<std::string, std::string, std::string>> seen; // (path, innermost scope, name)
    std::set<std::pair<std::string, std::string>> qualified; // (qualifier, name)
};

class Resolver {
public:
    // checkTypeRefs' entry point: nullopt if `ref` names a type visible
    // where it is written, else the warning's message.
    std::optional<std::string> typeRefProblem(const std::string& path, const TypeRefRecord& ref,
                                              TypeRefCache& cache,
                                              TypeRefCache* typeCache = nullptr) const;
    // resolveReceiverType's entry point.
    std::optional<ReceiverType> receiverTypeOf(const std::vector<ChainSegment>& segs, SrcPos at) const
    {
        return receiverType(segs, at);
    }
    // viewMembers' entry point too.
    std::optional<SymbolRow> memberOf(const SymbolRow& owner, const std::string& name,
                                      KindFilter prefer) const;
    // The top-level design unit `$root.<name>` names.
    std::optional<SymbolRow> rootMember(const std::string& name) const;
    // resolveQualifier's entry point.
    std::optional<QualifierScope> qualifierScopeOf(const std::vector<std::string>& segs,
                                                   SrcPos at) const
    {
        TypeBindings qb;
        auto scope = resolveQualifierScope(segs, m_path, at, &qb);
        if (!scope) return std::nullopt;
        const bool isClass = classRowForScope(*scope).has_value();
        return QualifierScope{std::move(*scope), isClass, std::move(qb)};
    }
    // classMemberBindings' entry point: one walk up the chain, each class's
    // `extends B #(...)` binding B's formals in terms of its own.
    std::map<std::string, TypeBindings> memberBindingsOf(const std::string& classScope,
                                                         const TypeBindings& bindings) const
    {
        std::map<std::string, TypeBindings> out;
        const std::string scope =
            classScope.rfind("$unit::", 0) == 0 ? classScope.substr(7) : classScope;
        const auto cls = classRowForScope(scope);
        if (!cls) return out;
        const auto chain = classChainRows(*cls);
        TypeBindings cur = bindings;
        for (size_t i = 0; i < chain.size(); ++i) {
            if (!cur.empty()) out[qualifiedScopeOf(chain[i])] = cur;
            if (i + 1 < chain.size()) {
                const auto& args = typeArgsOf(chain[i]).args;
                cur = args.empty() ? TypeBindings{}
                                   : bindArgs(chain[i + 1], args, chain[i].filePath,
                                              posOf(chain[i]), cur);
            }
        }
        return out;
    }

    Resolver(SymbolDatabase& db, const std::string& path, const std::string& text)
        : m_db(db), m_path(path), m_text(blankCommentsAndStrings(text)) {}

    // Reads each file's scope rows once, for a caller resolving at many
    // positions (checkTypeRefs); a single request is cheaper without.
    void cacheScopes() { m_scopeSpans.emplace(); }

    std::optional<ResolvedSymbol> resolveAt(size_t offset, int depth);
    SymbolRow overrideFamilyRoot(const SymbolRow& row) const;

    // plan.md §6.59: the declaration of `row`'s type (its element type,
    // past any container layers): a class, a typedef (D1: the typedef, not
    // what it aliases), an interface for a virtual interface, a module for
    // an instance. A type parameter `ownerBindings` binds is its actual.
    std::optional<SymbolRow> typeDefinitionOf(const SymbolRow& row,
                                              const TypeBindings& ownerBindings) const
    {
        std::string detail;
        if (row.kind == "Signal" || row.kind == "Parameter" || row.kind == "Member" ||
            row.kind == "Instance" || isCallable(row))
            detail = row.detail;
        else if (row.kind == "Port")
            detail = portValueType(row.detail);
        else
            return std::nullopt;
        const auto layers = splitLayers(detail);
        std::string type;
        for (const auto& l : layers)
            if (!isContainerDimensionTag(l)) type = l;
        if (type.empty() || (type[0] == '$' && type.rfind("$unit::", 0) != 0)) return std::nullopt;
        if (const auto hash = type.find('#'); hash != std::string::npos) {
            type = type.substr(0, hash);
            while (!type.empty() && std::isspace(static_cast<unsigned char>(type.back())))
                type.pop_back();
        }
        if (type.empty()) return std::nullopt;
        if (auto it = ownerBindings.find(type); it != ownerBindings.end()) {
            const TypeBinding b = it->second;
            TypeBindings ignored;
            return resolveSpecialized(b.text, b.ctxPath, b.ctxAt,
                                      b.outer ? *b.outer : TypeBindings{}, &ignored);
        }
        // A virtual interface's `intf.mp`: the interface.
        if (const auto dot = type.find('.'); dot != std::string::npos) type = type.substr(0, dot);
        if (type.find("::") == std::string::npos)
            if (auto td = lookupBare(row.filePath, posOf(row), type, KindFilter::Typedef,
                                     /*withInherited=*/false);
                td && !isForwardTypedef(*td))
                return td;
        return resolveTypeName(type, row.filePath, posOf(row), /*valueType=*/true);
    }

    // plan.md §6.52: a class's written supertype `name`, resolved where
    // the class is declared.
    std::optional<SymbolRow> supertypeOf(const SymbolRow& cls, const std::string& name) const
    {
        return resolveTypeName(name, cls.filePath, posOf(cls));
    }

private:
    SymbolDatabase&    m_db;
    const std::string& m_path;
    const std::string  m_text; // comments/strings blanked, same offsets
    mutable int        m_typeDepth = 0; // guards resolveTypeName's own recursion
    mutable std::map<std::string, std::vector<SymbolRow>> m_classChains; // classChainRows
    mutable std::map<std::string, bool> m_typeParameterNames; // isTypeParameterName
    mutable std::map<std::string, SymbolDatabase::TypeArgs> m_typeArgs; // typeArgsOf
    // With cacheScopes: each file's scope rows and outside scope, by path.
    mutable std::optional<std::map<std::string, std::pair<std::vector<ScopeSpan>, std::string>>>
        m_scopeSpans;

    std::optional<ResolvedSymbol> fallback(const std::string& name) const;
    // Whether any TypeParameter row (project or attached DB) is named `name`.
    bool isTypeParameterName(const std::string& name) const
    {
        auto it = m_typeParameterNames.find(name);
        if (it == m_typeParameterNames.end()) {
            const auto rows = m_db.findSymbolsByName(name);
            it = m_typeParameterNames
                     .emplace(name, std::any_of(rows.begin(), rows.end(), [](const SymbolRow& r) {
                         return r.kind == "TypeParameter";
                     }))
                     .first;
        }
        return it->second;
    }

    std::vector<std::string> scopeChain(const std::string& path, SrcPos at) const;
    std::optional<SymbolRow> classRowForScope(const std::string& scope) const;
    std::vector<SymbolRow> classChainRows(const SymbolRow& cls) const;
    std::optional<SymbolRow> lookupBare(const std::string& path, SrcPos at,
                                        const std::string& name, KindFilter filter,
                                        bool withInherited = true) const;
    // `bindings`, when given, receives the specialization the name ends up
    // naming (plan.md §6.44 S6): a typedef's `#(...)` actuals bound to its
    // class's formals; cleared otherwise.
    std::optional<SymbolRow> resolveTypeName(const std::string& type, const std::string& ctxPath,
                                             SrcPos ctxAt, bool valueType = false,
                                             TypeBindings* bindings = nullptr) const;
    std::string builtinThroughType(std::string type, std::string ctxPath, SrcPos ctxAt,
                                   std::optional<SymbolRow>* covergroup = nullptr) const;
    // plan.md §6.72: the Covergroup a `C::cp::` qualifier names, then its
    // Coverpoint / Cross; nullopt unless every segment is one.
    std::optional<SymbolRow> coverageRowForQualifier(const std::vector<std::string>& q,
                                                     SrcPos at) const;
    // The covergroup level the cursor at `at` is in, from the text.
    std::optional<CoverageLevel> coverageLevelAtPos(SrcPos at) const;
public:
    // plan.md §6.74 S2/S3: inside a `bind`'s instantiation (from its type
    // on), names are the target's: where they resolve -- the end of the
    // target module or interface (23.11). nullopt outside a bind, or when
    // its target is known nowhere (then the bind's own scope, D2).
    struct BindContext {
        std::string path;
        SrcPos      at;
        SymbolRow   target;
        BindRow     bind;
        // `word` is the directive's own: its target, a listed instance or
        // the bound type -- named from the bind's scope, not the target's.
        bool ownName(const std::string& word) const
        {
            const auto& b = bind.bind;
            if (word == b.instType) return true;
            const auto& t = b.targetInstances;
            if (std::find(t.begin(), t.end(), word) != t.end()) return true;
            const size_t dot = b.target.find_first_of(".[");
            return word == b.target.substr(0, dot);
        }
    };
    std::optional<BindContext> bindContextAt(SrcPos at) const;
    std::optional<BindContext> bindContextFor(BindRow&& bind) const;
    // The design unit a bind's target names: a module / interface, else
    // (or with `instanceForm`) an instance path's type, followed from a
    // top-level unit or from the bind's own scope.
    std::optional<SymbolRow> bindTargetUnit(const BindRow& bind) const;
    // `name` as the connections of `bind` see it, when its target is known.
    std::optional<SymbolRow> lookupFromBind(const BindRow& bind, const std::string& name) const;
private:
    // A lookup from a bind context: the target's names, never its
    // compilation unit's own declarations ($unit is not visible, 23.11).
    std::optional<SymbolRow> lookupInBind(const BindContext& ctx, const std::string& name,
                                          KindFilter filter) const;
    std::optional<SymbolRow> followTypedef(const SymbolRow& td, bool valueType,
                                           TypeBindings* bindings = nullptr,
                                           const TypeBindings& outer = {}) const;
    // plan.md §6.44 S6.
    const SymbolDatabase::TypeArgs& typeArgsOf(const SymbolRow& row) const;
    void bindDefaults(const SymbolRow& cls, const std::vector<std::string>& formals,
                      TypeBindings& out) const;
    TypeBindings bindArgs(const SymbolRow& cls, const std::string& args,
                          const std::string& ctxPath, SrcPos ctxAt,
                          const TypeBindings& outer) const;
    TypeBindings bindingsForScope(const SymbolRow& cls, const TypeBindings& bindings,
                                  const std::string& scope) const;
    std::optional<SymbolRow> resolveSpecialized(const std::string& text,
                                                const std::string& ctxPath, SrcPos ctxAt,
                                                const TypeBindings& outer,
                                                TypeBindings* bindings) const;
    bool hasMembers(const SymbolRow& row) const;
    std::optional<SymbolRow> classInScope(const std::string& scope, const std::string& name,
                                          bool valueType = false,
                                          TypeBindings* bindings = nullptr,
                                          const TypeBindings& outer = {}) const;
    std::optional<std::string> resolveQualifierScope(const std::vector<std::string>& segs,
                                                     const std::string& ctxPath,
                                                     SrcPos ctxAt,
                                                     TypeBindings* bindings = nullptr) const;
    std::optional<SymbolRow> memberInScope(const std::string& scope, const std::string& name,
                                           KindFilter prefer) const;
    ReceiverType typeOfRow(const SymbolRow& row, int indexDepth,
                           const TypeBindings& ownerBindings = {}) const;
    std::optional<SymbolRow> enclosingClassRow(SrcPos at) const;
    std::optional<ReceiverType> receiverType(const std::vector<ChainSegment>& segs,
                                             SrcPos at) const;
    std::optional<SymbolRow> resolveReceiver(const std::vector<ChainSegment>& segs,
                                             SrcPos at) const;
    std::optional<SymbolRow> constructorIn(const std::string& classScope) const;
    std::optional<ResolvedSymbol> resolveNew(size_t start, size_t before, SrcPos at, int depth);
    std::optional<SymbolRow> enclosingFunctionRow(SrcPos at) const;
    std::optional<SymbolRow> argumentType(size_t before, size_t start, int depth);
    struct Owner { SymbolRow row; bool paramList; };
    std::optional<Owner> connectionOwner(size_t paren, int depth);
};

std::optional<ResolvedSymbol> Resolver::fallback(const std::string& name) const
{
    auto rows = m_db.findSymbolsByName(name);
    if (rows.empty()) return std::nullopt;
    return ResolvedSymbol{*pickBestSymbol(rows, m_path), false};
}

// Same chain findSymbolsVisibleAt builds: innermost scope first, ending "".
std::vector<std::string> Resolver::scopeChain(const std::string& path, SrcPos at) const
{
    if (!m_scopeSpans) return SymbolDatabase::scopeChain(m_db.scopeAtPosition(path, at));
    auto it = m_scopeSpans->find(path);
    if (it == m_scopeSpans->end())
        it = m_scopeSpans->emplace(path, std::pair{m_db.scopeSpansOf(path), m_db.scopeOutside(path)})
                 .first;
    return SymbolDatabase::scopeChain(SymbolDatabase::scopeAt(it->second.first, at, it->second.second));
}

std::optional<SymbolRow> Resolver::classRowForScope(const std::string& scope) const
{
    if (scope.empty()) return std::nullopt;
    auto sep = scope.rfind("::");
    const std::string name = sep == std::string::npos ? scope : scope.substr(sep + 2);
    for (auto& r : m_db.findSymbolsByName(name))
        if (r.kind == "Class" && qualifiedScopeOf(r) == scope) return r;
    return std::nullopt;
}

// `cls` followed by each `extends` ancestor, each parent resolved in the
// context of the class that names it. Stops at an unresolvable parent or a
// cycle.
std::vector<SymbolRow> Resolver::classChainRows(const SymbolRow& cls) const
{
    // Memoized: a lookup with inherited members walks every class on its
    // scope chain, and the declared-type check does thousands of lookups.
    const std::string key =
        qualifiedScopeOf(cls) + '\x1F' + cls.filePath + '\x1F' + std::to_string(cls.line);
    if (auto it = m_classChains.find(key); it != m_classChains.end()) return it->second;
    std::vector<SymbolRow> chain{cls};
    std::set<std::string> seen{qualifiedScopeOf(cls)};
    while (!chain.back().detail.empty()) {
        auto parent = resolveTypeName(chain.back().detail, chain.back().filePath, posOf(chain.back()));
        if (!parent || !seen.insert(qualifiedScopeOf(*parent)).second) break;
        chain.push_back(*parent);
    }
    return m_classChains[key] = std::move(chain);
}

// The id of the topmost ancestor's same-named Function/Task for a class
// method (the root of its override family), else `row.id`.
SymbolRow Resolver::overrideFamilyRoot(const SymbolRow& row) const
{
    if (!isCallable(row)) return row;
    // Constructors are never inherited or overridden: each class's own `new`
    // (its extern prototype and out-of-class body alike) is one symbol.
    if (row.name == "new") {
        auto own = constructorIn(row.scope);
        return own ? *own : row;
    }
    auto cls = classRowForScope(row.scope);
    if (!cls) return row;
    SymbolRow root = row;
    const auto chain = classChainRows(*cls);
    for (size_t i = 1; i < chain.size(); ++i)
        for (const auto& r : m_db.findSymbolsInScope(qualifiedScopeOf(chain[i]), row.name))
            if (isCallable(r)) {
                root = r;
                break;
            }
    return root;
}

std::optional<SymbolRow> Resolver::lookupBare(const std::string& path, SrcPos at,
                                              const std::string& name, KindFilter filter,
                                              bool withInherited) const
{
    const auto chain   = scopeChain(path, at);
    const auto visible = m_db.findSymbolsVisibleAt(path, at, name, &chain);

    // 1. The lexical scope chain, innermost first. At a class's own level,
    //    its inherited members come before anything outside the class.
    for (const auto& scope : chain) {
        std::vector<const SymbolRow*> hits;
        for (const auto& r : visible)
            if (r.filePath == path && r.scope == scope && r.name == name && kindMatches(r, filter))
                hits.push_back(&r);
        auto cls = classRowForScope(scope);
        // Class members are order-independent, and a method's extern
        // prototype (earliest) must win over its out-of-class body so every
        // call resolves to the same row; elsewhere the nearest preceding
        // declaration wins.
        if (!hits.empty()) return cls ? *earliest(hits) : *closestBefore(hits, at);
        if (!cls) {
            // A package's members from any file: a package is often spread
            // over `include'd files (the visible set has them all).
            if (scope.empty() || !m_db.isPackage(scope)) continue;
            std::vector<SymbolRow> own;
            for (const auto& r : visible)
                if (r.scope == scope && r.name == name && kindMatches(r, filter)) own.push_back(r);
            if (!own.empty()) return *pickBestSymbol(own, path);
            continue;
        }
        // The class's own members from any file: an out-of-class body
        // (plan.md §6.30 step D) may live in a different file than its class,
        // and the visible set's local chain only covers the cursor's file.
        {
            std::vector<SymbolRow> own;
            for (auto& r : m_db.findSymbolsInScope(scope, name))
                if (kindMatches(r, filter)) own.push_back(r);
            std::vector<const SymbolRow*> ptrs;
            for (auto& r : own) ptrs.push_back(&r);
            if (!ptrs.empty()) return *earliest(ptrs);
        }
        if (!withInherited) continue;
        auto ancestors = classChainRows(*cls);
        for (size_t i = 1; i < ancestors.size(); ++i)
            for (auto& r : m_db.findSymbolsInScope(qualifiedScopeOf(ancestors[i]), name))
                if (kindMatches(r, filter)) return r;
    }

    auto isLocal = [&](const SymbolRow& r) {
        return r.filePath == path && std::find(chain.begin(), chain.end(), r.scope) != chain.end();
    };

    // 2. A specific import (`import pkg::name;`) written in a scope on the
    //    chain (an import in another module of the file doesn't apply), in
    //    the file or in an includer of it.
    const auto imports = m_db.importsVisibleFrom(path);
    for (const auto& r : visible) {
        if (isLocal(r) || r.name != name || !kindMatches(r, filter)) continue;
        for (const auto& imp : imports)
            if (imp.item == name && imp.pkgName == r.scope &&
                std::find(chain.begin(), chain.end(), imp.scope) != chain.end())
                return r;
    }

    // 3. Wildcard-imported (or re-exported) package members.
    for (const auto& r : visible)
        if (!isLocal(r) && !r.scope.empty() && r.name == name && kindMatches(r, filter)) return r;

    // 4. Other files' top level.
    std::vector<SymbolRow> top;
    for (const auto& r : visible)
        if (!isLocal(r) && r.scope.empty() && r.name == name && kindMatches(r, filter))
            top.push_back(r);
    if (!top.empty()) return *pickBestSymbol(top, path);
    return std::nullopt;
}

// Resolves a declared type name (a `detail` value, possibly
// `pkg::`/`Outer::`/`$unit::`-qualified) to its Class row, as seen from
// (ctxPath, ctxAt) -- the declaration that wrote it. A Typedef is
// followed to the type it aliases, resolved where the typedef is declared.
// A bare name nothing visible declares still resolves if exactly one class
// (or else exactly one typedef) has that name.
//
// With `valueType` -- the type of a value a `.` can follow -- a struct/union
// typedef (one with Member rows) is a result too, and a name no class or
// typedef has resolves to the Interface/Module/Program of that name (a
// virtual interface's `intf.mp` to its Modport row, else the interface).
std::optional<SymbolRow> Resolver::resolveTypeName(const std::string& typeIn,
                                                   const std::string& ctxPath, SrcPos ctxAt,
                                                   bool valueType, TypeBindings* bindings) const
{
    if (bindings) bindings->clear();
    if (typeIn.empty() || m_typeDepth > 16) return std::nullopt;
    const size_t dot = valueType ? typeIn.find('.') : std::string::npos;
    const std::string type = typeIn.substr(0, dot);
    const std::string modport = dot == std::string::npos ? "" : typeIn.substr(dot + 1);
    struct DepthGuard {
        int& d;
        explicit DepthGuard(int& depth) : d(depth) { ++d; }
        ~DepthGuard() { --d; }
    } guard{m_typeDepth};
    if (type[0] == '$' && type.rfind("$unit::", 0) != 0) return std::nullopt; // container tag

    std::vector<std::string> segs;
    for (size_t start = 0;;) {
        size_t sep = type.find("::", start);
        segs.push_back(type.substr(start, sep == std::string::npos ? std::string::npos : sep - start));
        if (sep == std::string::npos) break;
        start = sep + 2;
    }

    if (segs.size() > 1) {
        const std::string name = segs.back();
        segs.pop_back();
        auto scope = resolveQualifierScope(segs, ctxPath, ctxAt);
        if (!scope) return std::nullopt;
        return classInScope(*scope, name, valueType, bindings);
    }

    // Inherited members are skipped: a type name (notably a class's own
    // `extends` name, looked up from the class's declaration line) resolves
    // in the lexical scopes around it, and consulting the class's own
    // ancestors here would recurse back into resolving that same name.
    // A visible type parameter is its default type, resolved where the
    // parameter is declared (plan.md §6.21 step 1); it shadows any class of
    // that name, and no default resolves to nothing. The visible-set query
    // runs only for a name some TypeParameter row has.
    if (auto tp = isTypeParameterName(type)
                      ? lookupBare(ctxPath, ctxAt, type, KindFilter::TypeParameter,
                                   /*withInherited=*/false)
                      : std::nullopt)
        return resolveTypeName(tp->detail, tp->filePath, posOf(*tp), valueType);
    if (auto r = lookupBare(ctxPath, ctxAt, type, KindFilter::ScopeLike, /*withInherited=*/false);
        r && r->kind == "Class")
        return r;
    // A forward typedef visible here means the class itself isn't (the
    // visible set drops the forward row wherever it is): its detail is a
    // keyword, never followed -- go on to the name-only search.
    if (auto td = lookupBare(ctxPath, ctxAt, type, KindFilter::Typedef, /*withInherited=*/false);
        td && !isForwardTypedef(*td))
        return followTypedef(*td, valueType, bindings);
    std::vector<SymbolRow> classes, typedefs, units;
    for (auto& r : m_db.findSymbolsByName(type)) {
        if (r.kind == "Class") classes.push_back(r);
        if (r.kind == "Typedef" && !isForwardTypedef(r)) typedefs.push_back(r);
        if (isDesignUnit(r) && r.scope.empty()) units.push_back(r);
    }
    if (classes.size() == 1) return classes.front();
    if (classes.empty() && typedefs.size() == 1)
        return followTypedef(typedefs.front(), valueType, bindings);
    if (valueType && classes.empty() && typedefs.empty() && !units.empty()) {
        const SymbolRow unit = *pickBestSymbol(units, ctxPath);
        if (!modport.empty())
            for (auto& r : m_db.findSymbolsInScope(qualifiedScopeOf(unit), modport))
                if (r.kind == "Modport") return r;
        return unit;
    }
    return std::nullopt;
}

// The type a (non-forward) typedef aliases, resolved where it is declared;
// with `valueType`, a struct/union typedef (no aliased name, Member rows of
// its own) is that type itself.
std::optional<SymbolRow> Resolver::followTypedef(const SymbolRow& td, bool valueType,
                                                 TypeBindings* bindings,
                                                 const TypeBindings& outerIn) const
{
    const TypeBindings outer = outerIn; // may be *bindings
    if (bindings) bindings->clear();
    if (isForwardTypedef(td)) return std::nullopt;
    if (td.detail.empty()) {
        if (valueType && hasMembers(td)) return td;
        return std::nullopt;
    }
    auto target = resolveTypeName(td.detail, td.filePath, posOf(td), valueType, bindings);
    // `typedef uvm_component_registry #(my_comp, "my_comp") type_id;`
    // (plan.md §6.44 S6): the typedef's own actuals bind its class.
    if (bindings && target && target->kind == "Class")
        if (const auto& ta = typeArgsOf(td); !ta.args.empty())
            *bindings = bindArgs(*target, ta.args, td.filePath, posOf(td), outer);
    return target;
}

// The specialization data of `row` (SymbolDatabase::typeArgsOf), memoized.
const SymbolDatabase::TypeArgs& Resolver::typeArgsOf(const SymbolRow& row) const
{
    const std::string key = row.filePath + '\x1F' + std::to_string(row.line) + '\x1F' +
                            std::to_string(row.col) + '\x1F' + row.kind + '\x1F' + row.name;
    auto it = m_typeArgs.find(key);
    if (it == m_typeArgs.end()) it = m_typeArgs.emplace(key, m_db.typeArgsOf(row)).first;
    return it->second;
}

namespace {
std::vector<std::string> splitUnitSep(const std::string& s)
{
    std::vector<std::string> out;
    if (s.empty()) return out;
    size_t start = 0;
    while (true) {
        const size_t sep = s.find('\x1F', start);
        out.push_back(s.substr(start, sep == std::string::npos ? std::string::npos : sep - start));
        if (sep == std::string::npos) return out;
        start = sep + 1;
    }
}

std::string trimmed(const std::string& s)
{
    const size_t b = s.find_first_not_of(" \t\r\n");
    if (b == std::string::npos) return "";
    return s.substr(b, s.find_last_not_of(" \t\r\n") - b + 1);
}

bool isBareIdentifier(const std::string& s)
{
    return !s.empty() && !std::isdigit(static_cast<unsigned char>(s[0])) &&
           std::all_of(s.begin(), s.end(), [](char c) { return isIdChar(c); });
}

// Whether `text` has a whole identifier bound in `b` (not after `::` or `.`).
bool mentionsBound(const std::string& text, const TypeBindings& b)
{
    for (size_t i = 0; i < text.size();) {
        if (!isIdChar(text[i])) { ++i; continue; }
        size_t j = i;
        while (j < text.size() && isIdChar(text[j])) ++j;
        const bool qualified = (i > 0 && text[i - 1] == '.') ||
                               (i > 1 && text[i - 1] == ':' && text[i - 2] == ':');
        if (!qualified && !std::isdigit(static_cast<unsigned char>(text[i])) &&
            b.count(text.substr(i, j - i)))
            return true;
        i = j;
    }
    return false;
}

// `name #( a, .N(b) )` -> {"name", "a\x1F.N(b)"}; {"name", ""} without `#`.
std::pair<std::string, std::string> splitSpecialization(const std::string& text)
{
    const size_t hash = text.find('#');
    if (hash == std::string::npos) return {trimmed(text), ""};
    const size_t open = text.find('(', hash);
    const size_t close = text.rfind(')');
    if (open == std::string::npos || close == std::string::npos || close < open)
        return {trimmed(text.substr(0, hash)), ""};
    std::string args;
    int depth = 0;
    std::string cur;
    for (size_t i = open + 1; i < close; ++i) {
        const char c = text[i];
        if (c == '(' || c == '[' || c == '{') ++depth;
        if (c == ')' || c == ']' || c == '}') --depth;
        if (c == ',' && depth == 0) {
            args += trimmed(cur) + '\x1F';
            cur.clear();
            continue;
        }
        cur += c;
    }
    args += trimmed(cur);
    return {trimmed(text.substr(0, hash)), args};
}
} // namespace

// `cls`'s formals bound to the actuals `args` ('\x1F'-joined, as recorded)
// written at (ctxPath, ctxAt): positional ones in parameter-port order
// (value parameters count), named ones (`.N(text)`) by name. An actual that
// is itself a formal bound in `outer` (`class D #(type T) extends B #(T)`)
// takes that binding.
TypeBindings Resolver::bindArgs(const SymbolRow& cls, const std::string& args,
                                const std::string& ctxPath, SrcPos ctxAt,
                                const TypeBindings& outer) const
{
    TypeBindings out;
    const auto formals = splitUnitSep(typeArgsOf(cls).params);
    const auto actuals = splitUnitSep(args);
    for (size_t i = 0; i < actuals.size(); ++i) {
        std::string formal, text = trimmed(actuals[i]);
        if (!text.empty() && text[0] == '.') {
            const size_t open = text.find('(');
            if (open == std::string::npos || text.back() != ')') continue;
            formal = trimmed(text.substr(1, open - 1));
            text = trimmed(text.substr(open + 1, text.size() - open - 2));
        } else if (i < formals.size()) {
            formal = formals[i];
        }
        if (formal.empty() || text.empty()) continue;
        if (auto it = outer.find(text); it != outer.end())
            out[formal] = it->second;
        else if (mentionsBound(text, outer)) // `#(item #(P))`: P as `outer` binds it
            out[formal] = {text, ctxPath, ctxAt, std::make_shared<const TypeBindings>(outer)};
        else
            out[formal] = {text, ctxPath, ctxAt};
    }
    if (!out.empty()) bindDefaults(cls, formals, out);
    return out;
}

// plan.md §6.45 S1: an unbound formal whose default is written in terms of
// bound ones follows them. A bare formal name (`type RSP = REQ`) takes the
// same binding, repeated until nothing changes (`A = B, B = C`); a default
// with a `#(...)` (`type C = cmp #(T)`) is resolved where it is written,
// with the bindings in force. A default naming nothing bound is left out,
// so it stays the default.
void Resolver::bindDefaults(const SymbolRow& cls, const std::vector<std::string>& formals,
                            TypeBindings& out) const
{
    std::map<std::string, SymbolRow> defaults; // unbound formal -> its TypeParameter row
    for (const auto& r : m_db.findSymbolsInScope(qualifiedScopeOf(cls)))
        if (r.kind == "TypeParameter" && !out.count(r.name) && !trimmed(r.detail).empty() &&
            std::find(formals.begin(), formals.end(), r.name) != formals.end())
            defaults.emplace(r.name, r);
    for (size_t pass = 0; pass < formals.size(); ++pass) {
        bool changed = false;
        for (const auto& [name, row] : defaults) {
            if (out.count(name)) continue;
            const std::string d = trimmed(row.detail);
            if (!isBareIdentifier(d)) continue;
            if (auto it = out.find(d); it != out.end()) {
                const TypeBinding b = it->second;
                out[name] = b;
                changed = true;
            }
        }
        if (!changed) break;
    }
    std::shared_ptr<const TypeBindings> snapshot;
    for (const auto& [name, row] : defaults) {
        if (out.count(name)) continue;
        // The row's detail is the default's class name; its `#(...)`
        // actuals are the row's typeArgs.
        const auto args = splitUnitSep(typeArgsOf(row).args);
        if (args.empty() || std::none_of(args.begin(), args.end(), [&](const std::string& a) {
                return mentionsBound(a, out);
            }))
            continue;
        std::string text = trimmed(row.detail) + " #(";
        for (size_t i = 0; i < args.size(); ++i) text += (i ? ", " : "") + args[i];
        text += ")";
        if (!snapshot) snapshot = std::make_shared<const TypeBindings>(out);
        out[name] = TypeBinding{text, row.filePath, posOf(row), snapshot};
    }
}

// The bindings in force for members declared in `scope`, a class on `cls`'s
// `extends` chain, when `cls` itself is bound by `bindings`: each class's
// `extends B #(...)` actuals bind B's formals, in terms of its own.
TypeBindings Resolver::bindingsForScope(const SymbolRow& cls, const TypeBindings& bindings,
                                        const std::string& scope) const
{
    const auto chain = classChainRows(cls);
    TypeBindings cur = bindings;
    for (size_t i = 0; i < chain.size(); ++i) {
        if (qualifiedScopeOf(chain[i]) == scope) return cur;
        if (i + 1 < chain.size()) {
            const auto& args = typeArgsOf(chain[i]).args;
            cur = args.empty() ? TypeBindings{}
                               : bindArgs(chain[i + 1], args, chain[i].filePath, posOf(chain[i]), cur);
        }
    }
    return {};
}

// A type written as text (`T`, `my_comp`, `A #(B #(C))`) resolved at
// (ctxPath, ctxAt): a formal bound in `outer` is replaced by its actual;
// a written `#(...)` binds the class it names. `bindings` receives the
// result's own.
std::optional<SymbolRow> Resolver::resolveSpecialized(const std::string& text,
                                                      const std::string& ctxPath, SrcPos ctxAt,
                                                      const TypeBindings& outer,
                                                      TypeBindings* bindings) const
{
    if (bindings) bindings->clear();
    if (m_typeDepth > 16) return std::nullopt;
    const auto [name, args] = splitSpecialization(text);
    if (auto it = outer.find(name); it != outer.end() && isBareIdentifier(name)) {
        const TypeBinding b = it->second; // `outer` may be *bindings
        ++m_typeDepth;
        auto r = resolveSpecialized(b.text, b.ctxPath, b.ctxAt, b.outer ? *b.outer : TypeBindings{},
                                    bindings);
        --m_typeDepth;
        return r;
    }
    auto row = resolveTypeName(name, ctxPath, ctxAt, /*valueType=*/true, bindings);
    if (row && row->kind == "Class" && !args.empty() && bindings)
        *bindings = bindArgs(*row, args, ctxPath, ctxAt, outer);
    return row;
}

// True if struct/union Member rows are scoped under `row` -- a struct
// typedef, or a variable/member declared with an inline struct type.
bool Resolver::hasMembers(const SymbolRow& row) const
{
    for (const auto& r : m_db.findSymbolsInScope(qualifiedScopeOf(row)))
        if (r.kind == "Member") return true;
    return false;
}

// The class `name` names as a member of `scope`: a class declared there, or
// a typedef declared there followed to the class it aliases (or, with
// `valueType`, to its struct; see resolveTypeName).
std::optional<SymbolRow> Resolver::classInScope(const std::string& scope,
                                                const std::string& name, bool valueType,
                                                TypeBindings* bindings,
                                                const TypeBindings& outerIn) const
{
    const TypeBindings outer = outerIn; // may be *bindings
    if (bindings) bindings->clear();
    auto m = memberInScope(scope, name, KindFilter::ScopeLike);
    if (m && m->kind == "Class") {
        // A nested class sees its enclosing class's formals (plan.md §6.45 S2).
        if (bindings) *bindings = outer;
        return m;
    }
    if (auto td = memberInScope(scope, name, KindFilter::Typedef); td && td->kind == "Typedef")
        return followTypedef(*td, valueType, bindings, outer);
    return std::nullopt;
}

// The scope a `A::B::` qualifier names: a package, a class (resolved as a
// type from the context), `$unit` (top level), then nested classes -- a
// nested typedef (UVM's `C::type_id::`) followed to the class it aliases.
std::optional<std::string> Resolver::resolveQualifierScope(const std::vector<std::string>& segs,
                                                           const std::string& ctxPath,
                                                           SrcPos ctxAt,
                                                           TypeBindings* bindings) const
{
    if (bindings) bindings->clear();
    if (segs.empty()) return std::nullopt;
    // A segment may carry its class's actuals, as written (`C #(X)`, plan.md
    // §6.45 S2): they bind that class, and a later segment -- a nested
    // typedef (`C #(X)::type_id`) or class -- sees those bindings.
    TypeBindings local;
    TypeBindings* b = bindings ? bindings : &local;
    auto bindWritten = [&](const std::optional<SymbolRow>& cls, const std::string& args,
                           const TypeBindings& outer) {
        if (cls && cls->kind == "Class" && !args.empty())
            *b = bindArgs(*cls, args, ctxPath, ctxAt, outer);
    };
    std::string scope;
    const auto [first, firstArgs] = splitSpecialization(segs[0]);
    if (first == "$unit") {
        scope = "";
    } else {
        bool isPackage = false;
        for (auto& r : m_db.findSymbolsByName(first))
            if (r.kind == "Package") { isPackage = true; break; }
        if (isPackage) {
            scope = first;
        } else if (auto cls = resolveTypeName(first, ctxPath, ctxAt, false, b)) {
            bindWritten(cls, firstArgs, {});
            scope = qualifiedScopeOf(*cls);
        } else {
            return std::nullopt;
        }
    }
    for (size_t i = 1; i < segs.size(); ++i) {
        const auto [name, args] = splitSpecialization(segs[i]);
        const TypeBindings outer = *b;
        auto nested = classInScope(scope, name, false, b, outer);
        if (!nested) return std::nullopt;
        bindWritten(nested, args, outer);
        scope = qualifiedScopeOf(*nested);
    }
    return scope;
}

// `name` declared directly in `scope`, or -- when `scope` is a class -- in
// the nearest `extends` ancestor that declares it. Rows matching `prefer`
// win over other same-named rows at the same level.
std::optional<SymbolRow> Resolver::memberInScope(const std::string& scope, const std::string& name,
                                                 KindFilter prefer) const
{
    auto pick = [&](const std::vector<SymbolRow>& rows) -> std::optional<SymbolRow> {
        std::vector<const SymbolRow*> any, preferred;
        for (auto& r : rows) {
            if (r.name != name) continue;
            any.push_back(&r);
            if (kindMatches(r, prefer)) preferred.push_back(&r);
        }
        if (!preferred.empty()) return *earliest(preferred);
        if (prefer != KindFilter::ScopeLike && !any.empty()) return *earliest(any);
        return std::nullopt;
    };

    if (auto cls = classRowForScope(scope)) {
        for (auto& c : classChainRows(*cls))
            if (auto m = pick(m_db.findSymbolsInScope(qualifiedScopeOf(c), name))) return m;
        return std::nullopt;
    }
    if (auto m = pick(m_db.findSymbolsInScope(scope, name))) return m;
    // `pkg::name` of a name `pkg` re-exports (`export q::name` / `q::*`).
    if (scope.empty() || !m_db.isPackage(scope)) return std::nullopt;
    return pick(m_db.reexportedMembers(scope, name));
}

// `name` as a member of the receiver `owner`: for a view (isView), only a
// name its detail lists, found in the scope the view is declared in --
// a clockvar is the signal it samples, a modport's member the interface's
// own; otherwise memberInScope over the owner's qualified scope.
std::optional<SymbolRow> Resolver::memberOf(const SymbolRow& owner, const std::string& name,
                                            KindFilter prefer) const
{
    if (!isView(owner)) return memberInScope(qualifiedScopeOf(owner), name, prefer);
    const auto names = viewMemberNames(owner.detail);
    if (std::find(names.begin(), names.end(), name) == names.end()) return std::nullopt;
    return memberInScope(owner.scope, name, prefer);
}

std::optional<SymbolRow> Resolver::coverageRowForQualifier(const std::vector<std::string>& q,
                                                           SrcPos at) const
{
    if (q.empty()) return std::nullopt;
    // Every `A::B` comes through here: an indexed name check first, so a
    // package or class qualifier never pays for the scope-chain lookup.
    const auto named = m_db.findSymbolsByName(q[0]);
    if (std::none_of(named.begin(), named.end(),
                     [](const SymbolRow& r) { return r.kind == "Covergroup"; }))
        return std::nullopt;
    auto row = lookupBare(m_path, at, q[0], KindFilter::TypeLike);
    if (!row || row->kind != "Covergroup") return std::nullopt;
    for (size_t i = 1; i < q.size(); ++i) {
        auto m = memberInScope(qualifiedScopeOf(*row), q[i], KindFilter::Any);
        if (!m || (m->kind != "Coverpoint" && m->kind != "Cross")) return std::nullopt;
        row = std::move(m);
    }
    return row;
}

std::optional<CoverageLevel> Resolver::coverageLevelAtPos(SrcPos at) const
{
    const auto offset = offsetForPosition(m_text, static_cast<unsigned>(at.line - 1),
                                          static_cast<unsigned>(at.col));
    if (!offset) return std::nullopt;
    return coverageLevelAt(m_text, *offset);
}

std::optional<SymbolRow> Resolver::bindTargetUnit(const BindRow& bind) const
{
    return m_db.bindTargetUnit(bind, m_path);
}

std::optional<SymbolRow> Resolver::lookupFromBind(const BindRow& bind,
                                                  const std::string& name) const
{
    auto ctx = bindContextFor(BindRow(bind));
    if (!ctx) return std::nullopt;
    return lookupInBind(*ctx, name, KindFilter::Any);
}

std::optional<Resolver::BindContext> Resolver::bindContextAt(SrcPos at) const
{
    if (!m_db.hasBinds()) return std::nullopt;
    auto bind = m_db.bindAt(m_path, at);
    if (!bind) return std::nullopt;
    return bindContextFor(std::move(*bind));
}

std::optional<Resolver::BindContext> Resolver::bindContextFor(BindRow&& bindRow) const
{
    auto bind = std::optional<BindRow>(std::move(bindRow));
    auto unit = bindTargetUnit(*bind);
    if (!unit) return std::nullopt;
    // Just before `endmodule`: the start of its line -- or, for a target
    // on one line, the column before its end.
    SrcPos end{unit->endLine > 0 ? unit->endLine : unit->line, 0};
    if (unit->endLine <= unit->line) {
        const std::string scope = qualifiedScopeOf(*unit);
        for (const auto& span : m_db.scopeSpansOf(unit->filePath))
            if (span.scope == scope && span.line == unit->line && span.endCol > 0)
                end = {span.endLine, span.endCol - 1};
    }
    return BindContext{unit->filePath, end, *unit, std::move(*bind)};
}

std::optional<SymbolRow> Resolver::lookupInBind(const BindContext& ctx, const std::string& name,
                                                KindFilter filter) const
{
    auto r = lookupBare(ctx.path, ctx.at, name, filter);
    if (r && r->scope.empty() && r->kind != "Module" && r->kind != "Interface" &&
        r->kind != "Program" && r->kind != "Package" && r->kind != "Checker")
        return std::nullopt;
    return r;
}

std::optional<SymbolRow> Resolver::rootMember(const std::string& name) const
{
    std::vector<SymbolRow> units;
    for (auto& r : m_db.findSymbolsByName(name))
        if (isDesignUnit(r) && r.scope.empty()) units.push_back(r);
    if (units.empty()) return std::nullopt;
    return *pickBestSymbol(units, m_path);
}

// The type of `row`'s value after `indexDepth` index groups, resolved where
// the row itself was declared: the row owning its members (see
// ReceiverType), else the remaining type text for a container or a type
// that doesn't resolve. A named block is its own owner (indexed for a
// generate loop's `gen[0]`), and so is a design unit named from the top, a
// struct-typed variable declared with an inline struct.
// The built-in type text a type name stands for where it is written: a
// typedef of a container or built-in (`typedef int q_t[$];` is "$queue",
// plan.md §6.70 S1), followed through typedefs of typedefs, or a
// covergroup ("$covergroup", S5). "" for anything else.
std::string Resolver::builtinThroughType(std::string type, std::string ctxPath, SrcPos ctxAt,
                                         std::optional<SymbolRow>* covergroup) const
{
    for (int depth = 0; depth < 8 && !type.empty(); ++depth) {
        std::optional<SymbolRow> r;
        if (const auto sep = type.rfind("::"); sep != std::string::npos)
            r = memberInScope(type.substr(0, sep), type.substr(sep + 2), KindFilter::TypeLike);
        else
            r = lookupBare(ctxPath, ctxAt, type, KindFilter::TypeLike);
        if (!r) return "";
        if (r->kind == "Covergroup") {
            if (covergroup) *covergroup = r;
            return CONTAINER_COVERGROUP;
        }
        if (r->kind != "Typedef" || isForwardTypedef(*r) || r->detail.empty()) return "";
        const std::string first = firstTypeLayer(r->detail);
        if (first != r->detail || (first[0] == '$' && first.rfind("$unit::", 0) != 0) ||
            first == "mailbox" || first == "semaphore" || first == "process")
            return r->detail;
        type    = r->detail;
        ctxPath = r->filePath;
        ctxAt   = posOf(*r);
    }
    return "";
}

ReceiverType Resolver::typeOfRow(const SymbolRow& row, int indexDepth,
                                 const TypeBindings& ownerBindings) const
{
    if (row.kind == "Block" || isView(row) || (isDesignUnit(row) && indexDepth == 0))
        return {row, ""};
    // An embedded covergroup is also its instance (`cg.sample()`, §6.70 S5);
    // it owns its coverpoints and crosses (§6.72 S6), which own their
    // `option`s.
    if ((row.kind == "Covergroup" || row.kind == "Coverpoint" || row.kind == "Cross") &&
        indexDepth == 0)
        return {row, ""};
    if (row.kind == "Constraint" && indexDepth == 0) return {std::nullopt, CONTAINER_CONSTRAINT};
    std::string detail;
    if (row.kind == "Signal" || row.kind == "Parameter" || row.kind == "Member" ||
        row.kind == "Instance")
        detail = row.detail;
    else if (row.kind == "Port")
        detail = portValueType(row.detail);
    else if (isCallable(row) && indexDepth == 0)
        detail = isImplicitReturnType(row) ? implicitReturnType(row.detail)
                                           : row.detail; // return type (§6.73)
    else
        return {};
    std::string type = peelDimensionLayers(detail, indexDepth);
    if (type.empty() && indexDepth > 0) {
        // `q_t q; q[0].` -- the index layers are the typedef's (§6.70 S1).
        auto layers = splitLayers(detail);
        if (!layers.empty() && !isContainerDimensionTag(layers.back()) &&
            layers.back()[0] != '$') {
            if (std::string through = builtinThroughType(layers.back(), row.filePath, posOf(row));
                !through.empty()) {
                layers.back() = std::move(through);
                detail.clear();
                for (size_t i = 0; i < layers.size(); ++i) detail += (i ? ":" : "") + layers[i];
                type = peelDimensionLayers(detail, indexDepth);
            }
        }
    }
    if (type.empty()) {
        // `struct {...} s[4]` has detail "$fixed_array" and members under `s`.
        const auto layers = splitLayers(detail);
        const bool allPeeled = static_cast<int>(layers.size()) == indexDepth &&
                               std::all_of(layers.begin(), layers.end(), isContainerDimensionTag);
        if ((detail.empty() || allPeeled) && row.kind != "Instance" && hasMembers(row))
            return {row, ""};
        // `rand int r;`: `obj.r.rand_mode(0)` (plan.md §6.70 S4).
        if (detail.empty() && indexDepth == 0 && row.kind == "Signal" && m_db.isRandMember(row))
            return {std::nullopt, CONTAINER_RAND_VAR};
        return {};
    }
    if (firstTypeLayer(type) != type || (type[0] == '$' && type.rfind("$unit::", 0) != 0))
        return {std::nullopt, type}; // a container or a built-in type
    // plan.md §6.44 S6: a formal the owner binds (`T create()` in
    // `uvm_component_registry #(my_comp)`) is its actual; a declared
    // `C #(...)` binds C.
    ReceiverType out;
    if (auto it = ownerBindings.find(type); it != ownerBindings.end()) {
        const TypeBinding b = it->second;
        out.owner = resolveSpecialized(b.text, b.ctxPath, b.ctxAt,
                                       b.outer ? *b.outer : TypeBindings{}, &out.bindings);
    } else if (type.find('#') != std::string::npos) {
        // A return type is its written text (`uvm_component_registry
        // #(T, Tname) get()`): its actuals may be the owner's formals.
        out.owner = resolveSpecialized(type, row.filePath, posOf(row), ownerBindings,
                                       &out.bindings);
    } else {
        out.owner = resolveTypeName(type, row.filePath, posOf(row), /*valueType=*/true,
                                    &out.bindings);
        if (out.owner && out.owner->kind == "Class" && row.kind != "Instance")
            if (const auto& ta = typeArgsOf(row); !ta.args.empty())
                out.bindings = bindArgs(*out.owner, ta.args, row.filePath, posOf(row),
                                        ownerBindings);
    }
    if (out.owner) return out;
    std::optional<SymbolRow> covergroup;
    if (std::string builtin = builtinThroughType(type, row.filePath, posOf(row), &covergroup);
        !builtin.empty()) {
        if (covergroup) return {covergroup, ""}; // `g1 gi;`: gi's members are g1's (§6.72)
        return {std::nullopt, std::move(builtin)};
    }
    return {std::nullopt, type};
}

std::optional<SymbolRow> Resolver::enclosingClassRow(SrcPos at) const
{
    const std::string name = m_db.enclosingClassNameAt(m_path, at);
    if (name.empty()) return std::nullopt;
    std::optional<SymbolRow> best;
    for (auto& r : m_db.findSymbolsByName(name))
        if (r.kind == "Class" && r.filePath == m_path && r.line <= at.line && at.line <= r.endLine &&
            (!best || r.line > best->line))
            best = r;
    if (best) return best;
    // An out-of-class method body (plan.md §6.30 step D): outside the
    // class's lines, but the class is on the body's scope chain.
    for (const auto& scope : scopeChain(m_path, at))
        if (auto cls = classRowForScope(scope)) return cls;
    return std::nullopt;
}

// The type a receiver chain's value has; nullopt when a segment resolves
// to nothing, or a segment before the last has no member-owning type.
std::optional<ReceiverType> Resolver::receiverType(const std::vector<ChainSegment>& segs,
                                                   SrcPos at) const
{
    if (segs.empty()) return std::nullopt;
    const auto& first = segs[0];
    ReceiverType type;
    const bool optionHead = !first.isCall && first.indexDepth == 0 &&
                            isCoverageOptionHead(first.name);
    std::optional<CoverageLevel> definitionLevel;
    if (optionHead && first.qualifier.empty()) definitionLevel = coverageLevelAtPos(at);
    if (optionHead && !first.qualifier.empty()) {
        // `g1::type_option.`, `g1::cp::type_option.` (plan.md §6.72 S3).
        auto row = coverageRowForQualifier(first.qualifier, at);
        if (!row) return std::nullopt;
        CoverageOptionTag tag{first.name == "type_option", COV_COVERGROUP, true};
        if (row->kind == "Coverpoint") tag.level = COV_COVERPOINT;
        if (row->kind == "Cross") tag.level = COV_CROSS;
        type.builtin = coverageOptionTag(tag);
    } else if (definitionLevel) {
        // `option.` in a covergroup definition: the level it is written at.
        type.builtin = coverageOptionTag({first.name == "type_option", *definitionLevel, false});
    } else if (!first.qualifier.empty()) {
        // `uvm_factory::get().`, `pkg::cfg.` (plan.md §6.44 S4): the member
        // of the scope the qualifier names, as `A::B::name` resolves. With
        // the qualifier's specialization (`C::type_id::`, S6).
        TypeBindings qb;
        auto scope = resolveQualifierScope(first.qualifier, m_path, at, &qb);
        if (!scope) return std::nullopt;
        auto row = memberInScope(*scope, first.name,
                                 first.isCall ? KindFilter::Callable : KindFilter::Value);
        if (!row) return std::nullopt;
        const auto cls = classRowForScope(*scope);
        type = typeOfRow(*row, first.indexDepth,
                         cls ? bindingsForScope(*cls, qb, row->scope) : TypeBindings{});
    } else if (!first.isCall && first.indexDepth == 0 && first.name == "this") {
        type.owner = enclosingClassRow(at);
    } else if (!first.isCall && first.indexDepth == 0 && first.name == "$root") {
        type.builtin = "$root";
    } else if (!first.isCall && first.indexDepth == 0 && first.name == "super") {
        auto self = enclosingClassRow(at);
        if (!self) return std::nullopt;
        auto chain = classChainRows(*self);
        if (chain.size() < 2) return std::nullopt;
        type.owner = chain[1];
        type.bindings = bindingsForScope(*self, {}, qualifiedScopeOf(chain[1]));
    } else {
        const KindFilter f = first.isCall ? KindFilter::Callable : KindFilter::Value;
        auto bindCtx = bindContextAt(at); // plan.md §6.74 S2
        if (bindCtx && bindCtx->ownName(first.name)) bindCtx.reset();
        auto row = bindCtx ? lookupInBind(*bindCtx, first.name, f)
                           : lookupBare(m_path, at, first.name, f);
        if (!row) return std::nullopt;
        // An inherited member (`req` in a `uvm_driver #(my_item)` subclass,
        // S6) sees its class's formals as the cursor's class binds them.
        TypeBindings b;
        if (classRowForScope(row->scope))
            if (auto self = enclosingClassRow(at)) b = bindingsForScope(*self, {}, row->scope);
        type = typeOfRow(*row, first.indexDepth, b);
    }

    for (size_t i = 1; i < segs.size(); ++i) {
        std::optional<SymbolRow> m;
        // `cg.option`, `cg.cp.type_option` (plan.md §6.72 S3).
        if (!segs[i].isCall && segs[i].indexDepth == 0 && isCoverageOptionHead(segs[i].name)) {
            std::optional<CoverageLevel> level;
            if (type.builtin == CONTAINER_COVERGROUP) level = COV_COVERGROUP;
            if (type.owner && type.owner->kind == "Covergroup") level = COV_COVERGROUP;
            if (type.owner && type.owner->kind == "Coverpoint") level = COV_COVERPOINT;
            if (type.owner && type.owner->kind == "Cross") level = COV_CROSS;
            if (level) {
                type = {std::nullopt,
                        coverageOptionTag({segs[i].name == "type_option", *level, true})};
                continue;
            }
        }
        if (type.builtin == "$root" && !segs[i].isCall) {
            m = rootMember(segs[i].name);
        } else {
            if (!type.owner) return std::nullopt;
            m = memberOf(*type.owner, segs[i].name,
                         segs[i].isCall ? KindFilter::Callable : KindFilter::Value);
        }
        if (!m) return std::nullopt;
        const TypeBindings b = type.owner && type.owner->kind == "Class"
                                   ? bindingsForScope(*type.owner, type.bindings, m->scope)
                                   : TypeBindings{};
        type = typeOfRow(*m, segs[i].indexDepth, b);
    }
    if (!type.owner && type.builtin.empty()) return std::nullopt;
    return type;
}

// The row owning the receiver chain's members (see ReceiverType).
std::optional<SymbolRow> Resolver::resolveReceiver(const std::vector<ChainSegment>& segs,
                                                   SrcPos at) const
{
    auto type = receiverType(segs, at);
    return type ? type->owner : std::nullopt;
}

// The constructor `classScope` itself declares -- the earliest `new` row, so
// an extern prototype wins over its out-of-class body. Never an ancestor's:
// constructors are not inherited.
std::optional<SymbolRow> Resolver::constructorIn(const std::string& classScope) const
{
    std::vector<SymbolRow> rows;
    for (auto& r : m_db.findSymbolsInScope(classScope, "new"))
        if (isCallable(r)) rows.push_back(r);
    std::vector<const SymbolRow*> ptrs;
    for (auto& r : rows) ptrs.push_back(&r);
    if (ptrs.empty()) return std::nullopt;
    return *earliest(ptrs);
}

// `new` at [start, start+3), `before` its start with whitespace skipped. It
// names a constructor only by context -- never by name alone, which would
// pick an arbitrary class's:
//   - a constructor's own declaration (`function new`, `function C::new`);
//   - `super.new` (the parent class's), `C::new` / `p::C::new`;
//   - `lhs = new` / `T v = new` (the class of `lhs`, resolved as a value
//     chain; a declaration's own variable row gives its type);
//   - `return new` (the enclosing function's return type);
//   - an argument, `f(x, new)` / `f(.p(new))` (the callee's parameter type).
// Anything else (`new[n]`, a copy `new obj`) is nullopt.
std::optional<ResolvedSymbol> Resolver::resolveNew(size_t start, size_t before, SrcPos at,
                                                   int depth)
{
    const auto pos = positionForOffset(m_text, start);
    for (auto& r : m_db.findSymbolsByName("new"))
        if (isCallable(r) && r.filePath == m_path && r.line == at.line &&
            r.col == static_cast<int>(pos.character))
            if (auto own = constructorIn(r.scope)) return ResolvedSymbol{*own, true};

    // `bindings`: the class's own, when it is specialized (plan.md §6.45 S3).
    auto ctorOf = [&](const std::optional<SymbolRow>& cls,
                      const TypeBindings& bindings = {}) -> std::optional<ResolvedSymbol> {
        if (!cls) return std::nullopt;
        if (auto own = constructorIn(qualifiedScopeOf(*cls)))
            return ResolvedSymbol{*own, true, bindingsForScope(*cls, bindings, own->scope)};
        return std::nullopt;
    };

    if (scopeOpBefore(m_text, before)) {
        std::vector<std::string> segs;
        size_t i = before - 2;
        while (true) {
            skipWsBack(m_text, i);
            size_t segStart = identStartBefore(m_text, i);
            if (segStart == i) return std::nullopt;
            segs.push_back(m_text.substr(segStart, i - segStart));
            i = segStart;
            size_t k = i;
            skipWsBack(m_text, k);
            if (!scopeOpBefore(m_text, k)) break;
            i = k - 2;
        }
        std::reverse(segs.begin(), segs.end());
        auto scope = resolveQualifierScope(segs, m_path, at);
        return scope ? ctorOf(classRowForScope(*scope)) : std::nullopt;
    }

    if (before > 0 && m_text[before - 1] == '.') {
        const lsp::Position endPos = positionForOffset(m_text, start + 3);
        auto dotCtx = dotCompletionContext(m_text, endPos.line, endPos.character);
        if (!dotCtx || dotCtx->segments.size() != 1 || dotCtx->segments[0].name != "super")
            return std::nullopt;
        return ctorOf(resolveReceiver(dotCtx->segments, at));
    }

    if (const size_t kw = identStartBefore(m_text, before);
        m_text.compare(kw, before - kw, "return") == 0) {
        auto fn = enclosingFunctionRow(at);
        return fn ? ctorOf(typeOfRow(*fn, 0).owner) : std::nullopt;
    }

    if (before > 0 && (m_text[before - 1] == '(' || m_text[before - 1] == ','))
        return ctorOf(argumentType(before, start, depth));

    // `lhs = new`: re-read `lhs` as a receiver chain by appending a '.'.
    if (before < 2 || m_text[before - 1] != '=' ||
        std::string_view("=!<>+-*/%&|^").find(m_text[before - 2]) != std::string_view::npos)
        return std::nullopt;
    size_t lhsEnd = before - 1;
    skipWsBack(m_text, lhsEnd);
    std::string probe = m_text.substr(0, lhsEnd) + ".";
    const lsp::Position probePos = positionForOffset(probe, probe.size());
    auto lhs = dotCompletionContext(probe, probePos.line, probePos.character);
    if (!lhs || lhs->segments.empty()) return std::nullopt;
    auto type = receiverType(lhs->segments, at); // `f = new` of `fifo #(item) f`
    return type ? ctorOf(type->owner, type->bindings) : std::nullopt;
}

// The Function whose body holds `at`: the innermost function frame on
// the scope chain, its first declaration (an extern prototype before its
// out-of-class body). nullopt inside a task, or outside any function.
std::optional<SymbolRow> Resolver::enclosingFunctionRow(SrcPos at) const
{
    for (const auto& scope : scopeChain(m_path, at)) {
        const auto sep = scope.rfind("::");
        if (sep == std::string::npos) continue; // a top-level unit, not a body
        const std::string parent = scope.substr(0, sep), name = scope.substr(sep + 2);
        std::vector<SymbolRow> rows;
        for (auto& r : m_db.findSymbolsInScope(parent, name))
            if (isCallable(r)) rows.push_back(r);
        if (rows.empty()) continue;
        std::vector<const SymbolRow*> ptrs;
        for (auto& r : rows) ptrs.push_back(&r);
        const SymbolRow* fn = earliest(ptrs);
        if (fn->kind != "Function") return std::nullopt;
        return *fn;
    }
    return std::nullopt;
}

// The class of the argument `new` at `start` is passed as -- `before` is
// just past the '(' or ',' in front of it: the callee's parameter named by
// `.name(`, else the one at its comma position. Only a call whose callee
// resolves exactly to a Function/Task (a constructor included).
std::optional<SymbolRow> Resolver::argumentType(size_t before, size_t start, int depth)
{
    std::optional<std::string> named;
    size_t argStart = start;
    if (m_text[before - 1] == '(' && isNamedConnectionParen(m_text, before - 1)) {
        size_t i = before - 1;
        skipWsBack(m_text, i);
        const size_t idStart = identStartBefore(m_text, i);
        named = m_text.substr(idStart, i - idStart);
        argStart = before - 1;
    }
    auto paren = findEnclosingParen(m_text, argStart);
    if (!paren) return std::nullopt;
    auto owner = connectionOwner(*paren, depth);
    if (!owner || owner->paramList || !isCallable(owner->row)) return std::nullopt;
    const auto ports = m_db.portsOf(qualifiedScopeOf(owner->row));

    const SymbolRow* port = nullptr;
    if (named) {
        for (auto& p : ports)
            if (p.name == *named) port = &p;
    } else {
        size_t index = 0;
        int nest = 0;
        for (size_t i = *paren + 1; i < start; ++i) {
            const char c = m_text[i];
            if (c == '(' || c == '[' || c == '{') ++nest;
            else if (c == ')' || c == ']' || c == '}') --nest;
            else if (c == ',' && nest == 0) ++index;
        }
        if (index < ports.size()) port = &ports[index];
    }
    return port ? typeOfRow(*port, 0).owner : std::nullopt;
}

// For a named connection inside the parens at `paren`: the module/interface/
// program being instantiated (port list, or `#(` parameter list), or the
// function/task being called.
std::optional<Resolver::Owner> Resolver::connectionOwner(size_t paren, int depth)
{
    auto ownerAt = [&](size_t identStart) -> std::optional<SymbolRow> {
        auto r = resolveAt(identStart, depth + 1);
        if (!r) return std::nullopt;
        return r->row;
    };

    size_t i = paren;
    skipWsBack(m_text, i);

    // `Type #(` -- a parameter value assignment list.
    if (i > 0 && m_text[i - 1] == '#') {
        size_t j = i - 1;
        skipWsBack(m_text, j);
        size_t start = identStartBefore(m_text, j);
        if (start == j) return std::nullopt;
        auto owner = ownerAt(start);
        if (owner && (isDesignUnit(*owner) || owner->kind == "Class")) return Owner{*owner, true};
        return std::nullopt;
    }

    const size_t xStart = identStartBefore(m_text, i);
    if (xStart == i) return std::nullopt;
    size_t j = xStart;
    skipWsBack(m_text, j);

    // `Type #(...) inst (`
    if (j > 0 && m_text[j - 1] == ')') {
        size_t open = matchingOpenParen(m_text, j - 1);
        if (open == std::string::npos) return std::nullopt;
        size_t k = open;
        skipWsBack(m_text, k);
        if (k == 0 || m_text[k - 1] != '#') return std::nullopt;
        --k;
        skipWsBack(m_text, k);
        size_t tStart = identStartBefore(m_text, k);
        if (tStart == k) return std::nullopt;
        auto owner = ownerAt(tStart);
        if (owner && isDesignUnit(*owner)) return Owner{*owner, false};
        return std::nullopt;
    }

    // `Type inst (`
    if (j > 0 && isIdChar(m_text[j - 1])) {
        size_t tStart = identStartBefore(m_text, j);
        if (auto owner = ownerAt(tStart); owner && isDesignUnit(*owner)) return Owner{*owner, false};
    }

    // `callee (` -- a function/task called with named arguments.
    if (auto owner = ownerAt(xStart); owner && isCallable(*owner)) return Owner{*owner, false};
    return std::nullopt;
}

std::optional<ResolvedSymbol> Resolver::resolveAt(size_t offset, int depth)
{
    if (depth > kMaxDepth || offset > m_text.size()) return std::nullopt;

    size_t start = offset, end = offset;
    while (start > 0 && isIdChar(m_text[start - 1])) --start;
    while (end < m_text.size() && isIdChar(m_text[end])) ++end;
    // `\a+b`: the whole name (plan.md §6.77 S2). Only on its `\`, or on a
    // word with something other than white space before it, can the cursor
    // be in one; this runs on every lookup (many off any word), so the
    // common case skips the scan (it cost references 4% on UVM).
    if ((start == end && offset < m_text.size() && m_text[offset] == '\\') ||
        (start < end && start > 0 && !std::isspace(static_cast<unsigned char>(m_text[start - 1]))))
        if (auto esc = escapedSpanAt(m_text, offset)) std::tie(start, end) = *esc;
    if (start == end) return std::nullopt;
    const std::string word = m_text.substr(start, end - start);
    if (std::isdigit(static_cast<unsigned char>(word[0]))) return std::nullopt;
    const SrcPos at = posAt(m_text, start);

    const size_t after = skipWsFwd(m_text, end);
    const bool followedByScope = after + 1 < m_text.size() && m_text[after] == ':' &&
                                 m_text[after + 1] == ':';
    const bool followedByParen = after < m_text.size() && m_text[after] == '(';

    size_t before = start;
    skipWsBack(m_text, before);

    if (word == "new") return resolveNew(start, before, at, depth);

    // 1. `A::B::word`
    if (scopeOpBefore(m_text, before)) {
        std::vector<std::string> segs;
        size_t i = before - 2;
        while (true) {
            skipWsBack(m_text, i);
            const size_t written = i; // the segment's end, its `#(...)` included
            if (i > 0 && m_text[i - 1] == ')') { // `C#(params)::`
                size_t open = matchingOpenParen(m_text, i - 1);
                if (open == std::string::npos) return fallback(word);
                i = open;
                skipWsBack(m_text, i);
                if (i == 0 || m_text[i - 1] != '#') return fallback(word);
                --i;
                skipWsBack(m_text, i);
            }
            size_t segStart = identStartBefore(m_text, i);
            if (segStart == i) return fallback(word);
            // Kept with its `#(...)`, which binds the class (plan.md §6.45 S2).
            segs.push_back(m_text.substr(segStart, written - segStart));
            i = segStart;
            size_t k = i;
            skipWsBack(m_text, k);
            if (!scopeOpBefore(m_text, k)) break;
            i = k - 2;
        }
        std::reverse(segs.begin(), segs.end());
        // `g1::a`, `g1::type_option` (plan.md §6.72): a covergroup's
        // coverpoint or cross; its options are no row.
        if (auto cov = coverageRowForQualifier(segs, at)) {
            if (isCoverageOptionHead(word)) return std::nullopt;
            if (auto m = memberInScope(qualifiedScopeOf(*cov), word, KindFilter::Any))
                return ResolvedSymbol{*m, true};
            return std::nullopt;
        }
        TypeBindings qb;
        auto scope = resolveQualifierScope(segs, m_path, at, &qb);
        if (!scope) return fallback(word);
        const KindFilter prefer = followedByScope ? KindFilter::ScopeLike
                                : followedByParen ? KindFilter::Callable
                                                  : KindFilter::Any;
        if (auto m = memberInScope(*scope, word, prefer)) {
            const auto cls = classRowForScope(*scope);
            return ResolvedSymbol{*m, true,
                                  cls ? bindingsForScope(*cls, qb, m->scope) : TypeBindings{}};
        }
        if (followedByScope)
            if (auto td = memberInScope(*scope, word, KindFilter::Typedef))
                return ResolvedSymbol{*td, true};
        return std::nullopt;
    }

    // 2./3. `.word`
    if (before > 0 && m_text[before - 1] == '.') {
        size_t dot = before - 1;
        size_t k = dot;
        skipWsBack(m_text, k);
        if (k == 0 || m_text[k - 1] == '(' || m_text[k - 1] == ',') {
            auto paren = findEnclosingParen(m_text, dot);
            if (!paren) return fallback(word);
            auto owner = connectionOwner(*paren, depth);
            if (!owner) return fallback(word);
            for (auto& r : m_db.findSymbolsInScope(qualifiedScopeOf(owner->row), word))
                if (owner->paramList ? r.kind == "Parameter" || r.kind == "TypeParameter"
                                     : r.kind == "Port")
                    return ResolvedSymbol{r, true};
            return std::nullopt;
        }

        const lsp::Position endPos = positionForOffset(m_text, end);
        auto dotCtx = dotCompletionContext(m_text, endPos.line, endPos.character);
        if (!dotCtx || dotCtx->prefix != word) return fallback(word);
        if (dotCtx->segments.size() == 1 && dotCtx->segments[0].name == "$root" &&
            !dotCtx->segments[0].isCall && dotCtx->segments[0].indexDepth == 0) {
            if (auto unit = rootMember(word)) return ResolvedSymbol{*unit, true};
            return std::nullopt;
        }
        auto type = receiverType(dotCtx->segments, at);
        // An option's member is no row, and no other `weight` (§6.72).
        if (type && parseCoverageOptionTag(type->builtin)) return std::nullopt;
        // A language type's member (`q.size`, `s.len`) is no declaration:
        // never a same-named method elsewhere (plan.md §6.76 S2).
        if (type && !type->owner && isBuiltinType(type->builtin)) return std::nullopt;
        if (!type || !type->owner) return fallback(word);
        const SymbolRow& owner = *type->owner;
        const KindFilter prefer = followedByParen ? KindFilter::Callable : KindFilter::Value;
        if (auto m = memberOf(owner, word, prefer))
            return ResolvedSymbol{*m, true,
                                  owner.kind == "Class"
                                      ? bindingsForScope(owner, type->bindings, m->scope)
                                      : TypeBindings{}};
        return std::nullopt;
    }

    // 4. bare `word`
    // A covergroup's own `option` is built in (plan.md §6.72).
    if (isCoverageOptionHead(word) && coverageLevelAt(m_text, start)) return std::nullopt;
    const KindFilter filter = followedByScope ? KindFilter::ScopeLike : KindFilter::Any;
    // In a bind's instantiation, the target's names only (plan.md §6.74 S2).
    if (const auto bindCtx = bindContextAt(at); bindCtx && !bindCtx->ownName(word)) {
        if (auto r = lookupInBind(*bindCtx, word, filter)) return ResolvedSymbol{*r, true};
        return std::nullopt;
    }
    if (auto r = lookupBare(m_path, at, word, filter)) {
        // An inherited member (`req` in a `uvm_driver #(my_item)` subclass)
        // sees its class's formals as the cursor's class binds them.
        // Only a class with formals can bind anything: most names skip this.
        TypeBindings b;
        if (auto owner = classRowForScope(r->scope); owner && !typeArgsOf(*owner).params.empty())
            if (auto self = enclosingClassRow(at)) b = bindingsForScope(*self, {}, r->scope);
        return ResolvedSymbol{*r, true, std::move(b)};
    }
    // A declaration no lexical chain reaches (a struct member) is still
    // itself when the cursor is on its name.
    for (auto& r : m_db.findSymbolsByName(word))
        if (r.filePath == m_path && r.line == at.line && r.col == at.col)
            return ResolvedSymbol{r, true};
    // Declared further down a scope around the use (plan.md §6.76 S1): not
    // visible here, but the declaration the use means.
    for (const auto& scope : scopeChain(m_path, at)) {
        std::optional<SymbolRow> later;
        for (auto& r : m_db.findSymbolsInScope(scope, word))
            if (r.filePath == m_path && kindMatches(r, filter) &&
                (r.line > at.line || (r.line == at.line && r.col > at.col)) &&
                (!later || r.line < later->line || (r.line == later->line && r.col < later->col)))
                later = r;
        if (later) {
            ResolvedSymbol s{*later, false};
            s.declaredLater = true;
            return s;
        }
    }
    return fallback(word);
}

} // namespace

namespace {
std::string substituteFormalsAt(const std::string& text, const TypeBindings& bindings,
                                std::vector<std::pair<std::string, std::string>>* used,
                                int depth)
{
    if (bindings.empty() || depth > 8) return text;
    std::string out;
    for (size_t i = 0; i < text.size();) {
        const char c = text[i];
        if (c == '"') { // a string literal, copied as it is
            size_t j = i + 1;
            while (j < text.size() && text[j] != '"') j += text[j] == '\\' ? 2 : 1;
            j = std::min(j + 1, text.size());
            out += text.substr(i, j - i);
            i = j;
            continue;
        }
        if (!isIdChar(c) || std::isdigit(static_cast<unsigned char>(c))) {
            // a number's digits and letters (`8'hFF`) stay together
            size_t j = i + 1;
            if (std::isdigit(static_cast<unsigned char>(c)))
                while (j < text.size() && isIdChar(text[j])) ++j;
            out += text.substr(i, j - i);
            i = j;
            continue;
        }
        size_t j = i;
        while (j < text.size() && isIdChar(text[j])) ++j;
        const std::string id = text.substr(i, j - i);
        const bool qualified = (i > 0 && text[i - 1] == '.') ||
                               (i > 1 && text[i - 1] == ':' && text[i - 2] == ':');
        auto it = qualified ? bindings.end() : bindings.find(id);
        if (it == bindings.end()) {
            out += id;
        } else {
            const TypeBinding& b = it->second;
            const std::string actual =
                b.outer ? substituteFormalsAt(b.text, *b.outer, nullptr, depth + 1) : b.text;
            out += actual;
            if (used && std::none_of(used->begin(), used->end(),
                                     [&](const auto& u) { return u.first == id; }))
                used->emplace_back(id, actual);
        }
        i = j;
    }
    return out;
}
} // namespace

std::string substituteFormals(const std::string& text, const TypeBindings& bindings,
                              std::vector<std::pair<std::string, std::string>>* used)
{
    return substituteFormalsAt(text, bindings, used, 0);
}

std::string bindingsNote(const std::vector<std::pair<std::string, std::string>>& used)
{
    std::string out;
    for (const auto& [formal, actual] : used)
        out += (out.empty() ? "with " : ", ") + formal + " = " + actual;
    return out;
}

std::optional<ResolvedSymbol> resolveSymbolAt(SymbolDatabase& db, const std::string& path,
                                              const std::string& text, unsigned line,
                                              unsigned character)
{
    auto offset = offsetOf(text, line, character);
    if (!offset) return std::nullopt;
    return Resolver(db, path, text).resolveAt(*offset, 0);
}

std::vector<std::optional<ResolvedSymbol>> resolveSymbolsAt(
    SymbolDatabase& db, const std::string& path, const std::string& text,
    const std::vector<std::pair<unsigned, unsigned>>& positions)
{
    Resolver resolver(db, path, text);
    // Many positions (the call check's): each file's scopes read once. A
    // file with a scope per sequence/property made a query per position
    // grow with the file (plan.md §6.49 S4).
    if (positions.size() > 1) resolver.cacheScopes();
    std::vector<std::optional<ResolvedSymbol>> results;
    results.reserve(positions.size());
    for (auto [line, character] : positions) {
        auto offset = offsetOf(text, line, character);
        results.push_back(offset ? resolver.resolveAt(*offset, 0) : std::nullopt);
    }
    return results;
}

namespace {

// A built-in type's name as a reader writes it.
std::string builtinTypeName(const std::string& typeText)
{
    const std::string first = firstTypeLayer(typeText);
    static const std::pair<const char*, const char*> kNames[] = {
        {CONTAINER_QUEUE, "queue"},          {CONTAINER_ASSOC, "associative array"},
        {CONTAINER_DYNAMIC_ARRAY, "dynamic array"}, {CONTAINER_FIXED_ARRAY, "array"},
        {CONTAINER_STRING, "string"},        {CONTAINER_EVENT, "event"},
        {CONTAINER_ENUM, "enum"},            {CONTAINER_COVERGROUP, "covergroup"},
        {CONTAINER_RAND_VAR, "rand variable"}, {CONTAINER_CONSTRAINT, "constraint"}};
    for (const auto& [tag, name] : kNames)
        if (first == tag) return name;
    return first;
}

} // namespace

std::optional<BuiltinMemberAt> builtinMemberAt(SymbolDatabase& db, const std::string& path,
                                               const std::string& text, unsigned line,
                                               unsigned character)
{
    const std::string blanked = blankCommentsAndStrings(text);
    auto offset = offsetOf(blanked, line, character);
    if (!offset) return std::nullopt;
    size_t b = *offset, e = *offset;
    while (b > 0 && isIdChar(blanked[b - 1])) --b;
    while (e < blanked.size() && isIdChar(blanked[e])) ++e;
    if (b == e) return std::nullopt;
    const std::string word = blanked.substr(b, e - b);
    size_t before = b;
    skipWsBack(blanked, before);
    if (before == 0 || blanked[before - 1] != '.') return std::nullopt;

    const lsp::Position endPos = positionForOffset(blanked, e);
    const auto dot = dotCompletionContext(blanked, endPos.line, endPos.character);
    if (!dot || dot->prefix != word) return std::nullopt;
    const auto type = resolveReceiverType(db, path, blanked, dot->segments, posAt(blanked, b));
    if (!type) return std::nullopt;
    auto find = [&](std::span<const BuiltinMethod> table) -> const BuiltinMethod* {
        for (const auto& m : table)
            if (m.name == word) return &m;
        return nullptr;
    };
    if (!type->owner) {
        if (!isBuiltinType(type->builtin)) return std::nullopt;
        if (const auto* m = find(builtinMethodsFor(firstTypeLayer(type->builtin))))
            return BuiltinMemberAt{m, builtinTypeName(type->builtin)};
        return std::nullopt;
    }
    if (type->owner->kind != "Class") return std::nullopt;
    // Only when the class (or an ancestor) doesn't declare it.
    const std::string scope = type->owner->scope.empty()
                                  ? "$unit::" + type->owner->name
                                  : type->owner->scope + "::" + type->owner->name;
    for (const auto& cls : db.baseClassChain(scope, path))
        if (!db.findSymbolsInScope(cls, word).empty()) return std::nullopt;
    if (const auto* m = find(RANDOMIZE_METHODS)) return BuiltinMemberAt{m, type->owner->name};
    return std::nullopt;
}

std::vector<std::string> builtinMemberParams(const BuiltinMethod& member)
{
    std::vector<std::string> out;
    const std::string_view d = member.detail;
    const size_t open = d.find('(');
    if (open == std::string_view::npos) return out;
    int depth = 0;
    size_t start = open + 1;
    for (size_t i = open; i < d.size(); ++i) {
        const char c = d[i];
        if (c == '(' || c == '[' || c == '{') {
            if (depth++ == 0) start = i + 1;
        } else if (c == ')' || c == ']' || c == '}') {
            if (--depth == 0) {
                std::string p{d.substr(start, i - start)};
                while (!p.empty() && p.front() == ' ') p.erase(0, 1);
                while (!p.empty() && p.back() == ' ') p.pop_back();
                if (!p.empty()) out.push_back(p);
                break;
            }
        } else if (c == ',' && depth == 1) {
            std::string p{d.substr(start, i - start)};
            while (!p.empty() && p.front() == ' ') p.erase(0, 1);
            while (!p.empty() && p.back() == ' ') p.pop_back();
            out.push_back(p);
            start = i + 1;
        }
    }
    return out;
}

std::vector<std::optional<SymbolRow>> resolveCallees(SymbolDatabase& db, const std::string& path,
                                                     const std::string& text,
                                                     const std::vector<CallRecord>& calls)
{
    std::vector<std::optional<SymbolRow>> callees(calls.size());
    std::vector<std::pair<unsigned, unsigned>> positions;
    std::vector<size_t> callOf; // positions[i] is calls[callOf[i]]'s name
    // A name no function or task has anywhere resolves to none: a sequence
    // or property instance (`s_req(a)`), a macro-made name. Skipped without
    // the visible-set lookup -- 2000 of them in one file took 1.5 s, then
    // 3 s once sequences and properties became scopes (plan.md §6.49 S4).
    std::unordered_map<std::string, bool> anyCallable;
    for (size_t c = 0; c < calls.size(); ++c) {
        const CallRecord& call = calls[c];
        auto it = anyCallable.find(call.calleeName);
        if (it == anyCallable.end()) {
            const auto rows = db.findSymbolsByName(call.calleeName);
            it = anyCallable
                     .emplace(call.calleeName,
                              std::any_of(rows.begin(), rows.end(),
                                          [](const SymbolRow& r) { return isCallable(r); }))
                     .first;
        }
        if (!it->second) continue;
        if (!nameAt(text, call.nameLine, call.nameColumn, call.calleeName)) continue;
        positions.emplace_back(call.nameLine - 1, call.nameColumn);
        callOf.push_back(c);
    }

    auto resolved = resolveSymbolsAt(db, path, text, positions);
    for (size_t i = 0; i < resolved.size(); ++i) {
        const auto& r = resolved[i];
        if (r && r->exact && isCallable(r->row)) callees[callOf[i]] = r->row;
    }
    return callees;
}

std::optional<BindTarget> bindTargetAt(SymbolDatabase& db, const std::string& path,
                                       const std::string& text, SrcPos at)
{
    if (!db.hasBinds()) return std::nullopt;
    auto ctx = Resolver(db, path, text).bindContextAt(at);
    if (!ctx) return std::nullopt;
    // Only in its parameter or port connections: before the first `(` a
    // name typed is the bound type or the target, both the bind's own.
    const auto& b = ctx->bind.bind;
    const auto from = offsetOf(text, b.line - 1, b.column);
    const auto to   = offsetOf(text, at.line - 1, at.col);
    if (!from || !to || *to < *from ||
        text.find('(', *from) >= *to)
        return std::nullopt;
    return BindTarget{ctx->path, ctx->at, ctx->target};
}

std::optional<ReceiverType> resolveReceiverType(SymbolDatabase& db, const std::string& path,
                                                const std::string& text,
                                                const std::vector<ChainSegment>& segments,
                                                SrcPos at)
{
    return Resolver(db, path, text).receiverTypeOf(segments, at);
}

std::optional<QualifierScope> resolveQualifier(SymbolDatabase& db, const std::string& path,
                                               const std::string& text,
                                               const std::vector<std::string>& qualifier, SrcPos at)
{
    return Resolver(db, path, text).qualifierScopeOf(qualifier, at);
}

std::map<std::string, TypeBindings> classMemberBindings(SymbolDatabase& db,
                                                        const std::string& path,
                                                        const std::string& text,
                                                        const std::string& classScope,
                                                        const TypeBindings& bindings)
{
    return Resolver(db, path, text).memberBindingsOf(classScope, bindings);
}

std::vector<SymbolRow> topLevelDesignUnits(SymbolDatabase& db)
{
    std::vector<SymbolRow> units;
    for (auto& r : db.findSymbolsInScope(""))
        if (isDesignUnit(r)) units.push_back(r);
    return units;
}

std::vector<SymbolRow> viewMembers(SymbolDatabase& db, const SymbolRow& view)
{
    const std::string noText;
    Resolver resolver(db, view.filePath, noText);
    std::vector<SymbolRow> rows;
    for (const auto& name : viewMemberNames(view.detail))
        if (auto m = resolver.memberOf(view, name, KindFilter::Value)) rows.push_back(*m);
    return rows;
}

namespace {
bool sameDeclaration(const SymbolRow& a, const SymbolRow& b)
{
    return a.filePath == b.filePath && a.line == b.line && a.col == b.col && a.name == b.name &&
           a.kind == b.kind;
}
} // namespace

std::vector<SymbolRow> classSupertypes(SymbolDatabase& db, const SymbolRow& cls)
{
    const std::string noText;
    Resolver resolver(db, cls.filePath, noText);
    std::vector<SymbolRow> out;
    for (const auto& name : db.supertypeNamesOf(cls))
        if (auto r = resolver.supertypeOf(cls, name))
            if (!sameDeclaration(*r, cls)) out.push_back(*r);
    return out;
}

namespace {
std::string lastSegmentOf(const std::string& t)
{
    const auto sep = t.rfind("::");
    return sep == std::string::npos ? t : t.substr(sep + 2);
}

// The candidates (classes naming cls.name as a supertype) that mean `cls`.
std::vector<SymbolRow> subclassesAmong(SymbolDatabase& db, const SymbolRow& cls,
                                       const std::vector<const SymbolDatabase::ClassCandidate*>& cands)
{
    std::vector<SymbolRow> out;
    if (cls.kind != "Class" || cands.empty()) return out;
    // The written name needs no resolution when nothing else could be
    // meant by it: one class of that name, and no typedef or type
    // parameter that might alias another.
    bool unique = true;
    int classes = 0;
    for (const auto& r : db.findSymbolsByName(cls.name)) {
        if (r.kind == "Class") ++classes;
        if ((r.kind == "Typedef" && !isForwardTypedef(r)) || r.kind == "TypeParameter")
            unique = false;
    }
    unique = unique && classes == 1;
    const std::string noText;
    for (const auto* cand : cands) {
        if (sameDeclaration(cand->row, cls)) continue;
        Resolver resolver(db, cand->row.filePath, noText);
        for (const auto& name : cand->supertypes) {
            if (lastSegmentOf(name) != cls.name) continue;
            bool match = unique;
            if (!match)
                if (auto r = resolver.supertypeOf(cand->row, name)) match = sameDeclaration(*r, cls);
            if (match) {
                out.push_back(cand->row);
                break;
            }
        }
    }
    return out;
}
} // namespace

std::vector<SymbolRow> directSubclasses(SymbolDatabase& db, const SymbolRow& cls)
{
    const auto cands = db.classesNamingSupertype(cls.name);
    std::vector<const SymbolDatabase::ClassCandidate*> ptrs;
    for (const auto& c : cands) ptrs.push_back(&c);
    return subclassesAmong(db, cls, ptrs);
}

std::vector<SymbolRow> allSubclasses(SymbolDatabase& db, const SymbolRow& cls)
{
    // Every class with a supertype once, indexed by each supertype's last
    // name segment.
    const auto all = db.classesWithSupertypes();
    std::unordered_map<std::string, std::vector<const SymbolDatabase::ClassCandidate*>> byName;
    for (const auto& c : all) {
        std::set<std::string> names;
        for (const auto& t : c.supertypes) names.insert(lastSegmentOf(t));
        for (const auto& n : names) byName[n].push_back(&c);
    }
    std::vector<SymbolRow> out;
    std::set<std::tuple<std::string, int, int>> seen{{cls.filePath, cls.line, cls.col}};
    std::vector<SymbolRow> work{cls};
    while (!work.empty()) {
        const SymbolRow cur = work.back();
        work.pop_back();
        auto it = byName.find(cur.name);
        if (it == byName.end()) continue;
        for (auto& sub : subclassesAmong(db, cur, it->second))
            if (seen.insert({sub.filePath, sub.line, sub.col}).second) {
                out.push_back(sub);
                work.push_back(sub);
            }
    }
    return out;
}

std::optional<SymbolRow> typeDefinitionOf(SymbolDatabase& db, const ResolvedSymbol& sym)
{
    const std::string noText;
    return Resolver(db, sym.row.filePath, noText).typeDefinitionOf(sym.row, sym.bindings);
}

SymbolRow overrideFamilyRoot(SymbolDatabase& db, const SymbolRow& row)
{
    const std::string noText;
    return Resolver(db, row.filePath, noText).overrideFamilyRoot(row);
}

// ---- Declared type references (plan.md §6.21 step 3) ----

std::optional<std::string> Resolver::typeRefProblem(const std::string& path,
                                                    const TypeRefRecord& ref,
                                                    TypeRefCache& cache,
                                                    TypeRefCache* typeCache) const
{
    // `typeCache`, for a name that may be a value: what the type check has
    // found visible counts too, and a type found here is one for it
    // (plan.md §6.48 S2) -- each name is looked up once.
    std::vector<TypeRefCache*> caches{&cache};
    if (typeCache) caches.push_back(typeCache);
    const SrcPos at{ref.line, ref.column};
    const std::string& name = ref.name;
    // A name in `#(...)` or a cast may be a value (plan.md §6.48 S2):
    // anything of that name will do.
    const KindFilter want = ref.maybeValue ? KindFilter::Any : KindFilter::TypeLike;
    const std::string what = ref.maybeValue ? "type or parameter" : "type";

    if (!ref.qualifier.empty()) {
        for (auto* c : caches)
            if (c->qualified.count({ref.qualifier, name})) return std::nullopt;
        std::vector<std::string> segs;
        for (size_t start = 0;;) {
            const size_t sep = ref.qualifier.find("::", start);
            segs.push_back(ref.qualifier.substr(start, sep == std::string::npos ? sep : sep - start));
            if (sep == std::string::npos) break;
            start = sep + 2;
        }
        // `std::process`; `T::type_id` -- what a type parameter holds is
        // unknown here.
        if (segs[0] == "std") return std::nullopt;
        if (lookupBare(path, at, segs[0], KindFilter::TypeParameter)) return std::nullopt;
        const auto scope = resolveQualifierScope(segs, path, at);
        if (!scope) {
            for (auto& r : m_db.findSymbolsByName(segs[0]))
                if (r.kind == "Package" || kindMatches(r, KindFilter::TypeLike))
                    return std::nullopt; // exists, but we can't follow it
            return "unknown package or class '" + segs[0] + "'";
        }
        if (auto m = memberInScope(*scope, name, want); m && kindMatches(*m, want)) {
            cache.qualified.insert({ref.qualifier, name});
            if (typeCache && kindMatches(*m, KindFilter::TypeLike))
                typeCache->qualified.insert({ref.qualifier, name});
            return std::nullopt;
        }
        return "unknown " + what + " '" + name + "' in '" + ref.qualifier + "'";
    }

    if (isBuiltinClass(name)) return std::nullopt;
    const auto chain = scopeChain(path, at);
    // A top-level declaration is keyed by its file.
    auto scopeKey = [&](const std::string& s) { return s.empty() ? "\x1F" + path : s; };
    const std::string inner = chain.empty() ? "" : chain.front();
    for (auto* c : caches) {
        if (auto it = c->declaredIn.find(name); it != c->declaredIn.end())
            for (const auto& s : chain)
                if (it->second.count(scopeKey(s))) return std::nullopt;
        if (c->seen.count({path, inner, name})) return std::nullopt;
    }

    // Any visible declaration will do, not just the innermost: the visible
    // set first (one query), the walk through class members and ancestors
    // only when that has none.
    std::optional<SymbolRow> found;
    for (auto& r : m_db.findSymbolsVisibleAt(path, at, name, &chain))
        if (kindMatches(r, want)) {
            found = std::move(r);
            break;
        }
    if (!found) found = lookupBare(path, at, name, want);
    if (auto r = found) {
        for (auto* c : caches) {
            if (c == typeCache && !kindMatches(*r, KindFilter::TypeLike)) continue;
            if (std::find(chain.begin(), chain.end(), r->scope) != chain.end() &&
                (!r->scope.empty() || r->filePath == path))
                c->declaredIn[name].insert(scopeKey(r->scope));
            else
                c->seen.insert({path, inner, name}); // imported, inherited, another file's
        }
        return std::nullopt;
    }

    // Not visible: say whether it exists somewhere else.
    std::vector<std::string> where;
    // Where a value counts: a package's or class's parameter or enum
    // literal, not another module's signal.
    auto counts = [&](const SymbolRow& r) {
        return kindMatches(r, KindFilter::TypeLike) ||
               (ref.maybeValue && (r.kind == "Parameter" || r.kind == "EnumLiteral"));
    };
    for (auto& r : m_db.findSymbolsByName(name))
        if (counts(r)) {
            const std::string s = r.scope.empty() ? "the compilation unit" : displayScope(r.scope);
            if (std::find(where.begin(), where.end(), s) == where.end()) where.push_back(s);
        }
    if (where.empty()) return "unknown " + what + " '" + name + "'";
    std::string list;
    for (const auto& s : where) list += (list.empty() ? "" : ", ") + s;
    return what + " '" + name + "' is not visible here (declared in " + list +
           "; missing import?)";
}

std::vector<std::optional<std::string>> checkTypeRefs(
    SymbolDatabase& db, const std::string& path,
    const std::unordered_map<std::string, std::string>& texts,
    const std::vector<TypeRefRecord>& refs)
{
    std::vector<std::optional<std::string>> problems(refs.size());
    const std::string noText;
    Resolver resolver(db, path, noText);
    resolver.cacheScopes();
    // Apart for the names that may be values (plan.md §6.48 S2): a value
    // found visible says nothing about a type of that name.
    TypeRefCache cache, valueCache;
    // Each text's line starts, so testing a name's position doesn't rescan
    // the file from its start.
    std::unordered_map<std::string, std::vector<size_t>> lineStarts;
    auto writtenAt = [&](const std::string& text, const std::string& file, const TypeRefRecord& ref) {
        auto& starts = lineStarts[file];
        if (starts.empty()) {
            starts.push_back(0);
            for (size_t i = 0; i < text.size(); ++i)
                if (text[i] == '\n') starts.push_back(i + 1);
        }
        if (ref.line < 1 || ref.column < 0 || static_cast<size_t>(ref.line) > starts.size())
            return false;
        const size_t lineStart = starts[ref.line - 1];
        const size_t lineEnd = static_cast<size_t>(ref.line) < starts.size()
                                   ? starts[ref.line] - 1 : text.size();
        const size_t at = lineStart + ref.column;
        if (at + ref.name.size() > lineEnd || text.compare(at, ref.name.size(), ref.name) != 0)
            return false;
        const char next = at + ref.name.size() < text.size() ? text[at + ref.name.size()] : ' ';
        return !(std::isalnum(static_cast<unsigned char>(next)) || next == '_' || next == '$');
    };
    for (size_t i = 0; i < refs.size(); ++i) {
        const std::string& file = refs[i].file.empty() ? path : refs[i].file;
        if (auto t = texts.find(file); t != texts.end() && !writtenAt(t->second, file, refs[i]))
            continue;
        // A type or parameter in a bind's connections is the target's
        // (plan.md §6.74 S2): visible there, no warning.
        if (db.hasBinds() && refs[i].qualifier.empty())
            if (const auto bind = db.bindAt(file, {refs[i].line, refs[i].column}))
                if (bind->bind.instType != refs[i].name &&
                    resolver.lookupFromBind(*bind, refs[i].name))
                    continue;
        problems[i] = refs[i].maybeValue
                          ? resolver.typeRefProblem(file, refs[i], valueCache, &cache)
                          : resolver.typeRefProblem(file, refs[i], cache);
    }
    return problems;
}
