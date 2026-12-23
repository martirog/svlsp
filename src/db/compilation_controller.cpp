#include "db/compilation_controller.h"
#include <svfront/compiler_directive_stripper.h>
#include <svfront/content_hash.h>
#include <svfront/file_utils.h>
#include <svfront/sv_preprocessor.h>
#include "compiler/sv_tree_walker.h"
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <functional>
#include <optional>
#include <ostream>
#include <set>
#include <sstream>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <iterator>

namespace {

// plan.md §6.40 D5: one Information note per `include in the compiled file
// whose file -- or a file it reads in turn -- has include or preprocessor
// errors, on that directive. Those errors are on the file they are in, and
// an editor shows a file's diagnostics only while it is open: the compiled
// file showed only what followed from them ("undefined macro"). Include
// errors are named first (the likely cause of the rest), then the others,
// each in the order found; two are named, the rest counted.
std::vector<svfront::ParseError> includeNotes(const std::vector<svfront::PreprocessorError>& errors,
                                     const std::vector<svfront::IncludeSite>& sites)
{
    // The site in the compiled file that `file` is read through.
    auto outerSite = [&](const std::string& file) -> const svfront::IncludeSite* {
        std::string cur = file;
        for (int depth = 0; depth < 64; ++depth) {
            const auto it = std::find_if(sites.begin(), sites.end(),
                                         [&](const svfront::IncludeSite& s) { return s.file == cur; });
            if (it == sites.end()) return nullptr;
            if (it->includer.empty()) return it->line > 0 ? &*it : nullptr; // 0: a pre-include
            cur = it->includer;
        }
        return nullptr;
    };
    std::vector<const svfront::IncludeSite*> order;
    std::unordered_map<const svfront::IncludeSite*, std::vector<const svfront::PreprocessorError*>> bySite;
    for (const bool includeKind : {true, false})
        for (const auto& e : errors) {
            if (e.file.empty() || e.isInclude() != includeKind) continue;
            const svfront::IncludeSite* site = outerSite(e.file);
            if (!site) continue;
            auto& v = bySite[site];
            if (v.empty()) order.push_back(site);
            v.push_back(&e);
        }
    std::vector<svfront::ParseError> notes;
    for (const svfront::IncludeSite* site : order) {
        const auto& errs = bySite[site];
        std::string msg = errs.size() == 1
            ? "this `include reads a file with an error: "
            : "this `include reads files with " + std::to_string(errs.size()) + " errors: ";
        const size_t named = std::min<size_t>(errs.size(), 2);
        for (size_t k = 0; k < named; ++k) {
            if (k) msg += "; ";
            msg += std::filesystem::path(errs[k]->file).filename().string() + ":" +
                   std::to_string(errs[k]->line) + ": " + errs[k]->message;
        }
        if (errs.size() > named) msg += "; and " + std::to_string(errs.size() - named) + " more";
        notes.push_back({site->line, site->column, std::move(msg), "", 3, site->endColumn});
    }
    return notes;
}

// True if the declared parameter at `portIndex` received a real value at
// this call site: by position (an actual expression, not an elided slot --
// plan.md §6.23 allows skipping a defaulted parameter positionally while
// still supplying later ones by position or name), or by a named
// `.portName(...)` connection anywhere in the call (named slots always
// trail any positional ones, but are matched by name, not position).
bool paramSupplied(size_t portIndex, const std::vector<CallArgSlot>& args,
                    const std::string& portName)
{
    if (portIndex < args.size() && args[portIndex].kind == CallArgSlot::Kind::Positional)
        return true;
    for (const auto& a : args)
        if (a.kind == CallArgSlot::Kind::Named && a.name == portName) return true;
    return false;
}

// Flags each declared parameter of `calls[i]`'s callee (`callees[i]`, from
// the controller's CalleeResolver) that received no value at the call site
// and has no default -- plan.md §6.23. A call whose callee didn't resolve
// is skipped, not flagged: that is either a typo/unresolved-reference
// concern (plan.md §6.21) or a qualifier the resolver fails closed on
// (§6.26), not this check's job either way.
std::vector<svfront::ParseError> checkMissingArguments(
    SymbolDatabase& sdb, const std::vector<CallRecord>& calls,
    const std::vector<std::optional<SymbolRow>>& callees)
{
    std::vector<svfront::ParseError> diags;
    for (size_t c = 0; c < calls.size() && c < callees.size(); ++c) {
        const auto& call     = calls[c];
        const auto& resolved = callees[c];
        if (!resolved) continue;

        const std::string scope =
            resolved->scope.empty() ? resolved->name : resolved->scope + "::" + resolved->name;

        const std::vector<SymbolRow> ports = sdb.portsOf(scope);

        for (size_t i = 0; i < ports.size(); ++i) {
            if (paramSupplied(i, call.args, ports[i].name)) continue;
            if (portHasDefault(ports[i].detail)) continue;
            // Over the callee's name (plan.md §6.48 S1), where the call is
            // resolved and what the user reads.
            diags.push_back({call.nameLine, call.nameColumn,
                "missing required argument '" + ports[i].name + "' in call to '" +
                call.calleeName + "'", {}, 1,
                call.nameColumn + static_cast<int>(call.calleeName.size())});
        }
    }
    return diags;
}

// An Information diagnostic on line 1 of a file `include'd in more than
// one scope (in one compile or several), naming the scope svlsp uses
// (SymbolDatabase::includeContextOf, the first site) and the others. {} for
// a file whose sites all agree, and for one that declares nothing.
std::vector<svfront::ParseError> contextDiagnostics(const SymbolDatabase& sdb, const std::string& path)
{
    const auto sites = sdb.includeSitesOf(path);
    std::vector<const IncludeSiteRow*> distinct;
    for (const auto& s : sites)
        if (std::none_of(distinct.begin(), distinct.end(),
                         [&](const IncludeSiteRow* d) { return d->scope == s.scope; }))
            distinct.push_back(&s);
    if (distinct.size() < 2) return {};
    // A file that declares nothing (a macros-only header, included in
    // every package) is the same in any scope (plan.md §6.39 S2).
    if (sdb.symbolsForFile(path).empty()) return {};

    auto name = [](const std::string& scope) {
        return scope.empty() ? std::string{"the compilation unit"} : "'" + scope + "'";
    };
    std::string msg = "svlsp: `include'd in " + std::to_string(distinct.size()) +
                      " different scopes:";
    for (size_t i = 0; i < distinct.size(); ++i)
        msg += (i ? ", " : " ") + name(distinct[i]->scope) + " (" + distinct[i]->includerPath +
               ":" + std::to_string(distinct[i]->line) + ")";
    msg += "; using " + name(distinct.front()->scope);
    return {{1, 0, msg, {}, 3}};
}

// --- File identity (plan.md §6.34 S1) ------------------------------------

// `path`'s current content hash: the stored one when its stat data still
// matches and wasn't taken racily close to its mtime, else the hash of its
// text read now. nullopt if it can't be read (gone).
std::optional<std::string> currentHash(const SymbolDatabase& sdb, const std::string& path)
{
    const auto stored = sdb.storedFile(path);
    const auto st = svfront::statFile(path);
    if (!st) return std::nullopt;
    if (stored && stored->size >= 0 && stored->size == st->size &&
        stored->mtimeNs == st->mtimeNs && stored->mtimeNs + svfront::kRacyWindowNs < stored->statNs)
        return stored->hash;
    auto text = svfront::readFile(path);
    if (!text) return std::nullopt;
    return svfront::contentHash(*text);
}

// Appends a length-prefixed field, so no two field lists hash alike.
void addField(std::string& key, const std::string& field)
{
    key += std::to_string(field.size());
    key += ':';
    key += field;
}

// Everything a compile's result depends on besides its files' contents
// and its includes' resolution: the config's parse-affecting settings and
// the checks that run. A change of any of them makes every unit compiled
// under it miss the cache. The include dirs are not part of it: they
// matter only through what each `include resolves to, which is checked
// directive by directive (inputsUnchanged), so a branch that adds an
// include dir doesn't recompile the units that don't include from it.
std::string configKey(const ProjectConfig* config, bool collectDocs, bool calleeCheck,
                      bool typeCheck, bool protectedNotes)
{
    std::string key = "svlsp-inputs-v1";
    addField(key, config ? "config" : "no-config");
    addField(key, collectDocs ? "docs" : "no-docs");
    addField(key, calleeCheck ? "callees" : "no-callees");
    addField(key, typeCheck && config ? "types+imports" : "no-types"); // §6.37
    if (!protectedNotes) addField(key, "no-protected-notes"); // §6.41; keeps the default key
    if (!config) return key;
    for (const auto& [name, value] : config->defines) {  // a std::map: sorted
        addField(key, name);
        addField(key, value);
    }
    addField(key, "|-y");
    for (const auto& d : config->libraryDirs) addField(key, d);
    addField(key, "|-v");
    for (const auto& f : config->libraryFiles) addField(key, f);
    addField(key, "|libext");
    for (const auto& e : config->libExtensions) addField(key, e);
    addField(key, config->mode == SvLanguageMode::Verilog95 ? "v95" : "sv");
    if (!config->preincludes.empty()) {  // keeps the key of a config without them
        addField(key, "|preinclude");
        for (const auto& h : config->preincludes) addField(key, h);
    }
    return key;
}

// The include context a file compiled on its own starts from: the scope at
// its `include and the includer's macros (prepare()).
void addContext(std::string& key, const std::optional<IncludeSiteRow>& context,
                const std::vector<MacroRow>& macros)
{
    addField(key, "|context");
    if (!context) return;
    addField(key, context->scope);
    addField(key, context->includerPath);
    addField(key, std::to_string(context->line));
    for (const auto& m : macros) {
        addField(key, m.name);
        addField(key, m.isFunctionLike ? "f" : "o");
        for (size_t i = 0; i < m.params.size(); ++i) {
            addField(key, m.params[i]);
            addField(key, i < m.defaults.size() && m.defaults[i] ? "=" + *m.defaults[i] : "");
        }
        addField(key, m.body);
        addField(key, m.filePath);
    }
}

// The fingerprint of a compile: its inputs key, the primary text's hash,
// and each file it read with its hash, by path.
std::string unitFingerprint(const std::string& inputsKey, const std::string& primaryHash,
                            std::vector<std::pair<std::string, std::string>> files)
{
    std::sort(files.begin(), files.end());
    std::string key = inputsKey;
    addField(key, primaryHash);
    for (const auto& [path, hash] : files) {
        addField(key, path);
        addField(key, hash);
    }
    return svfront::contentHash(key);
}

// Whether the stored fingerprint of `path` still describes its inputs, with
// its primary text hashing to `primaryHash` under `inputsKey`: every
// `include its last compile followed resolves to the same file with
// `includeDirs` (a missing one is still missing), and every file it read
// is unchanged.
bool inputsUnchanged(const SymbolDatabase& sdb, const std::string& path,
                     const std::string& primaryHash, const std::string& inputsKey,
                     const std::vector<std::string>& includeDirs)
{
    const auto stored = sdb.storedFile(path);
    if (!stored || stored->inputsFp.empty()) return false;
    for (const auto& d : sdb.includeDirectivesOf(path))
        if (svfront::resolveInclude(d.name, d.fromFile, includeDirs) != d.resolved) return false;
    std::vector<std::pair<std::string, std::string>> files;
    for (const auto& inc : sdb.includedFilesOf(path)) {
        auto hash = currentHash(sdb, inc);
        if (!hash) return false;
        files.emplace_back(inc, std::move(*hash));
    }
    return unitFingerprint(inputsKey, primaryHash, std::move(files)) == stored->inputsFp;
}

// Whether a compile's preprocessing failed to follow an `include for a
// reason other than a name not found (an IncludeDirective records that):
// a cycle, the depth limit, an unreadable file, a malformed directive. Its
// result depends on something not recorded, so it is never reused.
bool includeFailed(const svfront::PreprocessorResult& preprocessed)
{
    return std::any_of(preprocessed.errors.begin(), preprocessed.errors.end(),
                       [](const svfront::PreprocessorError& e) {
                           return e.isInclude() &&
                                  e.kind != svfront::PreprocessorError::Kind::IncludeNotFound;
                       });
}

// `path`'s file id, adding a row only for a file not known yet: a recheck
// must not reset the identity of the files it writes diagnostics on.
int64_t knownFileId(SymbolDatabase& sdb, const std::string& path)
{
    const int64_t fid = sdb.fileIdFor(path);
    return fid >= 0 ? fid : sdb.upsertFile(path, "");
}

// --- Stored check inputs (plan.md §6.34 D3) --------------------------------
// One record per line, fields separated by U+001F; a call's argument slots
// by U+001E ("P", "E", or "N" + the name). Names never hold these.

std::vector<std::string> splitOn(const std::string& s, char sep)
{
    std::vector<std::string> out;
    size_t begin = 0;
    for (size_t i = 0; i <= s.size(); ++i)
        if (i == s.size() || s[i] == sep) {
            out.push_back(s.substr(begin, i - begin));
            begin = i + 1;
        }
    return out;
}

int toInt(const std::string& s) { return s.empty() ? 0 : std::stoi(s); }

std::string serializeTypeRefs(const std::vector<TypeRefRecord>& refs)
{
    std::string out;
    for (const auto& r : refs)
        out += r.name + '\x1f' + r.qualifier + '\x1f' + std::to_string(r.line) + '\x1f' +
               std::to_string(r.column) + '\x1f' + r.file + '\x1f' + (r.maybeValue ? "1" : "0") +
               '\n';
    return out;
}

std::vector<TypeRefRecord> parseTypeRefs(const std::string& data)
{
    std::vector<TypeRefRecord> refs;
    for (const auto& line : splitOn(data, '\n')) {
        const auto f = splitOn(line, '\x1f');
        if (f.size() < 5) continue;
        // A sixth field since plan.md §6.48 S2; an older row reads false.
        refs.push_back({f[0], f[1], toInt(f[2]), toInt(f[3]), f[4], f.size() > 5 && f[5] == "1"});
    }
    return refs;
}

std::string serializeImports(const std::vector<ImportRecord>& imports)
{
    std::string out;
    for (const auto& i : imports)
        out += i.pkgName + '\x1f' + i.item + '\x1f' + std::to_string(i.line) + '\x1f' +
               std::to_string(i.column) + '\x1f' + std::to_string(i.pkgColumn) + '\x1f' +
               i.file + '\n';
    return out;
}

std::vector<ImportRecord> parseImports(const std::string& data)
{
    std::vector<ImportRecord> imports;
    for (const auto& line : splitOn(data, '\n')) {
        const auto f = splitOn(line, '\x1f');
        if (f.size() < 6) continue;
        ImportRecord i;
        i.pkgName = f[0];
        i.item = f[1];
        i.line = toInt(f[2]);
        i.column = toInt(f[3]);
        i.pkgColumn = toInt(f[4]);
        i.file = f[5];
        imports.push_back(std::move(i));
    }
    return imports;
}

// The import check (plan.md §6.37): nullopt if `import pkg::item` names
// something, else the Warning, over the package name when the package
// itself is unknown, else over the item. `std` (built in) and `export
// *::*` are never flagged.
std::optional<svfront::ParseError> importProblem(const SymbolDatabase& sdb, const ImportRecord& imp)
{
    if (imp.pkgName == "*" || imp.pkgName == "std") return std::nullopt;
    auto at = [&](int col, const std::string& name, std::string message) {
        svfront::ParseError e{imp.line, col, std::move(message), imp.file, 2,
                     col + static_cast<int>(name.size())};
        return e;
    };
    if (!sdb.packageKnown(imp.pkgName))
        return at(imp.pkgColumn, imp.pkgName, "unknown package '" + imp.pkgName + "'");
    if (imp.item == "*" || sdb.packageProvides(imp.pkgName, imp.item)) return std::nullopt;
    std::string message = "'" + imp.item + "' is not declared in package '" + imp.pkgName + "'";
    std::vector<std::string> where;
    for (const auto& r : sdb.findSymbolsByName(imp.item))
        if (!r.scope.empty() && r.scope != imp.pkgName && r.scope.find("::") == std::string::npos &&
            std::find(where.begin(), where.end(), r.scope) == where.end() &&
            sdb.packageKnown(r.scope))
            where.push_back(r.scope);
    if (!where.empty()) {
        std::string list;
        for (const auto& w : where) list += (list.empty() ? "" : ", ") + w;
        message += " (declared in " + list + ")";
    }
    return at(imp.column, imp.item, std::move(message));
}

std::string importSubject(const ImportRecord& imp) { return imp.pkgName + "::" + imp.item; }

// A 'reference' row's subject: the name as written, `q::T` or `T`, and a
// trailing `?` when it may be a value (plan.md §6.48 S2), so a refresh
// re-checks it the same way.
std::string typeRefSubject(const TypeRefRecord& ref)
{
    return (ref.qualifier.empty() ? ref.name : ref.qualifier + "::" + ref.name) +
           (ref.maybeValue ? "?" : "");
}

// The reference a subject stands for, at `line`/`col` of `file`.
TypeRefRecord typeRefOfSubject(std::string subject, int line, int col, const std::string& file)
{
    const bool maybeValue = !subject.empty() && subject.back() == '?';
    if (maybeValue) subject.pop_back();
    const size_t sep = subject.rfind("::");
    return {sep == std::string::npos ? subject : subject.substr(sep + 2),
            sep == std::string::npos ? "" : subject.substr(0, sep), line, col, file, maybeValue};
}

std::string scopeTail(const std::string& scope)
{
    const auto sep = scope.rfind("::");
    return sep == std::string::npos ? scope : scope.substr(sep + 2);
}

// Whether another unit's check can reach declaration `d` by its own name
// (plan.md §6.48 S3): what is declared at package or compilation-unit
// level -- a type, a function or task, a parameter, an enum literal, a
// variable (an import's item, a call, a `#(N)`). A class's members aren't:
// one is named through the class (`C::T`, and a reference whose qualifier
// names a changed name is re-checked too), or through a handle as `body`,
// `new`, `type_id`, `T` -- names every class has; re-checking those at each
// edit cost 1.5 s on `gen`. A module's signal or a body's local isn't
// either.
bool othersCanUse(const SymbolDatabase::Declaration& d,
                  const std::unordered_set<std::string>& packages)
{
    return d.scope.empty() || packages.count(d.scope) > 0;
}

} // namespace

