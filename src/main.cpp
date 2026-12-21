#include <lsp/io/standardio.h>
#include "lsp/server.h"
#include "lsp/library_db_builder.h"
#include "lsp/project_manifest_parser.h"
#include "lsp/project_registry.h"
#include "lsp/socket_daemon.h"
#include "lsp/socket_relay.h"
#include "lsp/unix_socket.h"
#include "compiler/filelist_parser.h"
#include "compiler/project_config.h"
#include "compiler/parse_worker.h"
#include "db/db_lock.h"
#include "svlsp_git_version.h"
#include <algorithm>
#include <csignal>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <sstream>
#include <streambuf>
#include <unordered_set>
#include <unistd.h>
#include "lsp/lint_report.h"

namespace {

// Renders `LibraryDbBuilder`/`CompilationController`'s per-file progress
// lines ("[parsed] <path>", "[parsed] <path> (cached)", "[parsed]
// included: <path>") as a single, growing, in-place counter on stderr
// instead of a scrolling log -- the total file count isn't known upfront
// (transitive `include`s and -v/-y library resolution both discover more
// files as compilation proceeds), so `total` starts at `floorTotal` (the
// project's own explicit file list -- a known lower bound) and grows to
// match however many distinct files have actually been seen once that
// bound is exceeded. A `std::streambuf` (not a wrapper function) so it can
// be handed anywhere an `std::ostream*` progress log is accepted, with zero
// changes to LibraryDbBuilder/CompilationController/ProjectCompiler.
class ProgressCounterBuf : public std::streambuf {
public:
    // `tee`, when set (`--log-files`, plan.md §6.69), also gets every line.
    explicit ProgressCounterBuf(int floorTotal, std::ostream* tee = nullptr)
        : m_floorTotal(floorTotal), m_tee(tee)
    {
    }

    // Call after the compile finishes to erase the last in-place line.
    void finish()
    {
        if (m_rendered) std::cerr << '\r' << std::string(m_lastWidth, ' ') << '\r';
    }

protected:
    int_type overflow(int_type ch) override
    {
        if (traits_type::eq_int_type(ch, traits_type::eof())) return ch;
        char c = traits_type::to_char_type(ch);
        if (c == '\n') {
            if (m_tee) {
                *m_tee << m_line << '\n';
                m_tee->flush();
            }
            handleLine(m_line);
            m_line.clear();
        } else {
            m_line.push_back(c);
        }
        return ch;
    }

private:
    void handleLine(const std::string& line)
    {
        static const std::string kIncludedPrefix = "[parsed]   included: ";
        static const std::string kParsedPrefix   = "[parsed] ";
        static const std::string kCachedSuffix   = " (cached)";

        std::string path;
        if (line.compare(0, kIncludedPrefix.size(), kIncludedPrefix) == 0) {
            path = line.substr(kIncludedPrefix.size());
        } else if (line.compare(0, kParsedPrefix.size(), kParsedPrefix) == 0) {
            path = line.substr(kParsedPrefix.size());
            if (path.size() >= kCachedSuffix.size() &&
                path.compare(path.size() - kCachedSuffix.size(), kCachedSuffix.size(),
                             kCachedSuffix) == 0)
                path.resize(path.size() - kCachedSuffix.size());
        } else {
            return; // not a per-file progress line -- ignore
        }

        m_seen.insert(std::move(path));
        int total = std::max<int>(m_floorTotal, static_cast<int>(m_seen.size()));

        std::ostringstream rendered;
        rendered << "svlsp: compiling... " << m_seen.size() << "/" << total << " files";
        std::string text = rendered.str();
        std::cerr << '\r' << text;
        if (text.size() < m_lastWidth) std::cerr << std::string(m_lastWidth - text.size(), ' ');
        std::cerr.flush();
        m_lastWidth = text.size();
        m_rendered  = true;
    }

