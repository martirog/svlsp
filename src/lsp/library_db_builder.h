#pragma once
#include <cstdint>
#include <iosfwd>
#include <string>
#include <vector>
#include "db/compilation_controller.h"
#include "db/project_refresher.h"

struct ProjectConfig;

// Compiles a `.svlsp.json` manifest or `.f`/`.svlsp.f` filelist into a
// persistent SQLite database at a given path -- the engine behind
// `svlsp --build-db` (plan.md §6.19), factored out of main.cpp so it's
// unit-testable, and so an in-process caller (§6.19 piece 3's lazy
// build-and-cache path, ProjectRegistry) can reuse it directly rather than
// only via a separate CLI invocation.
class LibraryDbBuilder {
public:
    struct Result {
        bool        ok{false};
        int         fileCount{0};
        int64_t     diagnosticCount{0};
        std::string error; // set only when !ok
        ProjectRefresher::Result refresh{}; // what the refresh did (plan.md §6.34 S2)
        // The config's library DBs that can't be used or look wrong
        // (plan.md §6.40 D1): "library DB <path> (listed in <config>) <problem>".
        std::vector<std::string> libraryWarnings;
        // Ones that work but are older than this svlsp (plan.md §6.45 S5),
        // the same shape: "library DB <path> (listed in <config>) <note>".
        std::vector<std::string> libraryNotes;
    };

    // Dispatches `configPath` to ProjectManifestParser or FilelistParser by
    // extension (`.json` vs everything else -- the same rule ProjectRegistry
    // already uses), compiles every resulting file into a fresh Database at
    // `outputPath`, and returns a summary. `progressLog`, when non-null,
    // receives one line per file parsed (same shape as
    // CompilationController's own logStream parameter). On a config parse
    // failure, returns `{ok=false, error=<message>}` without creating
    // `outputPath` at all. Resolves `configPath`'s own `libraryDbSources`
    // first (see resolveLibraryDbSources below), so a library being built
    // can itself depend on other lazily-cached libraries.
    //
    // `currentVersion`, when non-empty (main.cpp's --build-db path passes
    // SVLSP_GIT_VERSION), is compared against whatever `outputPath` already
    // has recorded via SymbolDatabase::builtByVersion(). A mismatch --
    // including "nothing recorded", e.g. `outputPath` predates this feature
    // or is being built for the first time -- forces a full rebuild
    // (SymbolDatabase::resetAllFiles(), clearing the per-file content-hash
    // cache) before compiling, since that cache has no way to know the
    // *parser itself* changed between two builds of the same output path.
    // Left "" (the default) skips the check entirely, matching every
    // pre-existing call site's behavior exactly (a caller with no version
    // information to offer, e.g. the live server's own lazy
    // ProjectRegistry-driven build via resolveLibraryDbSources below).
    // `builtByVersion()` is always updated to `currentVersion` at the end of
    // a successful build, but only when it's non-empty -- a caller that
    // didn't supply one never clobbers a real value an earlier --build-db
    // run recorded.
    //
    // `collectDocs` false (`--build-db --no-doc-comments`, plan.md §6.31)
    // stores no doc comments. The setting is part of the recorded build
    // version, so switching it forces the same full rebuild a new binary
    // does -- otherwise unchanged files would keep (or keep lacking) docs.
    //
    // `walker`, when set, is the parse every file goes through
    // (CompilationController::setWalker): the live server passes its parse
    // worker's, so a lazily built library's parse memory stays out of the
    // server too (plan.md §6.33 C1). Unset, the parse runs in-process.
    //
    // `jobs` > 1 parses that many units at once (plan.md §6.34 S8,
    // `--build-db --jobs`); only with the in-process walker.
    static Result build(const std::string& configPath, const std::string& outputPath,
                        std::ostream* progressLog = nullptr,
                        const std::string& currentVersion = "",
                        bool collectDocs = true,
                        const CompilationController::Walker& walker = {},
                        int jobs = 1);

    // For each `config.libraryDbSources` entry (plan.md §6.19 piece 3):
    // if its cachePath already exists on disk, leave it alone; otherwise
    // build it from its configPath via build() above. Either way, appends
    // cachePath to `config.libraryDbs` so the ordinary attach-and-query
    // machinery (SymbolDatabase::attachLibraryDbs, wired in via
    // ProjectCompiler::loadProject) picks it up exactly like a directly
    // referenced prebuilt DB (piece 2) -- piece 3 subsumes piece 2 this
    // way, per plan.md §6.19's own design. Called from both build() itself
    // (so a library's own config can transitively depend on further
    // lazily-cached libraries) and ProjectRegistry (for the live server).
    // Throws std::runtime_error if building a missing cache fails.
    // Deliberately does NOT detect a dependency cycle between configs (e.g.
    // A's libraryDbSources building B, whose own libraryDbSources builds
    // A) -- disclosed, not fixed, in this first cut.
    // `walker` as for build().
    //
    // A cache that exists is checked against its sources (checkLibraryDb,
    // plan.md §6.34 S7): when stale, it is rebuilt -- incrementally, from a
    // copy of it, into `<cache>.tmp` -- and renamed into place, under the
    // cache's writer lock. `rebuilt`, when non-null, receives those paths
    // (an attached copy must be re-attached to see the new file).
    static void resolveLibraryDbSources(ProjectConfig& config,
                                        std::ostream* progressLog = nullptr,
                                        const std::string& currentVersion = "",
                                        const CompilationController::Walker& walker = {},
                                        std::vector<std::string>* rebuilt = nullptr);

    // `svlsp --build-db <config> --output <db> --check` (plan.md §6.34 S7):
    // whether `outputPath` is up to date with `configPath`'s files, without
    // changing it. Stale when the DB is missing, of another schema or svlsp
    // build, or a refresh would compile or remove anything. `why` says
    // what, when stale.
    struct CheckResult {
        bool ok{false};    // the check ran (false: `why` is the error)
        bool stale{false};
        std::string why;
    };
    static CheckResult check(const std::string& configPath, const std::string& outputPath,
                             const std::string& currentVersion = "", bool collectDocs = true);

    // Whether builds give an unresolved name that protected code may
    // declare an Information note (true) or no diagnostic (plan.md §6.41;
    // `--build-db --no-protected-notes`). For the whole process.
    static void setProtectedNotes(bool on) { protectedNotesFlag() = on; }
    static bool& protectedNotesFlag()
    {
        static bool on = true;
        return on;
    }
};