// What a live commit changed for other units (plan.md §6.48 S3): each
// declaration others can use that went, and the function of a port added
// or removed. Added names need no re-check: they clear warnings at the
// commit (refreshTypeRefDiagnostics, refreshImportDiagnostics).
CompilationController::RecheckNames CompilationController::liveChangedNames(
    const std::vector<SymbolDatabase::Declaration>& before,
    const std::vector<SymbolDatabase::Declaration>& after)
{
    std::vector<SymbolDatabase::Declaration> added, removed;
    std::set_difference(after.begin(), after.end(), before.begin(), before.end(),
                        std::back_inserter(added));
    std::set_difference(before.begin(), before.end(), after.begin(), after.end(),
                        std::back_inserter(removed));
    std::unordered_set<std::string> packages;
    for (const auto* set : {&before, &after})
        for (const auto& d : *set)
            if (d.kind == "Package") packages.insert(d.name);
    RecheckNames names;
    // A port's function is the scope it is in; a package-level one's
    // scope is `pkg::f` or `f`.
    auto portOfReachable = [&](const SymbolDatabase::Declaration& d) {
        if (d.kind != "Port" || d.scope.empty()) return false;
        const auto sep = d.scope.rfind("::");
        return sep == std::string::npos || packages.count(d.scope.substr(0, sep)) > 0;
    };
    for (const auto& d : removed) {
        if (portOfReachable(d)) names.changed.insert(scopeTail(d.scope));
        else if (d.kind != "Port" && othersCanUse(d, packages)) names.changed.insert(d.name);
    }
    for (const auto& d : added)
        if (portOfReachable(d)) names.changed.insert(scopeTail(d.scope));
    return names;
}