    int m_floorTotal;
    std::ostream* m_tee;
    std::string m_line;
    std::unordered_set<std::string> m_seen;
    std::size_t m_lastWidth{0};
    bool m_rendered{false};
};

// The explicit top-level file count from `configPath` (the same dispatch
// LibraryDbBuilder::build uses), or 0 if it can't be parsed -- used only as
// ProgressCounterBuf's starting floor, so a parse failure here just means
// the counter starts at 0 rather than a real error; LibraryDbBuilder::build
// itself reports the actual parse error below.
int explicitFileCount(const std::string& configPath)
{
    try {
        ProjectConfig config = configPath.ends_with(".json")
            ? ProjectManifestParser::parse(configPath)
            : FilelistParser::parse(configPath,
                  std::filesystem::path(configPath).parent_path().string());
        return static_cast<int>(config.files.size());
    } catch (const std::exception&) {
        return 0;
    }
}

// svlsp --build-db <config-path> --output <db-path>: compiles a
// .svlsp.json manifest or .f/.svlsp.f filelist into a persistent SQLite DB
// at <db-path>, then exits -- lets a pre-built library DB (plan.md §6.19)
// be produced ahead of time, independent of any editor session, and
// without ever entering the normal initialize/stdio message loop. The
// actual compile work lives in LibraryDbBuilder (src/lsp/library_db_builder.h),
// factored out so it's unit-testable; this is just the CLI-facing wrapper.
// Returns the process exit code.
int buildDb(const std::string& configPath, const std::string& outputPath, bool collectDocs,
            bool wait, int jobs, std::ostream* log)
{
    // One writer at a time (plan.md §6.34 S3). A server that has the DB
    // open refreshes it itself; another --build-db is waited for with
    // --wait.
    DbLock lock;
    if (!lock.acquire(outputPath, "build-db")) {
        int pid = 0;
        const auto who = DbLock::holder(outputPath, &pid);
        if (who == DbLock::Holder::Server && !wait) {
            std::cerr << "svlsp: svlsp pid " << pid << " has '" << outputPath
                      << "' open; it refreshes it itself (--wait to wait for it)\n";
            return 0;
        }
        if (!wait) {
            std::cerr << "svlsp: svlsp --build-db pid " << pid << " is writing '" << outputPath
                      << "' (--wait to wait for it)\n";
            return 1;
        }
        std::cerr << "svlsp: waiting for pid " << pid << " to release '" << outputPath << "'\n";
        if (!lock.acquire(outputPath, "build-db", /*wait=*/true)) {
            std::cerr << "svlsp: can't lock '" << outputPath << "'\n";
            return 1;
        }
    }

    // Progress feedback goes to stderr as a single growing counter (see
    // ProgressCounterBuf above) -- unlike the server's --log-files (which
    // targets a file and keeps every line, since stdout/stderr are reserved
    // for the LSP client there), this is a one-shot CLI invocation with a
    // real terminal to update in place.
    ProgressCounterBuf progressBuf(explicitFileCount(configPath), log);
    std::ostream progressStream(&progressBuf);

    // SVLSP_GIT_VERSION lets LibraryDbBuilder::build detect (and rebuild
    // past) a DB left over from a different svlsp binary -- see its own doc
    // comment. Only available here, not in svlsp_lib, since it's baked into
    // the `svlsp` target alone (see --version above); every other build()
    // call site (the live server's own lazy ProjectRegistry-driven path)
    // has no version to offer and passes "" (build()'s default), skipping
    // the check exactly as before this feature existed.
    auto result = LibraryDbBuilder::build(configPath, outputPath, &progressStream,
                                          SVLSP_GIT_VERSION, collectDocs, {}, jobs);
    progressBuf.finish();
    if (!result.ok) {
        std::cerr << "svlsp: error parsing '" << configPath << "': " << result.error << '\n';
        return 1;
    }

    for (const auto& w : result.libraryWarnings) std::cerr << "svlsp: warning: " << w << '\n';
    for (const auto& n : result.libraryNotes) std::cerr << "svlsp: note: " << n << '\n';
    std::cerr << "svlsp: built '" << outputPath << "' -- " << result.fileCount
               << " files compiled, " << result.refresh.removed << " removed, "
               << result.diagnosticCount << " diagnostics";
    if (result.refresh.rechecked)
        std::cerr << "; cross-file checks re-run in "
                  << static_cast<long>(result.refresh.recheckMs) << " ms";
    std::cerr << '\n';
    return 0;
}

// svlsp --lint <config> [--output <db>] [--fail-on <severity>] (plan.md
// §6.50 S5): loads the project as --build-db does (into <db>, else a
// temporary one), then prints every diagnostic of its files as an editor
// shows them, one "file:line:col: severity: message [id]" line each, to
// stdout. Exits 1 when one is at <severity> (default error) or worse, 2
// when the project can't be loaded, else 0.
int lintProject(const std::string& configPath, const std::string& outputPath,
                const std::string& failOn, bool collectDocs, int jobs, std::ostream* log)
{
    namespace fs = std::filesystem;
    std::string db = outputPath;
    const bool temporary = db.empty();
    if (temporary)
        db = (fs::temp_directory_path() / ("svlsp-lint-" + std::to_string(::getpid()) + ".db")).string();
    const int built = buildDb(configPath, db, collectDocs, /*wait=*/true, jobs, log);
    LintReport report;
    if (built == 0) report = lintReport(configPath, db);
    if (temporary)
        for (const char* ext : {"", "-wal", "-shm", ".lock"}) {
            std::error_code ec;
            fs::remove(db + ext, ec);
        }
    if (built != 0) return 2;
    if (!report.error.empty()) {
        std::cerr << "svlsp: can't report on '" << configPath << "': " << report.error << '\n';
        return 2;
    }
    for (const auto& line : report.lines) std::cout << line << '\n';
    std::cout.flush();
    std::cerr << "svlsp: " << report.counts[1] << " errors, " << report.counts[2] << " warnings, "
              << report.counts[3] << " infos, " << report.counts[4] << " hints\n";
    return lintFails(report, failOn) ? 1 : 0;
}

} // namespace

