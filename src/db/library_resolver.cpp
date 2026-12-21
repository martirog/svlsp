#include "db/library_resolver.h"
#include <svfront/path_names.h>
#include "db/compilation_controller.h"
#include "db/symbol_database.h"
#include <svfront/compiler_directive_stripper.h>
#include <svfront/file_utils.h>
#include <svfront/sv_preprocessor.h>
#include "compiler/sv_tree_walker.h"
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace {

// Module/Interface/Program names declared in `text` (a raw parse — nothing
// is persisted to the DB here). Honors the project's includeDirs/defines so
// `-v`/`-y` files preprocess consistently with the rest of the project.
std::vector<std::string> declaredTypeNames(const std::string& text, const std::string& path,
                                            const ProjectConfig& config,
                                            const CompilationController& controller) {
    auto stripped = svfront::CompilerDirectiveStripper::strip(text, path);
    svfront::SvPreprocessor pp(config.includeDirs);
    for (const auto& h : config.preincludes) pp.preinclude(h);  // plan.md §6.40 D8
    for (const auto& [name, value] : config.defines) pp.define(name, value);
    auto preprocessed = pp.process(stripped.source, path);
    auto walked = controller.walk(preprocessed.source, preprocessed.sourceMap, true, "");

    std::vector<std::string> names;
    for (const auto& r : walked.records) {
        if (r.kind == ParseRecordKind::Module || r.kind == ParseRecordKind::Interface ||
            r.kind == ParseRecordKind::Program) {
            names.push_back(r.name);
        }
    }
    return names;
}

// Searches `-y` directories x `+libext+` extensions, in declared order, for
// `dir/<name><ext>`. Returns {path, content} of the first match.
std::optional<std::pair<std::string, std::string>> searchLibraryDirs(
    const std::string& name, const ProjectConfig& config) {
    for (const auto& dir : config.libraryDirs) {
        for (const auto& ext : config.libExtensions) {
            std::string candidate = dir + "/" + name + ext;
            if (auto text = svfront::readFile(candidate)) {
                return std::make_pair(svfront::pathnames::canonical(candidate), std::move(*text));
            }
        }
    }
    return std::nullopt;
}

} // namespace

int LibraryResolver::resolve(const ProjectConfig& config, CompilationController& controller,
                              SymbolDatabase& sdb, std::vector<std::string>* compiledPaths) {
    // Pre-index -v files' declared names. Not compiled/persisted unless a
    // name is actually resolved against them below.
    std::unordered_map<std::string, std::string> vIndex;    // type name -> path
    std::unordered_map<std::string, std::string> vContent;  // path -> content
    for (const auto& vPath : config.libraryFiles) {
        auto text = svfront::readFile(vPath);
        if (!text) continue;
        for (const auto& name : declaredTypeNames(*text, vPath, config, controller)) {
            vIndex.try_emplace(name, vPath); // first -v file wins on a name clash
        }
        vContent[vPath] = *text;
    }

    std::unordered_set<std::string> failedNames;
    std::unordered_set<std::string> compiledSet;
    int compiledCount = 0;

    while (true) {
        auto unresolved = sdb.unresolvedInstantiatedTypeNames();
        std::string name;
        for (const auto& n : unresolved) {
            if (!failedNames.count(n)) { name = n; break; }
        }
        if (name.empty()) break; // nothing left to attempt

        std::string resolvedPath, resolvedText;
        if (auto it = vIndex.find(name); it != vIndex.end()) {
            resolvedPath = it->second;
            resolvedText = vContent[resolvedPath];
        } else if (auto found = searchLibraryDirs(name, config)) {
            resolvedPath = found->first;
            resolvedText = found->second;
        }

        if (resolvedPath.empty() || compiledSet.count(resolvedPath)) {
            // Either nowhere to find it, or we already compiled the one file
            // that could have declared it and the name is still unresolved
            // (declared under a different name, or not there at all) --
            // don't retry, or this would loop forever.
            failedNames.insert(name);
            continue;
        }

        controller.compile(resolvedPath, resolvedText, &config);
        compiledSet.insert(resolvedPath);
        if (compiledPaths) compiledPaths->push_back(resolvedPath);
        ++compiledCount;
    }

    sdb.clearDiagnostics("library");
    // A design protected code may declare (plan.md §6.41): a note, or none.
    const auto regions = failedNames.empty() ? std::vector<ProtectedRegionRow>{}
                                             : sdb.protectedRegions();
    const auto hidden = sdb.protectedRegionReaching(regions, ProtectedReach::Design, "", {0, 0});
    for (const auto& name : failedNames) {
        std::unordered_map<int64_t, std::vector<svfront::ParseError>> byFile;
        for (const auto& ref : sdb.instantiationsOfType(name)) {
            svfront::ParseError e = unresolvedInstantiationDiagnostic(name, ref.line, ref.conditional);
            if (hidden && !sdb.markProtected(e, *hidden)) continue;
            byFile[ref.fileId].push_back(std::move(e));
        }
        for (const auto& [fileId, errs] : byFile) sdb.appendDiagnostics(fileId, errs, "library", name);
    }

    return compiledCount;
}