namespace {

// `resolved[i]`: whether calls[i]'s callee resolved when it was last
// checked (a 10th field, "1" or "0").
std::string serializeCalls(const std::vector<CallRecord>& calls, const std::vector<bool>& resolved)
{
    std::string out;
    for (size_t n = 0; n < calls.size(); ++n) {
        const auto& c = calls[n];
        std::string args;
        for (size_t i = 0; i < c.args.size(); ++i) {
            if (i) args += '\x1e';
            const auto& a = c.args[i];
            args += a.kind == CallArgSlot::Kind::Positional ? "P"
                  : a.kind == CallArgSlot::Kind::Elided     ? "E"
                                                           : "N" + a.name;
        }
        out += c.calleeName + '\x1f' + c.calleeScope + '\x1f' + std::to_string(c.line) + '\x1f' +
               std::to_string(c.column) + '\x1f' + c.file + '\x1f' + std::to_string(c.nameLine) +
               '\x1f' + std::to_string(c.nameColumn) + '\x1f' + std::to_string(c.args.size()) +
               '\x1f' + args + '\x1f' + (n < resolved.size() && resolved[n] ? "1" : "0") + '\n';
    }
    return out;
}

std::vector<CallRecord> parseCalls(const std::string& data, std::vector<bool>& resolved)
{
    std::vector<CallRecord> calls;
    resolved.clear();
    for (const auto& line : splitOn(data, '\n')) {
        const auto f = splitOn(line, '\x1f');
        if (f.size() < 9) continue;
        CallRecord c;
        c.calleeName = f[0];
        c.calleeScope = f[1];
        c.line = toInt(f[2]);
        c.column = toInt(f[3]);
        c.file = f[4];
        c.nameLine = toInt(f[5]);
        c.nameColumn = toInt(f[6]);
        if (toInt(f[7]) > 0)
            for (const auto& a : splitOn(f[8], '\x1e')) {
                if (a == "P") c.args.push_back({CallArgSlot::Kind::Positional});
                else if (a == "E") c.args.push_back({CallArgSlot::Kind::Elided});
                else c.args.push_back({CallArgSlot::Kind::Named, a.substr(1)});
            }
        calls.push_back(std::move(c));
        resolved.push_back(f.size() > 9 && f[9] == "1");
    }
    return calls;
}

bool namesOneOf(const std::unordered_set<std::string>& names, const std::string& name)
{
    return names.count(name) > 0;
}

// --- Macros in compile order (plan.md §6.43) -------------------------------
// A unit's MacroEffect, stored as unit_checks 'macro_effect': records split
// by U+001D, fields by U+001F, a list's items by U+001E; a missing default
// is U+001C. Bodies are one line (continuations are spliced).

std::string serializeEffect(const svfront::MacroEffect& e)
{
    std::string out = e.clearAll ? "C1" : "C0";
    for (const auto& d : e.defines) {
        std::string params, defaults;
        for (size_t i = 0; i < d.params.size(); ++i) {
            if (i) { params += '\x1e'; defaults += '\x1e'; }
            params += d.params[i];
            defaults += i < d.defaults.size() && d.defaults[i] ? "=" + *d.defaults[i]
                                                             : std::string("\x1c");
        }
        out += '\x1d';
        out += "D\x1f" + d.name + '\x1f' + (d.isFunctionLike ? "1" : "0") + '\x1f' + params +
               '\x1f' + defaults + '\x1f' + d.body + '\x1f' + d.file + '\x1f' +
               std::to_string(d.line) + '\x1f' + std::to_string(d.column);
    }
    for (const auto& u : e.undefs) out += "\x1dU\x1f" + u;
    return out;
}

svfront::MacroEffect parseEffect(const std::string& data)
{
    svfront::MacroEffect e;
    if (data.empty()) return e;
    for (const auto& rec : splitOn(data, '\x1d')) {
        if (rec == "C1") { e.clearAll = true; continue; }
        if (rec.empty() || rec[0] == 'C') continue;
        const auto f = splitOn(rec, '\x1f');
        if (f[0] == "U" && f.size() >= 2) {
            e.undefs.push_back(f[1]);
        } else if (f[0] == "D" && f.size() >= 9) {
            svfront::MacroRecord m{f[1], f[5], toInt(f[7])};
            m.column = toInt(f[8]);
            m.file = f[6];
            m.isFunctionLike = f[2] == "1";
            if (!f[3].empty() || m.isFunctionLike) {
                if (!f[3].empty()) m.params = splitOn(f[3], '\x1e');
                const auto defs = f[4].empty() ? std::vector<std::string>{} : splitOn(f[4], '\x1e');
                for (size_t i = 0; i < m.params.size(); ++i)
                    m.defaults.push_back(i < defs.size() && !defs[i].empty() && defs[i][0] == '='
                                             ? std::optional<std::string>(defs[i].substr(1))
                                             : std::nullopt);
            }
            e.defines.push_back(std::move(m));
        }
    }
    return e;
}

void applyEffect(std::map<std::string, svfront::MacroRecord>& macros, const svfront::MacroEffect& e)
{
    if (e.clearAll) macros.clear();
    for (const auto& u : e.undefs) macros.erase(u);
    for (const auto& d : e.defines) macros[d.name] = d;
}

// What `name` means among `macros`, as a macro read records it.
std::string macroAnswer(const std::map<std::string, svfront::MacroRecord>& macros, const std::string& name)
{
    const auto it = macros.find(name);
    return it == macros.end() ? std::string{} : svfront::macroFingerprint(it->second);
}

// The part of an inputs key a unit's macro reads make: each name and what
// it means (as read then, or as the macros are now).
std::string readsKey(const std::map<std::string, std::string>& reads)
{
    std::string key = "|macro-reads";
    for (const auto& [name, seen] : reads) {
        addField(key, name);
        addField(key, seen);
    }
    return key;
}

std::string readsKey(const std::map<std::string, svfront::MacroRead>& reads)
{
    std::map<std::string, std::string> seen;
    for (const auto& [name, r] : reads) seen.emplace(name, r.seen);
    return readsKey(seen);
}

// The names whose meaning differs between two effects (all: an
// `undefineall came or went).
std::vector<std::string> changedMacroNames(const svfront::MacroEffect& a, const svfront::MacroEffect& b, bool& all)
{
    all = a.clearAll != b.clearAll;
    std::map<std::string, std::string> ma, mb;  // name -> fingerprint, "-" = undefined
    for (const auto& d : a.defines) ma[d.name] = svfront::macroFingerprint(d);
    for (const auto& u : a.undefs) ma[u] = "-";
    for (const auto& d : b.defines) mb[d.name] = svfront::macroFingerprint(d);
    for (const auto& u : b.undefs) mb[u] = "-";
    std::vector<std::string> names;
    for (const auto& [n, v] : ma) {
        const auto it = mb.find(n);
        if (it == mb.end() || it->second != v) names.push_back(n);
    }
    for (const auto& [n, v] : mb)
        if (!ma.count(n)) names.push_back(n);
    return names;
}

// `path`'s position in `config`'s file list.
std::optional<size_t> listPosition(const ProjectConfig* config, const std::string& path)
{
    if (!config) return std::nullopt;
    for (size_t i = 0; i < config->files.size(); ++i)
        if (config->files[i] == path) return i;
    const std::string norm = std::filesystem::path(path).lexically_normal().string();
    for (size_t i = 0; i < config->files.size(); ++i)
        if (std::filesystem::path(config->files[i]).lexically_normal().string() == norm) return i;
    return std::nullopt;
}

} // namespace

CompilationController::CompilationController(SymbolDatabase& sdb, std::ostream* logStream)
    : m_sdb{sdb}
    , m_log{logStream}
{}

WalkResult CompilationController::walk(const std::string& source,
                                       const std::vector<svfront::SourceLine>& sourceMap,
                                       bool collectDocs, const std::string& initialScope) const
{
    return m_walker ? m_walker(source, sourceMap, collectDocs, initialScope)
                    : SvTreeWalker::walk(source, sourceMap, collectDocs, initialScope);
}

std::vector<CallRecord> CompilationController::storedCalls(const std::string& data)
{
    std::vector<bool> resolved;
    return parseCalls(data, resolved);
}

std::vector<TypeRefRecord> CompilationController::storedTypeRefs(const std::string& data)
{
    return parseTypeRefs(data);
}

std::string CompilationController::hashContent(const std::string& text)
{
    return svfront::contentHash(text);
}

std::string CompilationController::configFingerprint(const ProjectConfig* config) const
{
    return svfront::contentHash(configKey(config, m_collectDocs, bool(m_calleeResolver), bool(m_typeChecker),
                     m_sdb.protectedNotes()));
}

std::optional<std::map<std::string, svfront::MacroRecord>> CompilationController::inheritedMacros(
    const std::string& path, const ProjectConfig* config) const
{
    const auto pos = listPosition(config, path);
    if (!pos) return std::nullopt;
    std::map<std::string, svfront::MacroRecord> macros;
    for (const auto& [name, value] : config->defines) macros[name] = svfront::MacroRecord{name, value, 0};
    for (size_t i = 0; i < *pos; ++i) {
        const int64_t fid = m_sdb.fileIdFor(config->files[i]);
        if (fid < 0) continue;
        auto it = m_effects.find(fid);
        if (it == m_effects.end())
            it = m_effects.emplace(fid, parseEffect(m_sdb.unitChecks(fid, "macro_effect"))).first;
        applyEffect(macros, it->second);
    }
    // Not what `path` defines itself: its own include guard, defined by an
    // earlier file that `include'd it, would skip its text.
    for (auto it = macros.begin(); it != macros.end();)
        it = it->second.file == path ? macros.erase(it) : std::next(it);
    return macros;
}

CompilationController::KeyParts CompilationController::keyParts(
    const std::string& path, const ProjectConfig* config, std::optional<IncludeSiteRow>* context,
    std::vector<MacroRow>* contextMacros) const
{
    KeyParts parts;
    auto ctx = m_sdb.includeContextOf(path);
    std::vector<MacroRow> macros;
    if (ctx) {
        // An included file compiled on its own starts where its includer's
        // unit was at the `include: the macros that unit inherited, then
        // its own (plan.md §6.43).
        if (auto inherited = inheritedMacros(ctx->primaryPath, config))
            for (const auto& [name, m] : *inherited) {
                if (m.file == path) continue;
                macros.push_back({m.name, m.line, m.column, m.isFunctionLike, m.params,
                                  m.defaults, m.file, m.body, ""});
            }
        auto own = m_sdb.macrosOfUnit(*ctx, path);
        macros.insert(macros.end(), std::make_move_iterator(own.begin()),
                      std::make_move_iterator(own.end()));
    } else if (auto inherited = inheritedMacros(path, config)) {
        parts.macroOrder = true;
        parts.inherited = std::move(*inherited);
    }
    parts.base = configKey(config, m_collectDocs, bool(m_calleeResolver), bool(m_typeChecker),
                           m_sdb.protectedNotes());
    addContext(parts.base, ctx, macros);
    if (parts.macroOrder) addField(parts.base, "|macro-order");
    if (context) *context = std::move(ctx);
    if (contextMacros) *contextMacros = std::move(macros);
    return parts;
}

std::string CompilationController::inputsKeyFor(const std::string& path,
                                                const ProjectConfig* config,
                                                std::optional<IncludeSiteRow>* context,
                                                std::vector<MacroRow>* contextMacros) const
{
    auto parts = keyParts(path, config, context, contextMacros);
    if (!parts.macroOrder) return parts.base;
    // What the last compile read of the inherited macros, as they are now.
    std::map<std::string, std::string> reads;
    if (const int64_t fid = m_sdb.fileIdFor(path); fid >= 0)
        for (const auto& [name, seen] : m_sdb.macroReadsOf(fid))
            reads.emplace(name, macroAnswer(parts.inherited, name));
    return parts.base + readsKey(reads);
}

std::vector<std::string> CompilationController::macroEffectNames(const std::string& stored,
                                                                 bool& all)
{
    return changedMacroNames(svfront::MacroEffect{}, parseEffect(stored), all);
}