// Entry point — reads LSP JSON-RPC from stdin, writes responses to stdout.
// stderr is reserved for diagnostic logging (lsp-mode ignores it).
//
// --version: prints "svlsp <version> (git <commit>[-dirty], <Debug|Release>
// build)" to stdout and exits immediately, ignoring every other flag.
//
// --log-files <path>: opens <path> (appending) and logs every file the
// compiler parses/persists — the primary file on each didOpen/didChange,
// plus every `include`d file discovered that pass. Lets you confirm a
// multi-file project's full expected file set actually got parsed, rather
// than silently missing files (e.g. a misconfigured include path).
// With --build-db or --lint, the files that run compiles (plan.md §6.69).
//
// --log-requests <path>: opens <path> (appending) and logs one line per
// request and compile with its lock wait and run time (request_log.h) --
// the server's own share of a request's latency, for profiling.
//
// --build-db <config-path> --output <db-path>: an alternate, one-shot mode
// (see buildDb() above) that compiles a project into a persistent DB file
// and exits, instead of starting the normal server loop. `<config-path>`/
// `<db-path>`/`--log-files`'s own `<path>` must each be the literal next
// argument after their flag -- `--build-db --output db.f config.f` (flags
// grouped before their values) is NOT accepted, only `--build-db config.f
// --output db.f` (each flag immediately followed by its own value); see
// plan.md §6.19 and docs/usage.md. Adding --no-doc-comments stores no doc
// comments (plan.md §6.31), for a smaller DB. A server holding the DB open
// (plan.md §6.34 S3) makes --build-db exit 0 at once (the server refreshes
// it); --wait waits for the holder instead. --check builds nothing: it exits
// 0 when <db-path> is up to date with <config-path>'s files, 1 when it is
// stale (plan.md §6.34 S7). --jobs N parses N units at once (default 1;
// plan.md §6.34 S8).
int main(int argc, char** argv)
{
    // Checked in its own pass, ahead of everything else: --version must
    // short-circuit unconditionally, regardless of what else is on the
    // command line, rather than participate in --build-db/--output/
    // --log-files's own value-parsing rules below. Answers "which commit was
    // this binary actually built from" in one command -- useful any time a
    // copy made via `tools/build.sh --output-dir` is suspected of being
    // stale relative to the source tree (see handoff.md's own account of a
    // debugging session that had no fast way to rule this out).
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--version") == 0) {
            std::cout << "svlsp " SVLSP_VERSION " (git " SVLSP_GIT_VERSION ", "
                          SVLSP_BUILD_TYPE " build)\n";
            return 0;
        }
    }

    // The parse worker the server starts (plan.md §6.33 C1): the socket to
    // the server is on stdin. Not a user-facing flag.
    if (argc == 2 && std::strcmp(argv[1], "--internal-parse-worker") == 0) {
        // A daemon's stop signals are blocked, and the mask survives exec.
        sigset_t none;
        sigemptyset(&none);
        sigprocmask(SIG_SETMASK, &none, nullptr);
        return runParseWorker(0);
    }

    std::ofstream logFile;
    std::ostream* logStream = nullptr;
    std::ofstream requestLogFile;
    std::ostream* requestLog = nullptr;
    std::string buildDbConfigPath;
    std::string buildDbOutputPath;
    std::string lintConfigPath;     // --lint (plan.md §6.50 S5)
    std::string lintFailOn = "error";
    bool collectDocs = true;
    bool waitForLock = false;
    bool checkOnly = false;
    // --build-db parses this many units at once (plan.md §6.34 S8). One by
    // default: the commits (their cross-file checks) are the bottleneck, so
    // more gains ~10% on the generated project for twice the memory.
    int buildJobs = 1;
    bool inProcessParse = false;
    std::size_t parseWorkerMaxRssMb = ParseWorker::Options{}.maxRssMb;
    unsigned parseWorkerIdleSeconds = ParseWorker::Options{}.idleSeconds;
    // The Unix-socket modes (plan.md §6.38).
    enum class Mode { Stdio, Relay, Daemon, SocketPath } mode = Mode::Stdio;
    std::string socketPath;  // --socket / --daemon [PATH]; "" = the default
    std::string rootDir;     // --root DIR, or --socket-path's [DIR]
    std::chrono::seconds idleTimeout = SocketDaemon::Options{}.idleTimeout;
    bool preload = true;
    // The flags a relay passes on to the server it starts (paths absolute:
    // the server runs in /).
    std::vector<std::string> serverArgs;
    auto absolute = [](const char* p) { return std::filesystem::absolute(p).string(); };
    for (int i = 1; i < argc; ++i) {
        // A flag's value is required to be the very next argv entry; if
        // that's missing, or looks like another flag (starts with "--"),
        // don't silently swallow it as the value (the original bug this
        // guards against: `--build-db --output out.db config.f` used to
        // consume the literal string "--output" as the config path, leave
        // `--output`'s own real value/`config.f` unparsed, and fail later
        // with a confusing "--build-db requires --output" even though
        // --output was right there).
        const bool nextIsMissingOrFlag =
            i + 1 >= argc || (argv[i + 1][0] == '-' && argv[i + 1][1] == '-');

        if (std::strcmp(argv[i], "--log-files") == 0) {
            if (nextIsMissingOrFlag) {
                std::cerr << "svlsp: --log-files requires a <path> argument "
                             "immediately after it\n";
                return 1;
            }
            const char* logPath = argv[++i];
            serverArgs.insert(serverArgs.end(), {"--log-files", absolute(logPath)});
            logFile.open(logPath, std::ios::out | std::ios::app);
            if (logFile)
                logStream = &logFile;
            else
                std::cerr << "svlsp: warning: could not open --log-files path '"
                          << logPath << "'\n";
        } else if (std::strcmp(argv[i], "--log-requests") == 0) {
            if (nextIsMissingOrFlag) {
                std::cerr << "svlsp: --log-requests requires a <path> argument "
                             "immediately after it\n";
                return 1;
            }
            const char* logPath = argv[++i];
            serverArgs.insert(serverArgs.end(), {"--log-requests", absolute(logPath)});
            requestLogFile.open(logPath, std::ios::out | std::ios::app);
            if (requestLogFile)
                requestLog = &requestLogFile;
            else
                std::cerr << "svlsp: warning: could not open --log-requests path '"
                          << logPath << "'\n";
        } else if (std::strcmp(argv[i], "--build-db") == 0) {
            if (nextIsMissingOrFlag) {
                std::cerr << "svlsp: --build-db requires a <config-path> argument "
                             "immediately after it (put --output after that, not "
                             "before it)\n";
                return 1;
            }
            buildDbConfigPath = argv[++i];
        } else if (std::strcmp(argv[i], "--lint") == 0) {
            if (nextIsMissingOrFlag) {
                std::cerr << "svlsp: --lint requires a <config-path> argument immediately after it\n";
                return 2;
            }
            lintConfigPath = argv[++i];
        } else if (std::strcmp(argv[i], "--fail-on") == 0) {
            const std::string v = nextIsMissingOrFlag ? "" : argv[i + 1];
            if (v != "error" && v != "warning" && v != "info" && v != "hint" && v != "none") {
                std::cerr << "svlsp: --fail-on requires error, warning, info, hint or none\n";
                return 2;
            }
            lintFailOn = v;
            ++i;
        } else if (std::strcmp(argv[i], "--output") == 0) {
            if (nextIsMissingOrFlag) {
                std::cerr << "svlsp: --output requires a <db-path> argument "
                             "immediately after it\n";
                return 1;
            }
            buildDbOutputPath = argv[++i];
        } else if (std::strcmp(argv[i], "--no-doc-comments") == 0) {
            collectDocs = false;
        } else if (std::strcmp(argv[i], "--no-protected-notes") == 0) {
            LibraryDbBuilder::setProtectedNotes(false);
        } else if (std::strcmp(argv[i], "--wait") == 0) {
            waitForLock = true;
        } else if (std::strcmp(argv[i], "--check") == 0) {
            checkOnly = true;
        } else if (std::strcmp(argv[i], "--jobs") == 0) {
            char* end = nullptr;
            const char* value = nextIsMissingOrFlag ? "" : argv[i + 1];
            const long n = std::strtol(value, &end, 10);
            if (nextIsMissingOrFlag || *value == '\0' || *end != '\0' || n < 1) {
                std::cerr << "svlsp: --jobs requires a number >= 1 immediately after it\n";
                return 1;
            }
            buildJobs = static_cast<int>(n);
            ++i;
        } else if (std::strcmp(argv[i], "--in-process-parse") == 0) {
            inProcessParse = true;
            serverArgs.push_back(argv[i]);
        } else if (std::strcmp(argv[i], "--socket") == 0 ||
                   std::strcmp(argv[i], "--daemon") == 0 ||
                   std::strcmp(argv[i], "--socket-path") == 0) {
            const bool relay = std::strcmp(argv[i], "--socket") == 0;
            const bool print = std::strcmp(argv[i], "--socket-path") == 0;
            mode = relay ? Mode::Relay : print ? Mode::SocketPath : Mode::Daemon;
            // An optional value: the next argument, unless it is a flag.
            if (i + 1 < argc && argv[i + 1][0] != '-') {
                if (print) rootDir = argv[++i];
                else socketPath = absolute(argv[++i]);
            }
        } else if (std::strcmp(argv[i], "--root") == 0) {
            if (nextIsMissingOrFlag) {
                std::cerr << "svlsp: --root requires a <dir> argument immediately after it\n";
                return 1;
            }
            rootDir = argv[++i];
        } else if (std::strcmp(argv[i], "--idle-timeout") == 0) {
            const auto d = nextIsMissingOrFlag ? std::nullopt
                                               : unix_socket::parseDuration(argv[i + 1]);
            if (!d) {
                std::cerr << "svlsp: --idle-timeout requires a duration immediately after it "
                             "(45s, 30m, 24h, 2d; 0 = never)\n";
                return 1;
            }
            idleTimeout = *d;
            serverArgs.insert(serverArgs.end(), {argv[i], argv[i + 1]});
            ++i;
        } else if (std::strcmp(argv[i], "--no-preload") == 0) {
            preload = false;
        } else if (std::strcmp(argv[i], "--parse-worker-idle") == 0) {
            char* end = nullptr;
            const char* value = nextIsMissingOrFlag ? "" : argv[i + 1];
            const unsigned long seconds = std::strtoul(value, &end, 10);
            if (nextIsMissingOrFlag || *value == '\0' || *end != '\0') {
                std::cerr << "svlsp: --parse-worker-idle requires a <seconds> number "
                             "immediately after it (0 = recycle right after the compile)\n";
                return 1;
            }
            parseWorkerIdleSeconds = static_cast<unsigned>(seconds);
            serverArgs.insert(serverArgs.end(), {argv[i], argv[i + 1]});
            ++i;
        } else if (std::strcmp(argv[i], "--parse-worker-max-rss") == 0) {
            char* end = nullptr;
            const char* value = nextIsMissingOrFlag ? "" : argv[i + 1];
            const unsigned long mb = std::strtoul(value, &end, 10);
            if (nextIsMissingOrFlag || *value == '\0' || *end != '\0') {
                std::cerr << "svlsp: --parse-worker-max-rss requires a <MB> number "
                             "immediately after it (0 = never recycle)\n";
                return 1;
            }
            parseWorkerMaxRssMb = mb;
            serverArgs.insert(serverArgs.end(), {argv[i], argv[i + 1]});
            ++i;
        }
    }

    if (!lintConfigPath.empty())
        return lintProject(lintConfigPath, buildDbOutputPath, lintFailOn, collectDocs, buildJobs,
                           logStream);

    if (!buildDbConfigPath.empty()) {
        if (buildDbOutputPath.empty()) {
            std::cerr << "svlsp: --build-db requires --output <db-path>\n";
            return 1;
        }
        if (checkOnly) {
            // --check (plan.md §6.34 S7): exit 0 when the DB is up to date, 1
            // when it is stale, 2 when the check itself failed. For CI.
            const auto r = LibraryDbBuilder::check(buildDbConfigPath, buildDbOutputPath,
                                                   SVLSP_GIT_VERSION, collectDocs);
            if (!r.ok) {
                std::cerr << "svlsp: can't check '" << buildDbOutputPath << "': " << r.why << '\n';
                return 2;
            }
            if (r.stale) {
                std::cerr << "svlsp: '" << buildDbOutputPath << "' is stale: " << r.why << '\n';
                return 1;
            }
            std::cerr << "svlsp: '" << buildDbOutputPath << "' is up to date\n";
            return 0;
        }
        return buildDb(buildDbConfigPath, buildDbOutputPath, collectDocs, waitForLock, buildJobs,
                       logStream);
    }

    const std::string root = unix_socket::normalizeRoot(
        rootDir.empty() ? std::filesystem::current_path().string() : rootDir);
    if (mode == Mode::SocketPath) {
        std::cout << unix_socket::defaultPath(root) << '\n';
        return 0;
    }
    if (mode == Mode::Relay)
        return runRelay(RelayOptions{.root       = rootDir.empty() ? "" : root,
                                     .socketPath = socketPath,
                                     .exe        = std::filesystem::read_symlink("/proc/self/exe"),
                                     .serverArgs = serverArgs});

    // A client that goes away mid-write is a write error, not a SIGPIPE.
    std::signal(SIGPIPE, SIG_IGN);
    if (mode == Mode::Daemon) {
        // Before any thread: every thread inherits the mask, and the
        // daemon's signal thread takes them (SocketDaemon::Options).
        SocketDaemon::blockStopSignals();
        if (socketPath.empty()) {
            if (std::string e =
                    unix_socket::ensurePrivateDirectory(unix_socket::defaultDirectory());
                !e.empty()) {
                std::cerr << "svlsp: " << e << '\n';
                return 1;
            }
            socketPath = unix_socket::defaultPath(root);
        }
    }

    // The server parses in a worker process unless told not to; --build-db
    // above parses in-process (a one-shot run, so its memory goes at exit,
    // and every file after the first gets a warm DFA).
    std::unique_ptr<ParseWorker> parseWorker;
    if (!inProcessParse)
        parseWorker = std::make_unique<ParseWorker>(
            ParseWorker::Options{.maxRssMb    = parseWorkerMaxRssMb,
                                 .idleSeconds = parseWorkerIdleSeconds,
                                 .log         = logStream});

    // One editor's session: a fresh server each time (plan.md §6.38); the
    // parse worker, and the project DB on disk, carry over between them.
    auto serve = [&](lsp::io::Stream& io, const std::string& requiredRoot) {
        LanguageServer server(io, logStream, requestLog);
        server.setVersion(SVLSP_GIT_VERSION);
        server.setRequiredRoot(requiredRoot);
        if (parseWorker)
            server.setWalker([w = parseWorker.get()](const std::string& source,
                                                      const std::vector<svfront::SourceLine>& sourceMap,
                                                      bool collectDocs, const std::string& scope) {
                return w->walk(source, sourceMap, collectDocs, scope);
            });
        return server.run();
    };
    if (mode == Mode::Stdio) return serve(lsp::io::standardIO(), "");

    // The daemon. It preloads the project the root's config names into its
    // project DB, through a `--build-db` child (its parse memory goes with
    // it), unless started by a relay: the editor is about to attach and
    // loads the project itself.
    SocketDaemon::Options options;
    options.socketPath    = socketPath;
    options.root          = root;
    options.idleTimeout   = idleTimeout;
    options.handleSignals = true;
    options.log           = &std::cerr;
    if (preload) {
        const std::string config = ProjectRegistry::discoverConfigPath(root);
        if (!config.empty()) {
            try {
                const ProjectConfig c = ProjectRegistry::parseConfig(config);
                const std::string db = c.database.empty()
                                           ? ProjectRegistry::defaultDatabasePath(config)
                                           : c.database;
                if (!db.empty() && db != ":memory:")
                    options.preload = {std::filesystem::read_symlink("/proc/self/exe").string(),
                                       "--build-db", config, "--output", db};
            } catch (const std::exception& e) {
                std::cerr << "svlsp: no preload: " << e.what() << '\n';
            }
        }
    }
    SocketDaemon daemon{std::move(options),
                        [&](lsp::io::Stream& io, const unix_socket::Peer&) { serve(io, root); }};
    return daemon.run();
}