std::vector<std::string> CompilationController::takeMacroDependents()
{
    std::sort(m_macroDependents.begin(), m_macroDependents.end());
    m_macroDependents.erase(std::unique(m_macroDependents.begin(), m_macroDependents.end()),
                            m_macroDependents.end());
    return std::exchange(m_macroDependents, {});
}

bool CompilationController::isUpToDate(const std::string& path, const ProjectConfig* config) const
{
    const auto hash = currentHash(m_sdb, path);
    if (!hash) return false;
    static const std::vector<std::string> kNoDirs;
    return inputsUnchanged(m_sdb, path, *hash, inputsKeyFor(path, config, nullptr, nullptr),
                           config ? config->includeDirs : kNoDirs);
}

std::vector<svfront::ParseError> CompilationController::compile(const std::string& path,
                                                        const std::string& text,
                                                        const ProjectConfig* config,
                                                        std::vector<std::string>* includedFiles,
                                                        bool forceRecompile,
                                                        std::vector<std::string>* refreshedFiles)
{
    if (includedFiles) includedFiles->clear();
    if (refreshedFiles) refreshedFiles->clear();
    auto job = prepare(path, text, config, forceRecompile);
    if (job.cached) return std::move(*job.cached);
    return commit(parse(std::move(job)), includedFiles, refreshedFiles);
}

CompilationController::Prepared CompilationController::prepare(const std::string& path,
                                                               const std::string& text,
                                                               const ProjectConfig* config,
                                                               bool forceRecompile)
{
    Prepared job{.path = path, .text = text, .hash = hashContent(text),
                 .preprocessor = config ? svfront::SvPreprocessor(config->includeDirs) : svfront::SvPreprocessor()};
    job.checkTypes = config != nullptr;
    if (config)
        for (const auto& h : config->preincludes) job.preprocessor.preinclude(h);

    // An included file compiled on its own (opened or edited) starts where
    // its includer left off: in the scope open at its `include, with the
    // macros its includer's unit defines -- so its records are scoped as
    // when the includer is compiled (`uvm_pkg::uvm_component`, not
    // `uvm_component`).
    std::optional<IncludeSiteRow> context;
    std::vector<MacroRow> contextMacros;
    auto parts = keyParts(path, config, &context, &contextMacros);
    job.macroOrder = parts.macroOrder;
    job.baseKey = parts.base;
    job.inputsKey = parts.base;
    if (parts.macroOrder) {
        std::map<std::string, std::string> reads;
        if (const int64_t fid = m_sdb.fileIdFor(path); fid >= 0)
            for (const auto& [name, seen] : m_sdb.macroReadsOf(fid))
                reads.emplace(name, macroAnswer(parts.inherited, name));
        job.inputsKey += readsKey(reads);
    }

    // Cache hit: return diagnostics from DB without re-parsing, when every
    // input of the last compile is unchanged (plan.md §6.34 S1): this text,
    // each file it read, the config and the include context. Included
    // files aren't reported here -- see compile()'s own doc comment.
    // `forceRecompile` skips this shortcut unconditionally (plan.md §6.4).
    static const std::vector<std::string> kNoDirs;
    if (!forceRecompile && inputsUnchanged(m_sdb, path, job.hash, job.inputsKey,
                                           config ? config->includeDirs : kNoDirs)) {
        if (m_log) { *m_log << "[parsed] " << path << " (cached)\n"; m_log->flush(); }
        auto rows = m_sdb.diagnosticsForFile(path);
        std::vector<svfront::ParseError> errs;
        errs.reserve(rows.size());
        for (const auto& r : rows) {
            errs.push_back({r.line, r.col, r.message, {}, r.severity, r.endCol});
            // Its code, as lint's diagnosticId gives it (plan.md §6.55 S0;
            // svlsp_lint links this library, not the other way round).
            errs.back().code = r.source == "lint" && !r.subject.empty() ? r.subject
                               : r.source == "compile"                  ? "syntax"
                                                                        : r.source;
        }
        job.cached = std::move(errs);
        return job;
    }

    if (m_log) { *m_log << "[parsed] " << path << "\n"; m_log->flush(); }

    // Cache miss: the full pipeline runs in parse().
    if (job.macroOrder) {
        // The config's defines are among the inherited macros (plan.md §6.43).
        std::vector<svfront::MacroRecord> inherited;
        inherited.reserve(parts.inherited.size());
        for (auto& [name, m] : parts.inherited) inherited.push_back(std::move(m));
        job.preprocessor.inherit(std::move(inherited));
    } else if (config) {
        for (const auto& [name, value] : config->defines) job.preprocessor.define(name, value);
    }
    if (context) {
        for (const auto& m : contextMacros)
            job.preprocessor.define(svfront::MacroRecord{m.name, m.body, m.line, m.col, m.filePath,
                                                m.isFunctionLike, m.params, m.defaults});
        if (m_log) {
            *m_log << "[context]  " << path << ": scope '" << context->scope << "' from "
                   << context->includerPath << ":" << context->line << "\n";
            m_log->flush();
        }
        job.initialScope = context->scope;
    }
    return job;
}

CompilationController::Parsed CompilationController::parseBuffered(Prepared&& job) const
{
    std::ostringstream log;
    Parsed parsed = parseTo(std::move(job), m_log ? &log : nullptr);
    parsed.bufferedLog = log.str();
    return parsed;
}

bool CompilationController::parseStillValid(const Parsed& parsed,
                                            const ProjectConfig* config) const
{
    if (!parsed.macroOrder)
        return inputsKeyFor(parsed.path, config, nullptr, nullptr) == parsed.inputsKey;
    // In order (plan.md §6.43): each inherited macro the parse read still
    // means what it found.
    const auto parts = keyParts(parsed.path, config, nullptr, nullptr);
    if (!parts.macroOrder || parts.base != parsed.baseKey) return false;
    if (parsed.macroScope)
        for (const auto& [name, read] : parsed.macroScope->inheritedReads)
            if (macroAnswer(parts.inherited, name) != read.seen) return false;
    return true;
}

CompilationController::Parsed CompilationController::parse(Prepared&& job) const
{
    return parseTo(std::move(job), m_log);
}

CompilationController::Parsed CompilationController::parseTo(Prepared&& job,
                                                             std::ostream* log) const
{
    // The primary file's stat data, when the text compiled is the file's
    // (not an unsaved buffer): stat first, as the preprocessor does for the
    // files it reads.
    const int64_t statNs = svfront::nowNs();
    SymbolDatabase::StoredFile primary{job.hash, -1, 0, 0, ""};
    if (const auto st = svfront::statFile(job.path);
        st && st->size == static_cast<int64_t>(job.text.size())) {
        if (const auto disk = svfront::readFile(job.path); disk && *disk == job.text)
            primary = {job.hash, st->size, st->mtimeNs, statNs, ""};
    }

    auto stripped = svfront::CompilerDirectiveStripper::strip(job.text, job.path);
    auto preprocessed = job.preprocessor.process(stripped.source, job.path, log);
    // The compiled file's own protected envelopes (plan.md §6.41), before
    // its included files'.
    for (const auto& r : stripped.protectedRegions)
        if (!r.closed)
            preprocessed.errors.push_back({svfront::unclosedProtectedMessage(), "", r.line, 0, 0});
    preprocessed.protectedRegions.insert(preprocessed.protectedRegions.begin(),
                                         stripped.protectedRegions.begin(),
                                         stripped.protectedRegions.end());
    auto walked = walk(preprocessed.source, preprocessed.sourceMap, m_collectDocs,
                       job.initialScope);
    if (!m_collectDocs)
        for (auto& mac : preprocessed.macros) mac.doc.clear();
    Parsed parsed{std::move(job.path), std::move(job.text), std::move(job.hash),
                  std::move(preprocessed), std::move(walked), job.checkTypes,
                  std::move(job.inputsKey), std::move(primary)};
    parsed.macroOrder = job.macroOrder;
    parsed.baseKey = std::move(job.baseKey);
    parsed.macroScope = job.preprocessor.macroScope();
    return parsed;
}

std::vector<svfront::ParseError> CompilationController::commit(Parsed&& parsed,
                                                      std::vector<std::string>* includedFiles,
                                                      std::vector<std::string>* refreshedFiles,
                                                      bool deferRefresh)
{
    if (refreshedFiles) refreshedFiles->clear();
    if (m_log && !parsed.bufferedLog.empty()) {
        *m_log << parsed.bufferedLog;
        m_log->flush();
    }
    // One transaction (plan.md §6.34 S5): a reader on another connection
    // never sees half a unit.
    Database::Transaction txn(m_sdb.database(), "unit_commit");
    const std::string& path = parsed.path;
    const std::string& text = parsed.text;
    const std::string& hash = parsed.hash;
    const auto& preprocessed = parsed.preprocessed;
    const auto& walked = parsed.walked;

    // Partition records, errors, imports, and instantiations by their
    // original source file. An empty `file` field means the record belongs
    // to the primary compiled file.
    std::unordered_map<std::string, std::vector<ParseRecord>>  recsByFile;
    std::unordered_map<std::string, std::vector<svfront::ParseError>>   errsByFile;
    std::unordered_map<std::string, std::vector<ImportRecord>> importsByFile;
    std::unordered_map<std::string, std::vector<InstantiationRecord>> instsByFile;

    for (const auto& rec : walked.records)     recsByFile[rec.file].push_back(rec);
    // The walker's own checks, `coverage` (plan.md §6.72 S5), `return`
    // (§6.73 S3) and `prototype-type` (§6.78 S4), are stored each under its
    // own source, next to the preprocessor's below.
    std::unordered_map<std::string, std::vector<svfront::ParseError>> coverageErrsByFile,
        returnErrsByFile, prototypeErrsByFile;
    for (const auto& err : walked.parseErrors)
        (err.code == "coverage"         ? coverageErrsByFile
         : err.code == "return"         ? returnErrsByFile
         : err.code == "prototype-type" ? prototypeErrsByFile
                                        : errsByFile)[err.file].push_back(err);
    for (const auto& imp : walked.imports)     importsByFile[imp.file].push_back(imp);
    for (const auto& inst : walked.instantiations) instsByFile[inst.file].push_back(inst);
    std::unordered_map<std::string, std::vector<BindRecord>> bindsByFile; // plan.md §6.74 S1
    for (const auto& b : walked.binds) bindsByFile[b.file].push_back(b);
    std::unordered_map<std::string, std::vector<svfront::MacroRecord>> macrosByFile;
    for (const auto& mac : preprocessed.macros) macrosByFile[mac.file].push_back(mac);

    // What the unit declared before this commit, when another unit's checks
    // may depend on it (plan.md §6.48 S3): a name that goes re-checks them
    // now, not at their next compile. A load re-checks once at its end.
    std::optional<std::vector<SymbolDatabase::Declaration>> declaredBefore;
    const auto liveStart = std::chrono::steady_clock::now();
    double liveMs = 0;
    if (deferRefresh) m_unitDeclarations.erase(path); // a load's: stale from here
    if (!deferRefresh && m_typeChecker) {
        // The last live commit's set, kept, saves a query (plan.md §6.48 S3).
        if (auto it = m_unitDeclarations.find(path); it != m_unitDeclarations.end())
            declaredBefore = std::move(it->second);
        else
            declaredBefore = m_sdb.declarationsOfUnit(path);
        liveMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() -
                                                           liveStart).count();
    }

    // Persist primary file.
    int64_t fid = m_sdb.upsertFile(path, hash);
    m_sdb.replaceSymbols(fid,        recsByFile[""]  );
    m_sdb.replaceDiagnostics(fid,    errsByFile[""]  );
    m_sdb.replaceImports(fid,        importsByFile[""]);
    m_sdb.replaceInstantiations(fid, instsByFile[""]  );
    m_sdb.replaceBinds(fid,          bindsByFile[""]  );
    m_sdb.replaceMacros(fid,         macrosByFile[""]);

    // Persist records/errors/imports/instantiations attributed to included files.
    // (The "[parsed]   included: <path>" progress line for each of these is
    // no longer logged here -- `preprocessor.process` above now logs it
    // itself, in real time as each `` `include `` is actually resolved,
    // rather than only once this entire pipeline finishes; see
    // SvPreprocessor::process's own doc comment for why that matters.)
    std::vector<std::string> allIncluded;
    std::vector<int64_t> recompiledIncFids; // instantiations replaced below
    for (const auto& [filePath, recs] : recsByFile) {
        if (filePath.empty()) continue;
        int64_t incFid = m_sdb.upsertFile(filePath, "");
        recompiledIncFids.push_back(incFid);
        m_sdb.replaceSymbols(incFid,        recs);
        m_sdb.replaceDiagnostics(incFid,    errsByFile[filePath]  );
        m_sdb.replaceImports(incFid,        importsByFile[filePath]);
        m_sdb.replaceInstantiations(incFid, instsByFile[filePath]  );
        m_sdb.replaceBinds(incFid,          bindsByFile[filePath]  );
        m_sdb.replaceMacros(incFid,         macrosByFile[filePath] );
        allIncluded.push_back(filePath);
    }

    // A file with parse errors but no records at all (e.g. one that fails
    // to parse into anything recognizable) still needs its diagnostics
    // reported even though the loop above -- keyed off recsByFile -- never
    // saw it.
    for (const auto& [filePath, errs] : errsByFile) {
        if (filePath.empty() || recsByFile.count(filePath)) continue;
        int64_t incFid = m_sdb.upsertFile(filePath, "");
        m_sdb.replaceDiagnostics(incFid, errs);
        m_sdb.replaceMacros(incFid, macrosByFile[filePath]);
        allIncluded.push_back(filePath);
    }

    // A header holding only `define`s (UVM's uvm_macros.svh and friends)
    // has neither records nor errors: persist its macros, and list it as
    // included so editing it recompiles its includers (plan.md §6.29 A).
    for (const auto& [filePath, macs] : macrosByFile) {
        if (filePath.empty() || recsByFile.count(filePath) || errsByFile.count(filePath)) continue;
        int64_t incFid = m_sdb.upsertFile(filePath, "");
        m_sdb.replaceMacros(incFid, macs);
        allIncluded.push_back(filePath);
    }

    // Preprocessor errors (plan.md §6.35), on the file each is in. Include
    // errors (P2) are 'include' rows over their directive, all Errors (I1's
    // Warning for a malformed one ended with §6.36). The others (P4) are
    // 'preprocess' rows, all Errors (an undefined macro too, decided
    // 2026-11-08). Only under a project config (I2: a file
    // on its own has no include dirs, so no library macros). Replaced on
    // every file this unit read, so one that no longer fails is cleared,
    // and a file whose rows came or went is reported for republishing even
    // when it has no rows of its own (a wrapper of `include's).
    std::unordered_map<std::string, std::vector<svfront::ParseError>> includeErrsByFile, ppErrsByFile;
    if (parsed.checkTypes)
        for (const auto& e : preprocessed.errors)
            (e.isInclude() ? includeErrsByFile : ppErrsByFile)[e.file].push_back(
                {e.line, e.column, e.message, e.file, 1, e.endColumn});
    if (parsed.checkTypes)
        for (auto& note : includeNotes(preprocessed.errors, preprocessed.includeSites))
            includeErrsByFile[""].push_back(std::move(note));
    const std::pair<const char*, decltype(includeErrsByFile)*> ppSources[] = {
        {"include", &includeErrsByFile}, {"preprocess", &ppErrsByFile},
        {"coverage", &coverageErrsByFile}, {"return", &returnErrsByFile},
        {"prototype-type", &prototypeErrsByFile}};
    for (const auto& [source, byFile] : ppSources)
        m_sdb.replaceDiagnostics(fid, (*byFile)[""], source);
    for (const auto& s : preprocessed.includeSites) {
        if (s.file == path) continue;
        const auto before = m_sdb.diagnosticsForFile(s.file);
        bool changed = false;
        for (const auto& [source, byFile] : ppSources) {
            const std::string src = source;
            const bool had = std::any_of(before.begin(), before.end(),
                                         [&](const DiagnosticRow& d) { return d.source == src; });
            const auto it = byFile->find(s.file);
            const bool has = it != byFile->end();
            if (!had && !has) continue;
            m_sdb.replaceDiagnostics(m_sdb.upsertFile(s.file, ""),
                                     has ? it->second : std::vector<svfront::ParseError>{}, src);
            changed = true;
        }
        if (changed && std::find(allIncluded.begin(), allIncluded.end(), s.file) == allIncluded.end())
            allIncluded.push_back(s.file);
    }

    // replaceDiagnostics above kept LibraryResolver's 'library' rows
    // (unresolved instantiations); re-anchor them to the instantiations just recorded -- after every
    // file of this unit is persisted, so a module it now declares clears
    // them. The primary's are part of the return value, as below.
    std::vector<svfront::ParseError> primaryUnresolvedDiags = m_sdb.refreshLibraryDiagnostics(fid);
    for (int64_t incFid : recompiledIncFids) m_sdb.refreshLibraryDiagnostics(incFid);

    // Missing-required-argument check (plan.md §6.23) -- run only once every
    // symbol from this whole compile unit (primary + every included file)
    // is already persisted above, so a callee declared later in the same
    // file, or in one of its own `` `include ``s, resolves correctly
    // regardless of AST-walk visitation order. `appendDiagnostics` (not
    // another replaceDiagnostics) since each file's own parse-error
    // diagnostics were already freshly replaced above in this same call --
    // appending on top is never stale, since this whole pipeline reruns
    // from scratch on every real recompile (a cache hit never reaches this
    // code at all, see the early return above).
    // The callee is resolved against each file's own source text: `text`
    // for the primary, the file on disk for an included one (what the
    // preprocessor read it from). The primary's rows are also part of the
    // return value: callers publish the primary's diagnostics from it.
    std::vector<std::string> unitFiles{path};
    for (const auto& s : preprocessed.includeSites)
        if (s.file != path) unitFiles.push_back(s.file);
    for (const auto& f : allIncluded)
        if (std::find(unitFiles.begin(), unitFiles.end(), f) == unitFiles.end())
            unitFiles.push_back(f);
    std::vector<bool> resolvedCalls;
    const std::vector<svfront::ParseError> primaryCallDiags =
        runCallCheck(path, fid, text, walked.calls, unitFiles, resolvedCalls, nullptr);
    m_sdb.replaceUnitChecks(fid, "calls", serializeCalls(walked.calls, resolvedCalls));
    m_sdb.replaceUnitChecks(fid, "types",
                            parsed.checkTypes ? serializeTypeRefs(walked.typeRefs) : "");
    m_sdb.replaceUnitChecks(fid, "imports",
                            parsed.checkTypes ? serializeImports(walked.imports) : "");
    {
        // What they are about, so a live commit finds them by name (plan.md
        // §6.48 S3).
        std::set<std::string> names;
        for (const auto& c : walked.calls) names.insert(c.calleeName);
        if (parsed.checkTypes) {
            for (const auto& r : walked.typeRefs) {
                names.insert(r.name);
                for (size_t start = 0; !r.qualifier.empty();) {
                    const size_t sep = r.qualifier.find("::", start);
                    names.insert(r.qualifier.substr(
                        start, sep == std::string::npos ? std::string::npos : sep - start));
                    if (sep == std::string::npos) break;
                    start = sep + 2;
                }
            }
            for (const auto& i : walked.imports) {
                names.insert(i.pkgName);
                names.insert(i.item);
            }
        }
        m_sdb.replaceUnitCheckNames(fid, names);
    }

    // Always persisted (plan.md §6.4), independent of whether a caller asked
    // for `includedFiles` -- this is what lets a *different* file's own
    // didSave later find "who includes me" via SymbolDatabase::includersOf.
    // Every file this compile read, also one with no rows of its own (a
    // wrapper of `include's): an edit to it changes the unit too (plan.md
    // §6.34 S1). A file the unit no longer reads, and no other unit does,
    // loses the rows this unit's last compile wrote for it.
    std::vector<std::string> readFiles;
    for (const auto& s : preprocessed.includeSites) {
        if (s.file == path) continue;
        if (m_sdb.fileIdFor(s.file) < 0) m_sdb.upsertFile(s.file, "");
        readFiles.push_back(s.file);
    }
    const auto previouslyRead = m_sdb.includedFilesOf(path);
    m_sdb.replaceFileIncludes(fid, readFiles);
    m_sdb.replaceIncludeDirectives(fid, preprocessed.includeDirectives);
    // Such a file goes altogether (plan.md §6.34 S2) unless it was last
    // compiled on its own (an inputs fingerprint): then its rows are its own.
    for (const auto& old : previouslyRead) {
        if (std::find(readFiles.begin(), readFiles.end(), old) != readFiles.end()) continue;
        if (!m_sdb.includersOf(old).empty()) continue;
        const auto stored = m_sdb.storedFile(old);
        if (stored && !stored->inputsFp.empty()) continue;
        m_sdb.removeFile(old);
    }

    // Where this compile included each file (schema v16), the first
    // `include of it. The walker gives a file with no tokens of its own
    // (only `include's or `define's) the scopes open around its lines; only
    // a file with no lines at all gets the compilation unit's.
    std::vector<IncludeSiteRecord> sites;
    for (const auto& s : preprocessed.includeSites) {
        if (std::any_of(sites.begin(), sites.end(),
                        [&](const IncludeSiteRecord& r) { return r.file == s.file; }))
            continue;
        const auto it = walked.includeScopes.find(s.file);
        sites.push_back({s.file, s.includer.empty() ? path : s.includer, s.line,
                         it == walked.includeScopes.end() ? "" : it->second});
    }
    std::vector<std::string> sitedFiles = m_sdb.replaceIncludeSites(fid, path, sites);
    for (const auto& s : sites) sitedFiles.push_back(s.file);

    // Tell a file `include'd in more than one scope which one svlsp uses
    // (re-checked for each file this compile includes, or no longer does).
    const auto primaryContextDiags = contextDiagnostics(m_sdb, path);
    m_sdb.replaceDiagnostics(fid, primaryContextDiags, "context");
    std::sort(sitedFiles.begin(), sitedFiles.end());
    sitedFiles.erase(std::unique(sitedFiles.begin(), sitedFiles.end()), sitedFiles.end());
    for (const auto& file : sitedFiles)
        m_sdb.replaceDiagnostics(m_sdb.upsertFile(file, ""), contextDiagnostics(m_sdb, file),
                                 "context");
    // Protected envelopes (plan.md §6.41), each with the scope open at its
    // first line -- known once the symbols and include sites above are.
    {
        std::unordered_map<std::string, std::vector<ProtectedRegionRow>> byFile;
        byFile[path];
        for (const auto& f : allIncluded) byFile[f];
        for (const auto& r : preprocessed.protectedRegions) {
            const std::string& file = r.file.empty() ? path : r.file;
            byFile[file].push_back(
                {file, r.line, r.endLine, m_sdb.scopeAtPosition(file, {r.line, 0}, false)});
        }
        for (const auto& [file, rows] : byFile) {
            const int64_t id = file == path ? fid : m_sdb.fileIdFor(file);
            if (id >= 0) m_sdb.replaceProtectedRegions(id, rows);
        }
    }
    // Declared types (plan.md §6.21 step 3), once the include sites above
    // are persisted: an included file's package-level positions are in the
    // scope it is `include'd in only through them.
    const std::vector<svfront::ParseError> primaryTypeDiags =
        parsed.checkTypes ? runTypeCheck(path, fid, text, walked.typeRefs, unitFiles)
                          : std::vector<svfront::ParseError>{};
    // Another file's warning can only clear when this unit declares the
    // name it is about -- or, through an `export`, makes a name visible it
    // doesn't declare (plan.md §6.40 D9: re-checking every warning at every
    // commit made a load units x warnings lookups).
    DeclaredNames declared;
    for (const auto& rec : walked.records) declared.names.insert(rec.name);
    // A unit with protected code may hide any name (plan.md §6.41): the
    // other files' warnings become notes.
    declared.all = !preprocessed.protectedRegions.empty() ||
                   std::any_of(walked.imports.begin(), walked.imports.end(),
                               [](const ImportRecord& imp) { return imp.isExport; });
    if (deferRefresh && m_typeChecker) {
        if (!m_deferred) m_deferred.emplace();
        m_deferred->all = m_deferred->all || declared.all;
        if (!m_deferred->all) m_deferred->names.merge(declared.names);
    } else {
        refreshTypeRefDiagnostics(fid, allIncluded, refreshedFiles, declared);
    }
    // Imports (plan.md §6.37), the same way: this unit's checked, then the
    // other files' warnings this commit may have cleared.
    const std::vector<svfront::ParseError> primaryImportDiags =
        parsed.checkTypes ? runImportCheck(fid, walked.imports, unitFiles)
                          : std::vector<svfront::ParseError>{};
    if (!deferRefresh) refreshImportDiagnostics(fid, allIncluded, refreshedFiles, declared);
    // The binds' checks (plan.md §6.74 S6), all of them: a commit can add
    // or remove a target, a bound type or a clashing name.
    std::vector<svfront::ParseError> primaryBindDiags;
    if (!deferRefresh && bindCheckNeeded())
        primaryBindDiags = refreshBindDiagnostics(fid, refreshedFiles);
    if (declaredBefore) {
        const auto afterStart = std::chrono::steady_clock::now();
        auto declaredAfter = m_sdb.declarationsOfUnit(path);
        const RecheckNames names = liveChangedNames(*declaredBefore, declaredAfter);
        m_unitDeclarations[path] = std::move(declaredAfter);
        liveMs += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() -
                                                            afterStart).count();
        if (m_log)
            *m_log << "[live]     " << path << ": " << declaredBefore->size() << " declarations, "
                   << names.changed.size() << " changed";
        if (m_log) {
            size_t shown = 0;
            for (const auto& n : names.changed)
                if (shown++ < 5) *m_log << (shown == 1 ? " (" : ", ") << n;
            if (shown) *m_log << (shown > 5 ? ", ...)" : ")");
            *m_log << ", " << liveMs << " ms\n";
        }
        std::vector<std::string> otherUnits;
        if (!names.changed.empty())
            // By the name index; an upgraded DB not yet indexed reads them all.
            for (auto& u : m_sdb.unitCheckNamesComplete()
                               ? m_sdb.unitsCheckingNames(names.changed)
                               : m_sdb.unitsWithChecks())
                if (u != path) otherUnits.push_back(std::move(u));
        if (!otherUnits.empty()) {
            std::vector<std::string> touched;
            recheckUnits(otherUnits, names, &touched);
            if (refreshedFiles)
                for (auto& f : touched)
                    if (std::find(refreshedFiles->begin(), refreshedFiles->end(), f) ==
                        refreshedFiles->end())
                        refreshedFiles->push_back(std::move(f));
        }
    }

    // Each file's identity as this compile read it (plan.md §6.34 S1), last:
    // the steps above may add rows for these files. An included file's rows
    // now come from this compile, so a fingerprint of its own is cleared --
    // compiled on its own next, it misses the cache. The primary's
    // fingerprint is what a later prepare() compares; none when an
    // `include failed, as the result then depends on a file this compile
    // couldn't name.
    std::vector<std::pair<std::string, std::string>> readHashes;
    for (const auto& s : preprocessed.includeSites) {
        if (s.file == path) continue;
        m_sdb.setFileIdentity(m_sdb.fileIdFor(s.file),
                              {s.hash, s.size, s.mtimeNs, s.statNs, ""});
        readHashes.emplace_back(s.file, s.hash);
    }
    // What the unit read of the inherited macros, and what it leaves of
    // them (plan.md §6.43). The units that read a name whose meaning
    // changed are re-checked by the caller (takeMacroDependents).
    {
        svfront::MacroEffect effect;
        const bool inOrder = parsed.macroOrder && parsed.macroScope;
        if (inOrder) {
            effect = parsed.macroScope->effect;
            for (auto& d : effect.defines)
                if (d.file.empty()) d.file = path;
        }
        const std::string blob = inOrder ? serializeEffect(effect) : std::string{};
        const std::string oldBlob = m_sdb.unitChecks(fid, "macro_effect");
        m_sdb.replaceMacroReads(fid, inOrder ? parsed.macroScope->inheritedReads
                                             : std::map<std::string, svfront::MacroRead>{});
        if (blob != oldBlob) {
            m_sdb.replaceUnitChecks(fid, "macro_effect", blob);
            bool all = false;
            const auto names = changedMacroNames(parseEffect(oldBlob), effect, all);
            if (all || !names.empty())
                for (auto& u : m_sdb.unitsReadingMacros(names, all))
                    if (u != path) m_macroDependents.push_back(std::move(u));
        }
        m_effects.erase(fid);
    }
    auto primaryIdentity = parsed.primary;
    const std::string fpKey = parsed.macroOrder && parsed.macroScope
        ? parsed.baseKey + readsKey(parsed.macroScope->inheritedReads)
        : parsed.inputsKey;
    primaryIdentity.inputsFp = includeFailed(preprocessed)
        ? std::string{}
        : unitFingerprint(fpKey, hash, std::move(readHashes));
    m_sdb.setFileIdentity(fid, primaryIdentity);

    txn.commit();
    if (includedFiles) *includedFiles = std::move(allIncluded);

    // Each with its check's public name as its code (plan.md §6.55 S0;
    // lint's publicSourceName: 'compile' is "syntax").
    std::vector<svfront::ParseError> result;
    auto add = [&](const std::vector<svfront::ParseError>& diags, const char* code) {
        for (auto e : diags) {
            e.code = code;
            result.push_back(std::move(e));
        }
    };
    add(errsByFile[""], "syntax");
    add(includeErrsByFile[""], "include");
    add(ppErrsByFile[""], "preprocess");
    add(coverageErrsByFile[""], "coverage");
    add(returnErrsByFile[""], "return");
    add(prototypeErrsByFile[""], "prototype-type");
    add(primaryContextDiags, "context");
    add(primaryCallDiags, "call");
    add(primaryTypeDiags, "reference");
    add(primaryImportDiags, "import");
    add(primaryUnresolvedDiags, "library");
    add(primaryBindDiags, "bind");
    return result;
}

// The declared-type check (plan.md §6.21 step 3): each type name of the unit
// whose primary is `path` (file `fid`, compiled from `text`) writes at a
// declaration, checked once the whole unit is persisted, as 'reference'
// Warnings with the written name as subject. Every file in `unitFiles` has
// its old rows replaced, even with no references left. Returns the
// primary's.
std::vector<svfront::ParseError> CompilationController::runTypeCheck(
    const std::string& path, int64_t fid, const std::string& text,
    const std::vector<TypeRefRecord>& refs, const std::vector<std::string>& unitFiles)
{
    if (!m_typeChecker) return {};
    const auto start = std::chrono::steady_clock::now();

    // The unit's files' texts: the primary's, and each included file with
    // references, as the preprocessor read it.
    std::unordered_map<std::string, std::string> texts{{path, text}};
    for (const auto& ref : refs)
        if (!ref.file.empty() && !texts.count(ref.file))
            if (auto t = svfront::readFile(ref.file)) texts.emplace(ref.file, std::move(*t));
    const auto problems = m_typeChecker(m_sdb, path, texts, refs);

    std::unordered_map<std::string, std::vector<svfront::ParseError>> warningsByFile;
    std::unordered_map<std::string, std::vector<std::string>> subjectsByFile;
    std::optional<std::vector<ProtectedRegionRow>> regions;
    for (size_t i = 0; i < refs.size() && i < problems.size(); ++i) {
        if (!problems[i]) continue;
        const auto diag = typeRefDiagnostic(refs[i], path, *problems[i], regions);
        if (!diag) continue;
        warningsByFile[refs[i].file].push_back(*diag);
        subjectsByFile[refs[i].file].push_back(typeRefSubject(refs[i]));
    }

    m_sdb.clearDiagnostics("reference", unitFiles);
    size_t warnings = 0;
    for (const auto& [filePath, diags] : warningsByFile) {
        const int64_t fileId = filePath.empty() ? fid : knownFileId(m_sdb, filePath);
        const auto& subjects = subjectsByFile[filePath];
        for (size_t i = 0; i < diags.size(); ++i)
            m_sdb.appendDiagnostics(fileId, {diags[i]}, "reference", subjects[i]);
        warnings += diags.size();
    }
    if (m_log) {
        const auto ms = std::chrono::duration<double, std::milli>(
                            std::chrono::steady_clock::now() - start).count();
        *m_log << "[types]    " << path << ": " << refs.size() << " refs, " << warnings
               << " warnings, " << static_cast<int>(ms) << " ms\n";
        m_log->flush();
    }
    return warningsByFile[""];
}

// The import check (plan.md §6.37) of the unit whose primary is file
// `fid`: every `import` / `export` of a package, checked once the whole unit
// is persisted, as 'import' Warnings with "pkg::item" as subject. Every
// file in `unitFiles` has its old rows replaced. Returns the primary's.
std::vector<svfront::ParseError> CompilationController::runImportCheck(
    int64_t fid, const std::vector<ImportRecord>& imports, const std::vector<std::string>& unitFiles)
{
    if (!m_typeChecker) return {};
    m_sdb.clearDiagnostics("import", unitFiles);
    std::vector<svfront::ParseError> primary;
    std::optional<std::vector<ProtectedRegionRow>> regions;
    for (const auto& imp : imports) {
        auto diag = importDiagnostic(imp, regions);
        if (!diag) continue;
        const int64_t fileId = imp.file.empty() ? fid : knownFileId(m_sdb, imp.file);
        m_sdb.appendDiagnostics(fileId, {*diag}, "import", importSubject(imp));
        if (imp.file.empty()) primary.push_back(std::move(*diag));
    }
    return primary;
}

// Re-checks the 'import' rows of files outside the unit just committed
// (`fid` and `included`), as refreshTypeRefDiagnostics does the
// 'reference' ones: a package compiled after its importers, or a name just
// added to it. Deletes the ones that pass; their files go to
// `refreshedFiles`.
void CompilationController::refreshImportDiagnostics(int64_t fid,
                                                     const std::vector<std::string>& included,
                                                     std::vector<std::string>* refreshedFiles,
                                                     const DeclaredNames& declared)
{
    if (!m_typeChecker) return;
    std::optional<std::vector<ProtectedRegionRow>> regions;
    for (const auto& row : m_sdb.diagnosticsFromSource("import")) {
        if (row.fileId == fid ||
            std::find(included.begin(), included.end(), row.filePath) != included.end())
            continue;
        const size_t sep = row.subject.find("::");
        if (sep == std::string::npos) continue;
        ImportRecord imp;
        imp.pkgName = row.subject.substr(0, sep);
        imp.item = row.subject.substr(sep + 2);
        // The package now declared, or the item.
        if (!declared.covers(imp.pkgName) && !declared.covers(imp.item)) continue;
        imp.line = row.line;
        imp.file = row.filePath;
        // A row is over the package name if the package was unknown, else
        // over the item; a package now known moves it to the item, which
        // follows its `::` (as written nearly always).
        const bool overPackage = row.message.rfind("unknown package", 0) == 0;
        imp.pkgColumn = overPackage ? row.col : 0;
        imp.column = overPackage ? row.col + static_cast<int>(sep) + 2 : row.col;
        const auto now = importDiagnostic(imp, regions);
        if (now && now->message == row.message) continue;
        m_sdb.deleteDiagnostic(row.fileId, row.line, row.col, "import");
        if (now) m_sdb.appendDiagnostics(row.fileId, {*now}, "import", row.subject);
        if (refreshedFiles && std::find(refreshedFiles->begin(), refreshedFiles->end(),
                                        row.filePath) == refreshedFiles->end())
            refreshedFiles->push_back(row.filePath);
    }
}

// The missing-required-argument check (plan.md §6.23), run once every
// symbol of the unit is persisted, so a callee declared later in the same
// file, or in one of its `include's, resolves. Each call's callee is
// resolved against its file's text: `text` for the primary, the file on
// disk for an included one. `only`, when non-null, selects the calls to
// check (by index): their 'call' rows are replaced, the others' kept;
// otherwise every file in `unitFiles` has its 'call' rows replaced.
// `resolved[i]` is set to whether calls[i]'s callee resolved (when
// checked). Returns the primary's new rows.
std::vector<svfront::ParseError> CompilationController::runCallCheck(
    const std::string& path, int64_t fid, const std::string& text,
    const std::vector<CallRecord>& calls, const std::vector<std::string>& unitFiles,
    std::vector<bool>& resolved, const std::vector<size_t>* only,
    std::vector<std::string>* changedFiles)
{
    resolved.resize(calls.size(), false);
    if (!only) m_sdb.clearDiagnostics("call", unitFiles);
    if (!m_calleeResolver) return {};
    std::unordered_map<std::string, std::vector<size_t>> byFile;
    if (only)
        for (size_t i : *only) byFile[calls[i].file].push_back(i);
    else
        for (size_t i = 0; i < calls.size(); ++i) byFile[calls[i].file].push_back(i);
    std::vector<svfront::ParseError> primaryDiags;
    for (const auto& [filePath, indices] : byFile) {
        std::optional<std::string> incText;
        if (!filePath.empty() && !(incText = svfront::readFile(filePath))) continue;
        const int64_t fileId = filePath.empty() ? fid : knownFileId(m_sdb, filePath);
        std::vector<CallRecord> fileCalls;
        size_t deleted = 0;
        for (size_t i : indices) {
            fileCalls.push_back(calls[i]);
            if (only && m_sdb.deleteDiagnostic(fileId, calls[i].nameLine, calls[i].nameColumn,
                                               "call"))
                deleted += static_cast<size_t>(m_sdb.database().changes());
        }
        const auto callees = m_calleeResolver(m_sdb, filePath.empty() ? path : filePath,
                                              filePath.empty() ? text : *incText, fileCalls);
        for (size_t k = 0; k < indices.size() && k < callees.size(); ++k)
            resolved[indices[k]] = callees[k].has_value();
        auto diags = checkMissingArguments(m_sdb, fileCalls, callees);
        // As many rows as before: the same ones (plan.md §6.48 S3 republishes
        // only what changed).
        if (changedFiles && diags.size() != deleted) {
            const std::string f = filePath.empty() ? path : filePath;
            if (std::find(changedFiles->begin(), changedFiles->end(), f) == changedFiles->end())
                changedFiles->push_back(f);
        }
        if (diags.empty()) continue;
        m_sdb.appendDiagnostics(fileId, diags, "call");
        if (filePath.empty()) primaryDiags = std::move(diags);
    }
    return primaryDiags;
}

void CompilationController::recheckUnits(const std::vector<std::string>& units,
                                         const RecheckNames& names,
                                         std::vector<std::string>* touchedFiles)
{
    const auto start = std::chrono::steady_clock::now();
    size_t calls = 0, refs = 0, imports = 0;
    auto touch = [&](const std::string& file) {
        if (touchedFiles &&
            std::find(touchedFiles->begin(), touchedFiles->end(), file) == touchedFiles->end())
            touchedFiles->push_back(file);
    };
    for (const auto& unit : units) {
        const int64_t fid = m_sdb.fileIdFor(unit);
        if (fid < 0) continue;

        // Calls: an unresolved one whose name was declared, and any whose
        // name changed (a removed declaration, a port added or removed).
        std::vector<bool> resolved;
        const auto unitCalls = parseCalls(m_sdb.unitChecks(fid, "calls"), resolved);
        std::vector<size_t> callIdx;
        for (size_t i = 0; i < unitCalls.size(); ++i) {
            const auto& name = unitCalls[i].calleeName;
            if (namesOneOf(names.changed, name) || (!resolved[i] && namesOneOf(names.added, name)))
                callIdx.push_back(i);
        }
        // Type references: one whose name changed. A declaration added
        // clears warnings at the commit that adds it, or for a load's
        // commits in refreshDeferred (refreshTypeRefDiagnostics).
        // Or one whose qualifier names a changed name (`C::T` when C goes,
        // plan.md §6.48 S3).
        auto qualifierChanged = [&](const std::string& q) {
            for (size_t start = 0; !q.empty();) {
                const size_t sep = q.find("::", start);
                if (namesOneOf(names.changed, q.substr(start, sep == std::string::npos
                                                                  ? std::string::npos
                                                                  : sep - start)))
                    return true;
                if (sep == std::string::npos) return false;
                start = sep + 2;
            }
            return false;
        };
        std::vector<TypeRefRecord> unitRefs;
        if (const std::string types = m_sdb.unitChecks(fid, "types"); !types.empty())
            for (auto& r : parseTypeRefs(types))
                if (namesOneOf(names.changed, r.name) || qualifierChanged(r.qualifier))
                    unitRefs.push_back(std::move(r));
        // Imports (plan.md §6.37): one whose package or name changed or
        // was added. Their rows are replaced here, from the stored records.
        if (m_typeChecker) {
            std::optional<std::vector<ProtectedRegionRow>> regions;
            const std::string stored = m_sdb.unitChecks(fid, "imports");
            for (const auto& imp : stored.empty() ? std::vector<ImportRecord>{}
                                                  : parseImports(stored)) {
                const auto touched = [&](const std::string& n) {
                    return namesOneOf(names.changed, n) || namesOneOf(names.added, n);
                };
                if (!touched(imp.pkgName) && !touched(imp.item)) continue;
                const int64_t fileId = imp.file.empty() ? fid : knownFileId(m_sdb, imp.file);
                bool had = m_sdb.deleteDiagnostic(fileId, imp.line, imp.column, "import");
                had = m_sdb.deleteDiagnostic(fileId, imp.line, imp.pkgColumn, "import") || had;
                const auto diag = importDiagnostic(imp, regions);
                if (diag) m_sdb.appendDiagnostics(fileId, {*diag}, "import", importSubject(imp));
                if (had != diag.has_value()) touch(imp.file.empty() ? unit : imp.file);
                ++imports;
            }
        }
        if (callIdx.empty() && unitRefs.empty()) continue;

        const auto text = svfront::readFile(unit);
        if (!text) continue;
        std::vector<std::string> unitFiles{unit};
        for (auto& f : m_sdb.includedFilesOf(unit)) unitFiles.push_back(std::move(f));
        if (!callIdx.empty()) {
            runCallCheck(unit, fid, *text, unitCalls, unitFiles, resolved, &callIdx,
                         touchedFiles);
            m_sdb.replaceUnitChecks(fid, "calls", serializeCalls(unitCalls, resolved));
            calls += callIdx.size();
        }
        if (!unitRefs.empty() && m_typeChecker) {
            std::unordered_map<std::string, std::string> texts{{unit, *text}};
            for (const auto& ref : unitRefs)
                if (!ref.file.empty() && !texts.count(ref.file))
                    if (auto t = svfront::readFile(ref.file)) texts.emplace(ref.file, std::move(*t));
            const auto problems = m_typeChecker(m_sdb, unit, texts, unitRefs);
            std::optional<std::vector<ProtectedRegionRow>> regions;
            for (size_t i = 0; i < unitRefs.size() && i < problems.size(); ++i) {
                const auto& ref = unitRefs[i];
                const int64_t fileId = ref.file.empty() ? fid : knownFileId(m_sdb, ref.file);
                const bool had = m_sdb.deleteDiagnostic(fileId, ref.line, ref.column, "reference");
                const auto diag = problems[i]
                                      ? typeRefDiagnostic(ref, unit, *problems[i], regions)
                                      : std::nullopt;
                if (had != diag.has_value()) touch(ref.file.empty() ? unit : ref.file);
                if (!diag) continue;
                m_sdb.appendDiagnostics(fileId, {*diag}, "reference", typeRefSubject(ref));
            }
            refs += unitRefs.size();
        }
    }
    if (m_log) {
        const auto ms = std::chrono::duration<double, std::milli>(
                            std::chrono::steady_clock::now() - start).count();
        *m_log << "[recheck]  " << units.size() << " units, " << calls << " calls, " << refs
               << " type refs, " << imports << " imports, " << static_cast<int>(ms) << " ms\n";
        m_log->flush();
    }
}

void CompilationController::refreshContextDiagnostics(const std::vector<std::string>& files)
{
    for (const auto& file : files) {
        const int64_t fid = m_sdb.fileIdFor(file);
        if (fid >= 0) m_sdb.replaceDiagnostics(fid, contextDiagnostics(m_sdb, file), "context");
    }
}

// Re-checks the 'reference' rows of files outside the unit just committed
// (`fid` and `included`), which may now resolve: a project load compiles a
// file before the one declaring its types, or the missing type was just
// added. Deletes the ones that do; their files go to `refreshedFiles`.
void CompilationController::refreshTypeRefDiagnostics(int64_t fid,
                                                      const std::vector<std::string>& included,
                                                      std::vector<std::string>* refreshedFiles,
                                                      const DeclaredNames& declared)
{
    if (!m_typeChecker) return;
    std::optional<std::vector<ProtectedRegionRow>> regions;
    std::vector<SubjectDiagnosticRow> rows;
    for (auto& row : m_sdb.diagnosticsFromSource("reference")) {
        if (row.fileId == fid ||
            std::find(included.begin(), included.end(), row.filePath) != included.end())
            continue;
        // The type's own name (`p::T` names T; a package now declared
        // declares T with it).
        if (!declared.covers(typeRefOfSubject(row.subject, 0, 0, "").name)) continue;
        rows.push_back(std::move(row));
    }
    for (size_t begin = 0; begin < rows.size();) {
        size_t end = begin;
        std::vector<TypeRefRecord> refs;
        for (; end < rows.size() && rows[end].fileId == rows[begin].fileId; ++end) {
            const auto& row = rows[end];
            refs.push_back(typeRefOfSubject(row.subject, row.line, row.col, row.filePath));
        }
        const auto problems = m_typeChecker(m_sdb, rows[begin].filePath, {}, refs);
        bool cleared = false;
        for (size_t i = 0; i < refs.size() && i < problems.size(); ++i) {
            const auto& row = rows[begin + i];
            if (!problems[i]) {
                m_sdb.deleteDiagnostic(row.fileId, row.line, row.col, "reference");
                cleared = true;
                continue;
            }
            // Still unresolved, but protected code may now be in reach
            // (plan.md §6.41): the Warning becomes a note, or goes.
            if (isProtectedNote(row.message)) continue;
            const auto diag = typeRefDiagnostic(refs[i], row.filePath, *problems[i], regions);
            if (diag && !isProtectedNote(diag->message)) continue;
            m_sdb.deleteDiagnostic(row.fileId, row.line, row.col, "reference");
            if (diag) m_sdb.appendDiagnostics(row.fileId, {*diag}, "reference", row.subject);
            cleared = true;
        }
        if (cleared && refreshedFiles) refreshedFiles->push_back(rows[begin].filePath);
        begin = end;
    }
}

bool CompilationController::bindCheckNeeded()
{
    if (m_sdb.hasBinds()) return true;
    if (!m_bindDiagsStored) m_bindDiagsStored = m_sdb.hasDiagnosticsFrom("bind");
    return *m_bindDiagsStored;
}

std::vector<svfront::ParseError> CompilationController::refreshBindDiagnostics(
    int64_t primaryFid, std::vector<std::string>* refreshedFiles)
{
    struct Key {
        int line, col;
        std::string message;
        auto operator<=>(const Key&) const = default;
    };
    std::map<int64_t, std::set<Key>> before;
    std::map<int64_t, std::string> paths;
    if (m_bindDiagsStored.value_or(true))
        for (const auto& d : m_sdb.diagnosticsFromSource("bind")) {
            before[d.fileId].insert({d.line, d.col, d.message});
            paths[d.fileId] = d.filePath;
        }
    std::map<int64_t, std::vector<svfront::ParseError>> now;
    const auto binds = m_sdb.allBinds();
    for (const auto& row : binds) {
        const auto& b = row.bind;
        paths[row.fileId] = row.filePath;
        auto& out = now[row.fileId];
        const auto unit = m_sdb.bindTargetUnit(row, row.filePath);
        if (!unit) {
            out.push_back({b.targetLine, b.targetColumn,
                           "unknown bind target '" + b.target +
                               "': no module, interface or instance of that name (LRM 23.11)",
                           {}, 2, b.targetColumn + static_cast<int>(b.target.size())});
            continue;
        }
        const int instEnd = b.instColumn + static_cast<int>(b.instName.size());
        if (unit->kind == "Interface") {
            const auto bound = m_sdb.designUnitNamed(b.instType, row.filePath);
            if (bound && (bound->kind == "Module" || bound->kind == "Program"))
                out.push_back({b.instLine, b.instColumn,
                               "only an interface or checker can be bound into interface '" +
                                   unit->name + "', not " +
                                   (bound->kind == "Module" ? "module '" : "program '") +
                                   b.instType + "' (LRM 23.11)",
                               {}, 1, instEnd});
        }
        if (b.instName.empty() || b.instanceForm || !b.targetInstances.empty()) continue;
        // A name the target declares, other than a bound instance (this
        // bind's, or another's: two binds of one name clash too).
        const std::string scope = unit->scope.empty() ? unit->name : unit->scope + "::" + unit->name;
        auto isBound = [&](const SymbolRow& r) {
            return r.kind == "Instance" &&
                   std::any_of(binds.begin(), binds.end(), [&](const BindRow& o) {
                       return o.filePath == r.filePath && o.bind.instLine == r.line &&
                              o.bind.instColumn == r.col;
                   });
        };
        std::optional<SymbolRow> clash;
        int sameName = 0;
        for (const auto& r : m_sdb.findSymbolsInScope(scope, b.instName)) {
            if (!isBound(r)) {
                if (!clash) clash = r;
            } else {
                ++sameName;
            }
        }
        if (clash)
            out.push_back({b.instLine, b.instColumn,
                           "'" + b.instName + "' is already declared in " + unit->name +
                               " (line " + std::to_string(clash->line) +
                               "): a bound instance needs a new name there (LRM 23.11)",
                           {}, 1, instEnd});
        else if (sameName > 1)
            out.push_back({b.instLine, b.instColumn,
                           "another bind already adds an instance '" + b.instName + "' to " +
                               unit->name + " (LRM 23.11)",
                           {}, 1, instEnd});
    }
    m_bindDiagsStored = std::any_of(now.begin(), now.end(),
                                    [](const auto& kv) { return !kv.second.empty(); });
    for (const auto& [fid, path] : paths) {
        std::set<Key> after;
        for (const auto& e : now[fid]) after.insert({e.line, e.column, e.message});
        if (after == before[fid]) continue;
        m_sdb.replaceDiagnostics(fid, now[fid], "bind");
        if (fid != primaryFid && refreshedFiles &&
            std::find(refreshedFiles->begin(), refreshedFiles->end(), path) ==
                refreshedFiles->end())
            refreshedFiles->push_back(path);
    }
    return now[primaryFid];
}

void CompilationController::refreshDeferred(std::vector<std::string>* refreshedFiles)
{
    if (refreshedFiles) refreshedFiles->clear();
    if (bindCheckNeeded()) refreshBindDiagnostics(-1, refreshedFiles);
    if (!m_deferred) return;
    const DeclaredNames declared = std::move(*m_deferred);
    m_deferred.reset();
    std::vector<std::string> types, imports;
    refreshTypeRefDiagnostics(-1, {}, &types, declared);
    refreshImportDiagnostics(-1, {}, &imports, declared);
    if (refreshedFiles) {
        refreshedFiles->insert(refreshedFiles->end(), types.begin(), types.end());
        for (auto& f : imports)
            if (std::find(refreshedFiles->begin(), refreshedFiles->end(), f) == refreshedFiles->end())
                refreshedFiles->push_back(std::move(f));
    }
}

// A declared-type warning (plan.md §6.21 step 3) for `ref`, written in the
// unit whose primary is `unitPath`: a Warning, or -- when protected code in
// reach may declare the name (plan.md §6.41) -- an Information note, or
// nothing when notes are off. `regions` is fetched on first use.
std::optional<svfront::ParseError> CompilationController::typeRefDiagnostic(
    const TypeRefRecord& ref, const std::string& unitPath, const std::string& message,
    std::optional<std::vector<ProtectedRegionRow>>& regions) const
{
    // Over the type's own name (plan.md §6.48 S1).
    svfront::ParseError diag{ref.line, ref.column, message, {}, 2,
                    ref.column + static_cast<int>(ref.name.size())};
    if (!regions) regions = m_sdb.protectedRegions();
    if (const auto region = m_sdb.protectedRegionReaching(
            *regions, ProtectedReach::Type, ref.file.empty() ? unitPath : ref.file,
            {ref.line, ref.column}, ref.qualifier))
        if (!m_sdb.markProtected(diag, *region)) return std::nullopt;
    return diag;
}

// importProblem, with protected code in reach (plan.md §6.41): an unknown
// package may be one at compilation-unit level, a missing item one in the
// package.
std::optional<svfront::ParseError> CompilationController::importDiagnostic(
    const ImportRecord& imp, std::optional<std::vector<ProtectedRegionRow>>& regions) const
{
    auto diag = importProblem(m_sdb, imp);
    if (!diag) return diag;
    if (!regions) regions = m_sdb.protectedRegions();
    const bool unknownPackage = diag->message.rfind("unknown package", 0) == 0;
    if (const auto region = m_sdb.protectedRegionReaching(
            *regions, unknownPackage ? ProtectedReach::Package : ProtectedReach::PackageItem,
            imp.file, {imp.line, imp.column}, imp.pkgName))
        if (!m_sdb.markProtected(*diag, *region)) return std::nullopt;
    return diag;
}
