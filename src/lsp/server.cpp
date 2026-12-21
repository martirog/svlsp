#include "server.h"
#include "lsp/unix_socket.h"
#include "lsp/symbol_resolution.h"
#include "lsp/symbol_utils.h"
#include "lsp/library_db_builder.h"
#include "lsp/load_order.h"
#include "db/project_compiler.h"
#include "db/library_check.h"
#include <svfront/file_utils.h>
#include <svfront/path_names.h>
#include <svfront/sv_preprocessor.h>
#include "lint/lint_filter.h"
#include "lint/lint_runner.h"
#include <unordered_map>
#include <algorithm>
#include <filesystem>
#include <future>
#include <thread>
#include <iomanip>
#include <chrono>
#include <iostream>
#include <optional>
#include <sstream>
#include <lsp/messages.h>
#include <lsp/process.h>
#include <lsp/uri.h>

namespace {

// A client's file URI as the server names the file: its canonical path
// (plan.md §6.40 D6). The client's own name is recorded, and every URI
// sent back maps to it (clientUri, DiagnosticsPublisher).
void toInternal(lsp::DocumentUri& uri)
{
    if (uri.scheme() != "file") return;
    const std::string path{uri.path()};
    if (path.empty()) return;
    uri = pathToUri(svfront::pathnames::fromClient(path));
}

} // namespace

LanguageServer::LanguageServer(lsp::io::Stream& io, std::ostream* logStream,
                               std::ostream* requestLog)
    : m_db{":memory:"}
    , m_symbolDb{m_db}
    , m_compiler{m_symbolDb, logStream}
    , m_projects{m_compiler, m_symbolDb}
    , m_connection{io}
    , m_messageHandler{m_connection}
    , m_diagnostics{m_messageHandler}
    , m_requestLog{requestLog}
    , m_queue{[this](const CompileQueue::Job& job) { runJob(job); }}
    , m_debouncer{[this](const std::string& uriStr) {
          const lsp::DocumentUri uri{lsp::Uri::parse(uriStr)};
          enqueueCompile(std::string{uri.path()}, CompileQueue::kOpenDocument);
      }}
    , m_refreshDebouncer{[this](const std::string&) { refreshAll(false); },
                         std::chrono::milliseconds{500}}
    , m_viewRefreshDebouncer{[this](const std::string&) { requestViewRefresh(); },
                             std::chrono::milliseconds{200}}
{
    m_db.initSchema();
    m_compiler.setCalleeResolver(resolveCallees);
    m_compiler.setTypeChecker(checkTypeRefs);
    // A newly discovered project loads in the background (plan.md §6.34 S4),
    // into its DB file (S3): the one it names, else one in the XDG cache
    // (S3b); "database": ":memory:" keeps it in memory.
    m_projects.deferLoading([this](const std::string& configPath) {
        if (const ProjectConfig* c = m_projects.mutableConfig(configPath)) {
            const std::string db = c->database.empty()
                                       ? ProjectRegistry::defaultDatabasePath(configPath)
                                       : c->database;
            if (!db.empty() && db != ":memory:") openProjectDb(db);
        }
        m_queue.push({.kind = CompileQueue::Job::Kind::LoadProject, .key = configPath},
                     CompileQueue::kProjectSetup);
    });
    registerHandlers();
}

std::string LanguageServer::initializeRoot(const lsp::InitializeParams& params)
{
    if (!params.rootUri.isNull()) {
        std::string path{params.rootUri->path()};
        if (!path.empty()) return path;
    }
    if (params.rootPath && !params.rootPath->isNull() && !params.rootPath->value().empty())
        return params.rootPath->value();
    if (params.workspaceFolders && !params.workspaceFolders->isNull() &&
        !params.workspaceFolders->value().empty())
        return std::string{params.workspaceFolders->value().front().uri.path()};
    return "";
}

int LanguageServer::run()
{
    try {
        while (m_state.isRunning())
            m_messageHandler.processIncomingMessages();
    } catch (const lsp::io::Error& e) {
        // The client went away without `exit` (or a daemon's session was
        // cut by its stop): an end, not a fault of the server.
        std::cerr << "svlsp: connection closed: " << e.what() << '\n';
        return 1;
    } catch (const lsp::ConnectionError& e) {
        std::cerr << "svlsp: connection closed: " << e.what() << '\n';
        return 1;
    } catch (const std::exception& e) {
        std::cerr << "svlsp: fatal error: " << e.what() << '\n';
        return 1;
    }
    return 0;
}

lsp::Array<lsp::Diagnostic> LanguageServer::toDiagnostics(const std::vector<svfront::ParseError>& errs)
{
    lsp::Array<lsp::Diagnostic> diags;
    for (const auto& err : errs)
        diags.push_back(DiagnosticsPublisher::buildDiagnostic(err));
    return diags;
}

lsp::Array<lsp::Diagnostic> LanguageServer::storedDiagnostics(const std::string& path,
                                                           bool holdBack)
{
    std::vector<FilterRow> rows;
    for (auto& r : m_symbolDb.diagnosticsForFile(path)) {
        if (holdBack && (r.source == "reference" || r.source == "call" || r.source == "import" ||
                         r.source == "library" || r.source == "bind"))
            continue;
        rows.push_back({{r.line, r.col, std::move(r.message), {}, r.severity, r.endCol},
                        std::move(r.source), std::move(r.subject)});
    }
    if (rows.empty()) return {};
    // Overrides and suppression comments (plan.md §6.50 S4), at publish.
    const auto set = lintSetFor(path);
    const auto text = currentTextFor(path);
    if (lintFilterApplies(set.get(), text ? &*text : nullptr))
        return toDiagnostics(filterDiagnostics(set.get(), path, text ? &*text : nullptr,
                                               std::move(rows)));
    std::vector<svfront::ParseError> errs;
    for (auto& r : rows) {
        r.diag.code = diagnosticId(r.source, r.subject);
        errs.push_back(std::move(r.diag));
    }
    return toDiagnostics(errs);
}

std::vector<std::pair<lsp::DocumentUri, lsp::Array<lsp::Diagnostic>>>
LanguageServer::collectIncludedDiagnostics(const std::vector<std::string>& paths, bool holdBack)
{
    std::vector<std::pair<lsp::DocumentUri, lsp::Array<lsp::Diagnostic>>> result;
    for (const auto& incPath : paths)
        result.emplace_back(pathToUri(incPath), storedDiagnostics(incPath, holdBack));
    return result;
}

std::optional<LanguageServer::CompileOutcome> LanguageServer::compileCurrent(
    const lsp::DocumentUri& uri, bool openOnly, bool forceRecompile, const char* what,
    const std::string& project)
{
    std::lock_guard serial{m_compileMutex};
    const std::string path{uri.path()};
    const auto start = TimedLock::Clock::now();
    TimedLock::Clock::time_point acquired;
    CompileOutcome out;
    std::optional<CompilationController::Prepared> job;
    // A unit of a project being loaded: its declarations before the compile
    // (ProjectRefresher::unitCompiled).
    auto loadOf = [&]() -> ProjectLoad* {
        for (auto& [configPath, load] : m_loads)
            if (load.pending.count(path)) return &load;
        return nullptr;
    };
    std::vector<SymbolDatabase::Declaration> declarationsBefore;
    {
        std::lock_guard lock{m_dataMutex};
        acquired = TimedLock::Clock::now();
        std::optional<std::string> text;
        if (auto doc = m_store.find(uri)) {
            out.version = doc->version;
            text        = std::move(doc->text);
        } else if (!openOnly) {
            text = svfront::readFile(path);
        }
        if (!text) return std::nullopt;
        if (loadOf()) declarationsBefore = m_symbolDb.declarationsOfUnit(path);
        const ProjectConfig* config =
            project.empty() ? m_projects.configFor(path) : m_projects.mutableConfig(project);
        job = m_compiler.prepare(path, *text, config, forceRecompile);
    }

    // The parse runs without the data mutex: requests are answered from the
    // previous compile's state meanwhile, and didChange updates the store.
    std::optional<CompilationController::Parsed> parsed;
    if (!job->cached) parsed = m_compiler.parse(std::move(*job));

    TimedLock lock{m_dataMutex, m_requestLog, what, m_requestLog ? path : std::string{}};
    lock.reportSince(start, acquired);
    std::vector<std::string> includedFiles, refreshedFiles;
    auto primary = job->cached ? *job->cached
                               : m_compiler.commit(std::move(*parsed), &includedFiles,
                                                   &refreshedFiles,
                                                   /*deferRefresh=*/loadOf() != nullptr);
    if (!job->cached) ++m_commitGeneration;
    out.committed = !job->cached;
    // The files after this one that read a macro whose meaning this commit
    // changed (plan.md §6.43): queued like a save's includers, but not
    // forced -- each recompiles only when what it read changed.
    for (const auto& dep : m_compiler.takeMacroDependents())
        if (dep != path) enqueueCompile(dep, CompileQueue::kRest, /*force=*/false,
                                        /*openOnly=*/false);
    if (ProjectLoad* load = loadOf()) {
        ProjectRefresher::unitCompiled(load->progress, load->plan, path, declarationsBefore,
                                       m_symbolDb);
        load->pending.erase(path);
        const size_t done = load->total - load->pending.size();
        if (!load->progressToken.empty() && load->total > 0)
            reportProgress(load->progressToken,
                           std::to_string(done) + "/" + std::to_string(load->total) + " units",
                           static_cast<unsigned>(100 * done / load->total));
    }
    // While a project indexes, what depends on other units is held back
    // (plan.md §6.34 S4): it is published once the load ends.
    const bool holdBack = indexing();
    // From the stored rows when a rules file or a suppression comment may
    // change them (plan.md §6.50 S4), and to keep the lint rows of the text
    // before until this text's lint job replaces them: without them each
    // edit would blink them off.
    bool fromStored = holdBack || lintSetFor(path, project) != nullptr;
    if (!fromStored && !primary.empty())
        if (const auto text = currentTextFor(path))
            fromStored = text->find("svlsp-") != std::string::npos;
    out.diags = fromStored ? storedDiagnostics(path, holdBack) : toDiagnostics(primary);
    // Files whose declared-type warnings this compile cleared (plan.md
    // §6.21 step 3) are republished with the included ones.
    includedFiles.insert(includedFiles.end(), refreshedFiles.begin(), refreshedFiles.end());
    out.includedDiags = collectIncludedDiagnostics(includedFiles, holdBack);
    return out;
}

void LanguageServer::publish(const lsp::DocumentUri& uri, CompileOutcome&& out)
{
    {
        std::lock_guard l{m_publishMutex};
        m_published.insert(std::string{uri.path()});
        for (const auto& [incUri, incDiags] : out.includedDiags)
            m_published.insert(std::string{incUri.path()});
    }
    m_diagnostics.publish(uri, out.version, out.diags);
    for (auto& [incUri, incDiags] : out.includedDiags)
        m_diagnostics.publish(incUri, std::nullopt, std::move(incDiags));
}

void LanguageServer::enqueueCompile(const std::string& path, int rank, bool force, bool openOnly,
                                    bool publishAll)
{
    m_queue.push({.kind = CompileQueue::Job::Kind::Unit, .key = path, .force = force,
                  .openOnly = openOnly, .publishAll = publishAll},
                 rank);
}

LanguageServer::Request::Request(LanguageServer& server, const char* what, std::string where)
    : m_reader{server.m_readerReady.load()}
    , m_lock{m_reader ? server.m_readMutex : server.m_dataMutex, server.m_requestLog, what,
             std::move(where)}
    , m_db{m_reader ? &server.m_readDb : &server.m_symbolDb}
{
    if (!m_reader) return;
    server.syncReader();
    try {
        m_db->database().execute("BEGIN");
    } catch (const std::exception&) {
    }
}

LanguageServer::Request::~Request()
{
    if (!m_reader) return;
    try {
        m_db->database().execute("COMMIT");
    } catch (const std::exception&) {
    }
}

void LanguageServer::awaitCompile(const std::string& path, bool afterSave)
{
    std::lock_guard l{m_awaitMutex};
    // A didOpen's wait still pending stays a full one.
    const auto [it, inserted] = m_awaiting.emplace(path, afterSave);
    if (!inserted) it->second = it->second && afterSave;
}

void LanguageServer::compiled(const std::string& path)
{
    {
        std::lock_guard l{m_awaitMutex};
        if (!m_awaiting.erase(path)) return;
    }
    m_awaitCv.notify_all();
}

bool LanguageServer::waitForDocument(const lsp::DocumentUri& uri)
{
    using Clock = std::chrono::steady_clock;
    const std::string path{uri.path()};
    const auto start = Clock::now();
    const auto timeout = std::chrono::milliseconds{m_state.saveWaitTimeoutMs()};
    bool inTime = true;
    {
        std::unique_lock l{m_awaitMutex};
        auto done = [&] { return !m_awaiting.count(path) || m_dbWaiting.load(); };
        auto afterSave = [&] {
            const auto it = m_awaiting.find(path);
            return it != m_awaiting.end() && it->second;
        };
        // A save's wait ends at the timeout, unless a didOpen's joins it.
        while (!done()) {
            if (!afterSave()) {
                m_awaitCv.wait(l);
                continue;
            }
            if (m_awaitCv.wait_until(l, start + timeout) == std::cv_status::timeout &&
                !done() && afterSave()) {
                inTime = false;
                break;
            }
        }
    }
    if (m_requestLog) {
        const double ms = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
        std::ostringstream line;
        line << std::fixed;
        line.precision(3);
        line << "[request] compile-wait " << path << ' ' << ms << " ms"
             << (inTime ? "\n" : " (timed out: answered from the previous compile)\n");
        logRequestLine(m_requestLog, line.str());
    }
    return inTime;
}

bool LanguageServer::awaiting(const lsp::DocumentUri& uri)
{
    std::lock_guard l{m_awaitMutex};
    return m_awaiting.count(std::string{uri.path()}) > 0 && !m_dbWaiting.load();
}

void LanguageServer::syncReader()
{
    const uint64_t generation = m_commitGeneration.load();
    if (generation == m_readGeneration) return;
    std::vector<std::string> attached, reattach;
    {
        std::lock_guard l{m_readSyncMutex};
        attached = m_readerAttached;
        reattach.swap(m_readerReattach);
    }
    try {
        m_readDb.attachLibraryDbs(attached);
        for (const auto& db : reattach) m_readDb.reattachLibraryDb(db);
    } catch (const std::exception& e) {
        std::cerr << "svlsp: reader: " << e.what() << '\n';
    }
    m_readDb.clearCaches();
    m_readGeneration = generation;
}

void LanguageServer::noteAttached(const std::vector<std::string>& libraryDbs,
                                  const std::vector<std::string>& reattach)
{
    {
        std::lock_guard l{m_readSyncMutex};
        for (const auto& db : reattach) m_readerReattach.push_back(db);
        for (const auto& db : libraryDbs)
            if (std::find(m_readerAttached.begin(), m_readerAttached.end(), db) ==
                m_readerAttached.end())
                m_readerAttached.push_back(db);
    }
    ++m_commitGeneration;
}

void LanguageServer::openProjectDb(const std::string& path)
{
    if (m_dbMode != DbMode::Memory) {
        if (path != m_dbPath)
            std::cerr << "svlsp: already using the DB '" << m_dbPath << "'; '" << path
                      << "' is not opened (one DB per server)\n";
        return;
    }
    if (!m_symbolDb.allFilePaths().empty()) {
        std::cerr << "svlsp: files were compiled into memory already; the DB '" << path
                  << "' is not opened\n";
        return;
    }
    try {
        if (const auto parent = std::filesystem::path(path).parent_path(); !parent.empty())
            std::filesystem::create_directories(parent);
        m_dbPath = path;
        if (m_dbLock.acquire(path, "server")) {
            becomeWriter();
            return;
        }
        int pid = 0;
        if (DbLock::holder(path, &pid) == DbLock::Holder::Builder) {
            // A --build-db is writing it: serve what it has committed so far,
            // and take over once it is done.
            if (std::filesystem::exists(path)) {
                m_db.reopen(path, /*readOnly=*/true);
                m_symbolDb.connectionChanged();
            }
            m_dbMode = DbMode::Waiting;
            m_dbWaiting = true;
            m_awaitCv.notify_all();
            std::cerr << "svlsp: svlsp --build-db (pid " << pid << ") is writing '" << path
                      << "'; serving from it until it is done\n";
            return;
        }
        // Another server writes it (D2): a copy in memory, never written.
        m_db.copyFrom(path);
        m_db.initSchema();
        checkDbVersion();
        m_symbolDb.connectionChanged();
        m_dbMode = DbMode::Copy;
        std::cerr << "svlsp: svlsp pid " << pid << " writes '" << path
                  << "'; working on a copy in memory\n";
    } catch (const std::exception& e) {
        std::cerr << "svlsp: can't use the DB '" << path << "': " << e.what()
                  << "; working in memory\n";
        m_dbLock.release();
        m_db.reopen(":memory:");
        m_db.initSchema();
        m_symbolDb.connectionChanged();
        m_dbMode = DbMode::Memory;
    }
}

void LanguageServer::becomeWriter()
{
    m_db.reopen(m_dbPath);
    m_db.useWal();
    m_db.initSchema();
    checkDbVersion();
    m_symbolDb.connectionChanged();
    m_dbMode = DbMode::Writer;
    m_dbWaiting = false;
    // The reader (plan.md §6.34 S5). Requests start using it at their next
    // one; until then they use the writer under m_dataMutex, as here.
    if (!m_readerReady) {
        try {
            m_readConn.reopen(m_dbPath, /*readOnly=*/true);
            m_readDb.connectionChanged();
            {
                std::lock_guard l{m_readSyncMutex};
                m_readerAttached.clear();
            }
            ++m_commitGeneration;
            m_readerReady = true;
        } catch (const std::exception& e) {
            std::cerr << "svlsp: no reader connection on '" << m_dbPath << "': " << e.what()
                      << '\n';
        }
    }
}

void LanguageServer::checkDbVersion()
{
    if (m_buildVersion.empty() || m_symbolDb.builtByVersion() == m_buildVersion) return;
    m_symbolDb.resetAllFiles();
    m_symbolDb.setBuiltByVersion(m_buildVersion);
}

void LanguageServer::waitForWriter()
{
    std::string path;
    {
        std::lock_guard lock{m_dataMutex};
        if (m_dbMode != DbMode::Waiting) return;
        path = m_dbPath;
    }
    m_dbLock.acquire(path, "server", /*wait=*/true);
    std::lock_guard lock{m_dataMutex};
    try {
        becomeWriter();
    } catch (const std::exception& e) {
        std::cerr << "svlsp: can't open the DB '" << path << "': " << e.what() << '\n';
    }
}

void LanguageServer::runJob(const CompileQueue::Job& job)
{
    waitForWriter();
    switch (job.kind) {
    case CompileQueue::Job::Kind::Unit:          compileUnit(job); break;
    case CompileQueue::Job::Kind::LoadProject:   loadProject(job.key); break;
    case CompileQueue::Job::Kind::FinishProject: finishProject(job.key); break;
    case CompileQueue::Job::Kind::Refresh:       refreshProject(job.key, job.force); break;
    case CompileQueue::Job::Kind::Lint:          lintUnit(job); break;
    }
}

void LanguageServer::compileUnit(const CompileQueue::Job& job)
{
    const lsp::DocumentUri uri = pathToUri(job.key);
    std::optional<CompileOutcome> out;
    try {
        out = compileCurrent(uri, job.openOnly, job.force, job.force ? "recompile" : "compile",
                             job.project);
    } catch (...) {
        compiled(job.key);
        throw;
    }
    compiled(job.key);
    if (!out) return;
    if (out->committed) {
        std::lock_guard lock{m_dataMutex};
        if (lintRulesFor(job.key, job.project)) {
            const std::string project =
                job.project.empty() ? m_projects.configPathFor(job.key) : job.project;
            queueLint(job.key, project, /*force=*/true);
        }
    }
    if (!job.publishAll) {
        // A load's unit: only what is open or was published before.
        bool open = false;
        {
            std::lock_guard lock{m_dataMutex};
            open = m_store.contains(uri);
            std::lock_guard l{m_publishMutex};
            auto& inc = out->includedDiags;
            inc.erase(std::remove_if(inc.begin(), inc.end(),
                                     [&](const auto& d) {
                                         return !m_store.contains(d.first) &&
                                                !m_published.count(std::string{d.first.path()});
                                     }),
                      inc.end());
            open = open || m_published.count(job.key);
        }
        if (!open) {
            for (auto& [incUri, incDiags] : out->includedDiags)
                m_diagnostics.publish(incUri, std::nullopt, std::move(incDiags));
            return;
        }
    }
    const bool committed = out->committed;
    publish(uri, std::move(*out));
    // Another open document's tokens, hints and lenses may read this
    // file's declarations (plan.md §6.76 S4); a load asks once, at its end.
    if (committed && !m_indexing) m_viewRefreshDebouncer.schedule("view");
}

std::string LanguageServer::requestKey(const lsp::MessageId& id)
{
    if (const auto* i = std::get_if<lsp::json::Integer>(&id)) return "i" + std::to_string(*i);
    if (const auto* t = std::get_if<lsp::json::String>(&id)) return "s" + *t;
    return "null";
}

void LanguageServer::endCancellable(const std::string& key)
{
    std::lock_guard lock{m_cancelMutex};
    m_inFlight.erase(key);
}

void LanguageServer::cancelRequest(const std::string& key)
{
    std::lock_guard lock{m_cancelMutex};
    if (const auto it = m_inFlight.find(key); it != m_inFlight.end()) it->second->store(true);
}

void LanguageServer::requestViewRefresh()
{
    const auto ignore = [](auto&&) {};
    const auto ignoreError = [](const lsp::ResponseError&) {};
    if (m_state.semanticTokensRefreshSupported())
        m_messageHandler.sendRequest<lsp::requests::Workspace_SemanticTokens_Refresh>(ignore, ignoreError);
    if (m_state.inlayHintRefreshSupported())
        m_messageHandler.sendRequest<lsp::requests::Workspace_InlayHint_Refresh>(ignore, ignoreError);
    if (m_state.codeLensRefreshSupported())
        m_messageHandler.sendRequest<lsp::requests::Workspace_CodeLens_Refresh>(ignore, ignoreError);
}

void LanguageServer::refreshAll(bool rehash)
{
    std::vector<std::string> configs;
    {
        std::lock_guard lock{m_dataMutex};
        configs = m_projects.configPaths();
    }
    for (const auto& c : configs)
        m_queue.push({.kind = CompileQueue::Job::Kind::Refresh, .key = c, .force = rehash},
                     CompileQueue::kProjectSetup);
}

void LanguageServer::refreshProject(const std::string& configPath, bool rehash)
{
    {
        std::lock_guard lock{m_dataMutex};
        if (m_loads.count(configPath)) {
            // Its load (or last refresh) is still running: after it.
            m_queue.push({.kind = CompileQueue::Job::Kind::Refresh, .key = configPath,
                          .force = rehash},
                         CompileQueue::kAfterLoad);
            return;
        }
    }
    // The config may have changed too (a checkout): reread it.
    ProjectConfig fresh;
    try {
        fresh = ProjectRegistry::parseConfig(configPath);
    } catch (const std::exception& e) {
        std::cerr << "svlsp: can't reread '" << configPath << "': " << e.what() << '\n';
        return;
    }
    {
        std::lock_guard lock{m_dataMutex};
        ProjectConfig* c = m_projects.mutableConfig(configPath);
        if (!c) return;
        *c = std::move(fresh);
    }
    loadProject(configPath, rehash);
}

void LanguageServer::loadProject(const std::string& configPath, bool rehash)
{
    ProjectConfig config;
    {
        std::lock_guard lock{m_dataMutex};
        const ProjectConfig* c = m_projects.mutableConfig(configPath);
        if (!c) return;
        config = *c;
    }
    const std::string token = beginProgress("svlsp: indexing", "preparing");

    // Library DBs still to build, without the data mutex: requests are
    // answered meanwhile (their symbols are missing until this is done).
    // A cache svlsp owns that went stale is rebuilt here; someone else's
    // archive is only reported, once (plan.md §6.34 S7).
    std::vector<std::string> rebuilt;
    try {
        LibraryDbBuilder::resolveLibraryDbSources(config, nullptr, "", m_compiler.walker(),
                                                  &rebuilt);
    } catch (const std::exception& e) {
        std::cerr << "svlsp: " << e.what() << '\n';
    }
    // What each library DB holds, or why it can't be used (plan.md §6.40
    // D1), once per DB a server session: a wrong path used to attach an
    // empty file in silence.
    for (const auto& lib : config.libraryDbs) {
        if (!m_libraryReported.insert(lib).second) continue;
        const LibraryDbInfo info = inspectLibraryDb(lib);
        const auto problems = libraryDbProblems(info);
        for (const auto& problem : problems) {
            const std::string msg = "svlsp: library DB " + lib + " (listed in " + configPath +
                                    ") " + problem;
            std::cerr << msg << '\n';
            m_messageHandler.sendNotification<lsp::notifications::Window_ShowMessage>(
                lsp::ShowMessageParams{.type = lsp::MessageType::Warning, .message = msg});
        }
        // An older DB still works: a note in the log, no popup (plan.md
        // §6.45 S5).
        for (const auto& note : libraryDbNotes(info)) {
            const std::string msg = "svlsp: library DB " + lib + " (listed in " + configPath +
                                    ") " + note;
            std::cerr << msg << '\n';
            m_messageHandler.sendNotification<lsp::notifications::Window_LogMessage>(
                lsp::LogMessageParams{.type = lsp::MessageType::Info, .message = msg});
        }
        if (info.exists && info.error.empty()) {
            const std::string msg = "svlsp: attached library DB " + lib + " (" +
                                    libraryDbSummary(info) + ") for " + configPath;
            std::cerr << msg << '\n';
            m_messageHandler.sendNotification<lsp::notifications::Window_LogMessage>(
                lsp::LogMessageParams{.type = lsp::MessageType::Info, .message = msg});
        }
    }
    {
        std::set<std::string> owned;
        for (const auto& src : config.libraryDbSources) owned.insert(src.cachePath);
        for (const auto& lib : config.libraryDbs) {
            if (owned.count(lib) || m_staleWarned.count(lib)) continue;
            const LibraryStatus status = checkLibraryDb(lib);
            if (!status.stale()) continue;
            m_staleWarned.insert(lib);
            const std::string msg = "svlsp: " + lib + " is stale: " + status.describe() +
                                    " (rebuild it with svlsp --build-db)";
            std::cerr << msg << '\n';
            m_messageHandler.sendNotification<lsp::notifications::Window_ShowMessage>(
                lsp::ShowMessageParams{.type = lsp::MessageType::Warning, .message = msg});
        }
    }

    const std::string key = svfront::pathnames::canonical(configPath);
    std::vector<std::string> units, force, includeDirs, preincludes;
    std::vector<std::pair<std::string, std::string>> openTexts; // path, text
    std::set<std::string> knownIncluders; // units the DB says include an open document
    {
        std::lock_guard lock{m_dataMutex};
        ProjectConfig* c = m_projects.mutableConfig(configPath);
        if (!c) return;
        *c = std::move(config);
        ProjectCompiler::attachLibraries(*c, m_symbolDb);
        for (const auto& lib : rebuilt) m_symbolDb.reattachLibraryDb(lib);
        noteAttached(c->libraryDbs, rebuilt);
        ProjectLoad load;
        load.plan = ProjectRefresher::plan(key, *c, m_compiler, m_symbolDb, rehash);
        load.plan.svlspVersion = m_buildVersion;
        load.progress = ProjectRefresher::begin(load.plan, m_symbolDb);
        ++m_commitGeneration;
        load.pending.insert(load.plan.compile.begin(), load.plan.compile.end());
        load.total = load.pending.size();
        load.progressToken = token;
        units = load.plan.compile;
        force = load.plan.force;
        m_loads[configPath] = std::move(load);
        m_indexing = true;
        for (const auto& uri : m_store.uris())
            if (auto doc = m_store.find(uri)) {
                openTexts.emplace_back(std::string{uri.path()}, std::move(doc->text));
                for (auto& inc : m_symbolDb.includersOf(openTexts.back().first))
                    knownIncluders.insert(std::move(inc));
            }
        includeDirs = c->includeDirs;
        preincludes = c->preincludes;
    }
    // Where each pre-include is read from, or that it can't be found
    // (plan.md §6.40 D8), once per config and header a session -- with
    // the include dirs the library DBs added.
    for (const auto& h : preincludes) {
        if (!m_libraryReported.insert("preinclude\n" + configPath + "\n" + h).second) continue;
        const std::string found = locatePreinclude(h, includeDirs);
        if (found.empty()) {
            const std::string msg = "svlsp: pre-include " + h + " (listed in " + configPath +
                                    ") is not in any include dir";
            std::cerr << msg << '\n';
            m_messageHandler.sendNotification<lsp::notifications::Window_ShowMessage>(
                lsp::ShowMessageParams{.type = lsp::MessageType::Warning, .message = msg});
        } else {
            const std::string msg = "svlsp: pre-include " + found + " read before every unit of " +
                                    configPath;
            std::cerr << msg << '\n';
            m_messageHandler.sendNotification<lsp::notifications::Window_LogMessage>(
                lsp::LogMessageParams{.type = lsp::MessageType::Info, .message = msg});
        }
    }

    // The order (plan.md §6.34 S4), from a text pre-scan: the units that
    // `include an open document, then open documents (already queued), the
    // units declaring what open documents name, then the rest in config
    // order.
    // A unit includes an open document when the DB says so, or when the
    // document is in the closure of its `include's (resolved as the
    // preprocessor would, each file scanned once).
    std::set<std::string> openPaths, referenced;
    for (const auto& [path, text] : openTexts) {
        openPaths.insert(path);
        for (auto& r : scanSource(text).references) referenced.insert(std::move(r));
    }
    std::unordered_map<std::string, SourceScan> scans;
    auto scanOf = [&](const std::string& file) -> const SourceScan& {
        auto it = scans.find(file);
        if (it == scans.end()) {
            const auto text = svfront::readFile(file);
            it = scans.emplace(file, text ? scanSource(*text) : SourceScan{}).first;
        }
        return it->second;
    };
    auto includesOpenDocument = [&](const std::string& unit) {
        if (knownIncluders.count(unit)) return true;
        std::set<std::string> seen{unit};
        std::vector<std::string> todo{unit};
        while (!todo.empty()) {
            const std::string file = std::move(todo.back());
            todo.pop_back();
            for (const auto& name : scanOf(file).includes) {
                const std::string resolved = svfront::resolveInclude(name, file, includeDirs);
                if (resolved.empty() || !seen.insert(resolved).second) continue;
                if (openPaths.count(resolved)) return true;
                todo.push_back(resolved);
            }
        }
        return false;
    };
    for (const auto& unit : units) {
        int rank = CompileQueue::kRest;
        if (!openTexts.empty()) {
            const SourceScan& scan = scanOf(unit);
            const bool includesOpen = includesOpenDocument(unit);
            const bool declaresNamed =
                std::any_of(scan.declares.begin(), scan.declares.end(),
                            [&](const std::string& n) { return referenced.count(n) > 0; });
            rank = includesOpen ? CompileQueue::kOpenUnit
                 : declaresNamed ? CompileQueue::kDeclarers
                                 : CompileQueue::kRest;
        }
        m_queue.push({.kind = CompileQueue::Job::Kind::Unit, .key = unit,
                      .force = std::find(force.begin(), force.end(), unit) != force.end(),
                      .openOnly = false, .publishAll = false, .project = configPath},
                     rank);
    }
    m_queue.push({.kind = CompileQueue::Job::Kind::FinishProject, .key = configPath},
                 CompileQueue::kProjectFinish);
}

void LanguageServer::finishProject(const std::string& configPath)
{
    std::vector<std::tuple<lsp::DocumentUri, std::optional<int>, lsp::Array<lsp::Diagnostic>>>
        toPublish;
    std::string token;
    size_t units = 0;
    std::vector<std::pair<lsp::DocumentUri, lsp::Array<lsp::Diagnostic>>> rulesDiags;
    {
        std::lock_guard lock{m_dataMutex};
        const auto it = m_loads.find(configPath);
        if (it == m_loads.end()) return;
        ProjectLoad load = std::move(it->second);
        const ProjectConfig* c = m_projects.mutableConfig(configPath);
        const auto result = c ? ProjectRefresher::finish(std::move(load.progress), load.plan, *c,
                                                         m_compiler, m_symbolDb)
                              : ProjectRefresher::Result{};
        m_loads.erase(it);
        m_indexing = !m_loads.empty();
        ++m_commitGeneration;
        token = load.progressToken;
        units = load.total;

        // What was held back, and what the refresh changed: every open
        // document, and the changed files published before.
        const bool holdBack = indexing();
        std::set<std::string> paths, lintCleared;
        // The rules may have changed with the config or on their own
        // (plan.md §6.50): reread, and lint what they now say.
        reloadLintRules(configPath, rulesDiags, lintCleared);
        for (const auto& uri : m_store.uris()) paths.insert(std::string{uri.path()});
        {
            std::lock_guard l{m_publishMutex};
            for (const auto& p : result.changedDiagnostics)
                if (m_published.count(p)) paths.insert(p);
            for (const auto& p : lintCleared)
                if (m_published.count(p)) paths.insert(p);
        }
        for (const auto& p : paths) {
            const lsp::DocumentUri uri = pathToUri(p);
            std::optional<int> version;
            if (auto doc = m_store.find(uri)) version = doc->version;
            toPublish.emplace_back(uri, version, storedDiagnostics(p, holdBack));
        }
    }
    for (auto& [uri, version, diags] : toPublish) {
        {
            std::lock_guard l{m_publishMutex};
            m_published.insert(std::string{uri.path()});
        }
        m_diagnostics.publish(uri, version, std::move(diags));
    }
    for (auto& [uri, diags] : rulesDiags) m_diagnostics.publish(uri, std::nullopt, std::move(diags));
    endProgress(token, std::to_string(units) + " units");
    m_viewRefreshDebouncer.schedule("view");
}

std::shared_ptr<const LintRuleSet> LanguageServer::lintSetFor(const std::string& path,
                                                              const std::string& project)
{
    if (m_lintRules.empty()) return nullptr;
    const std::string config = project.empty() ? m_projects.configPathFor(path) : project;
    const auto it = m_lintRules.find(config);
    return it == m_lintRules.end() ? nullptr : it->second;
}

std::shared_ptr<const LintRuleSet> LanguageServer::lintRulesFor(const std::string& path,
                                                                const std::string& project)
{
    if (m_lintRules.empty()) return nullptr;
    const std::string config = project.empty() ? m_projects.configPathFor(path) : project;
    const auto it = m_lintRules.find(config);
    if (it == m_lintRules.end() || !it->second || it->second->rules.empty()) return nullptr;
    return it->second;
}

void LanguageServer::reloadLintRules(
    const std::string& configPath,
    std::vector<std::pair<lsp::DocumentUri, lsp::Array<lsp::Diagnostic>>>& rulesDiags,
    std::set<std::string>& cleared)
{
    namespace fs = std::filesystem;
    const ProjectConfig* c = m_projects.mutableConfig(configPath);
    const std::string rulesPath = c ? lintRulesPathFor(configPath, c->lintRules) : "";
    std::shared_ptr<const LintRuleSet> fresh;
    if (!rulesPath.empty())
        if (auto set = loadLintRules(rulesPath, fs::path(configPath).parent_path().string()))
            fresh = std::make_shared<const LintRuleSet>(std::move(*set));
    const bool had = lintRulesFor("", configPath) != nullptr;
    const bool has = fresh && !fresh->rules.empty();
    const auto before = lintSetFor("", configPath);
    const bool changed = (before ? before->hash : 0) != (fresh ? fresh->hash : 0) ||
                         (before == nullptr) != (fresh == nullptr);
    if (fresh) m_lintRules[configPath] = fresh;
    else m_lintRules.erase(configPath);

    const std::string key = svfront::pathnames::canonical(configPath);
    std::vector<std::string> units;
    for (auto& [unit, origin] : m_symbolDb.projectUnits(key)) units.push_back(unit);
    if (changed) {
        // What is published may change (overrides): republish the files.
        std::set<std::string> files(units.begin(), units.end());
        for (const auto& u : units)
            for (auto& f : m_symbolDb.includedFilesOf(u)) files.insert(std::move(f));
        if (had && !has) {
            // The rules went: so do their rows.
            const std::vector<std::string> list(files.begin(), files.end());
            m_symbolDb.clearDiagnostics("lint", list);
            m_symbolDb.clearLintState();
        }
        cleared.insert(files.begin(), files.end());
    }

    // What of the rules file didn't load, on the rules file.
    auto old = m_lintProblemsPublished.find(configPath);
    if (old != m_lintProblemsPublished.end() && (!fresh || old->second != rulesPath ||
                                                 fresh->problems.empty())) {
        rulesDiags.emplace_back(pathToUri(old->second), lsp::Array<lsp::Diagnostic>{});
        m_lintProblemsPublished.erase(old);
    }
    if (fresh && !fresh->problems.empty()) {
        std::vector<svfront::ParseError> errs;
        for (const auto& [line, msg] : fresh->problems) {
            svfront::ParseError e{line, 0, "lint rules: " + msg};
            e.severity = 1;
            errs.push_back(std::move(e));
        }
        rulesDiags.emplace_back(pathToUri(rulesPath), toDiagnostics(errs));
        m_lintProblemsPublished[configPath] = rulesPath;
    }
    if (has)
        for (const auto& u : units) queueLint(u, configPath, /*force=*/false);
}

void LanguageServer::queueLint(const std::string& unit, const std::string& project, bool force)
{
    m_queue.push({.kind = CompileQueue::Job::Kind::Lint, .key = unit, .force = force,
                  .project = project},
                 CompileQueue::kLint);
}

void LanguageServer::lintUnit(const CompileQueue::Job& job)
{
    const auto start = std::chrono::steady_clock::now();
    std::shared_ptr<const LintRuleSet> rules;
    std::vector<LintWork> work;
    std::map<std::string, int> versions; // of the open documents linted: what was read
    {
        std::lock_guard lock{m_dataMutex};
        rules = lintRulesFor(job.key, job.project);
        if (!rules) return;
        const LintTextReader read = [this, &versions](const std::string& p) {
            if (auto doc = m_store.find(pathToUri(p))) {
                versions[p] = doc->version;
                return std::optional<std::string>{std::move(doc->text)};
            }
            return svfront::readFile(p);
        };
        work = prepareLint(m_symbolDb, *rules, job.key, read, job.force);
    }
    if (work.empty()) return;
    // Without the mutex: requests are answered meanwhile.
    for (auto& w : work) evaluateLint(*rules, w);

    std::vector<std::tuple<lsp::DocumentUri, std::optional<int>, lsp::Array<lsp::Diagnostic>>>
        toPublish;
    {
        std::lock_guard lock{m_dataMutex};
        // The rules changed meanwhile: their own lint jobs are queued.
        if (lintRulesFor(job.key, job.project) != rules) return;
        const bool holdBack = indexing();
        for (const auto& w : work) {
            storeLint(m_symbolDb, *rules, w);
            const lsp::DocumentUri uri = pathToUri(w.path);
            const auto read = versions.find(w.path);
            bool published = m_store.contains(uri);
            {
                std::lock_guard l{m_publishMutex};
                published = published || m_published.count(w.path) > 0;
            }
            if (!published) continue;
            std::optional<int> version;
            if (read != versions.end()) version = read->second;
            toPublish.emplace_back(uri, version, storedDiagnostics(w.path, holdBack));
        }
    }
    for (auto& [uri, version, diags] : toPublish) m_diagnostics.publish(uri, version, std::move(diags));
    if (m_requestLog) {
        // One line per job, as a compile's: what the lint itself took.
        double textMs = 0;
        for (const auto& w : work) textMs += w.stats.textMs;
        std::ostringstream line;
        line << std::fixed << std::setprecision(3) << "[request] lint " << job.key << " ("
             << work.size() << " files, text rules " << textMs << " ms) wait 0.000 ms, run "
             << std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start)
                    .count()
             << " ms\n";
        logRequestLine(m_requestLog, line.str());
    }
}

std::string LanguageServer::beginProgress(const std::string& title, const std::string& message)
{
    if (!m_state.workDoneProgressSupported()) return "";
    std::string token;
    {
        std::lock_guard l{m_progressMutex};
        token = "svlsp-indexing-" + std::to_string(m_nextProgressToken++);
    }
    m_messageHandler.sendRequest<lsp::requests::Window_WorkDoneProgress_Create>(
        lsp::WorkDoneProgressCreateParams{.token = token},
        [this, token, title, message](lsp::Window_WorkDoneProgress_CreateResult&&) {
            std::optional<std::string> endedWith;
            {
                std::lock_guard l{m_progressMutex};
                if (auto it = m_progressEndedEarly.find(token); it != m_progressEndedEarly.end()) {
                    endedWith = it->second;
                    m_progressEndedEarly.erase(it);
                } else {
                    m_progressReady.insert(token);
                }
            }
            m_messageHandler.sendNotification<lsp::notifications::Progress>(
                lsp::ProgressParams{.token = token,
                                    .value = lsp::toJson(lsp::WorkDoneProgressBegin{
                                        .title = title, .message = message, .percentage = 0})});
            // It ended before the client answered: end it now, after its begin.
            if (endedWith)
                m_messageHandler.sendNotification<lsp::notifications::Progress>(
                    lsp::ProgressParams{.token = token,
                                        .value = lsp::toJson(lsp::WorkDoneProgressEnd{
                                            .message = *endedWith})});
        });
    return token;
}

void LanguageServer::reportProgress(const std::string& token, const std::string& message,
                                    unsigned percent)
{
    if (token.empty()) return;
    {
        std::lock_guard l{m_progressMutex};
        if (!m_progressReady.count(token)) return;
    }
    m_messageHandler.sendNotification<lsp::notifications::Progress>(lsp::ProgressParams{
        .token = token,
        .value = lsp::toJson(lsp::WorkDoneProgressReport{.message = message, .percentage = percent})});
}

void LanguageServer::endProgress(const std::string& token, const std::string& message)
{
    if (token.empty()) return;
    {
        std::lock_guard l{m_progressMutex};
        // Not acknowledged yet: the end goes out after the begin, once the
        // client answers (beginProgress).
        if (!m_progressReady.erase(token)) {
            m_progressEndedEarly[token] = message;
            return;
        }
    }
    m_messageHandler.sendNotification<lsp::notifications::Progress>(lsp::ProgressParams{
        .token = token, .value = lsp::toJson(lsp::WorkDoneProgressEnd{.message = message})});
}

std::string LanguageServer::requestWhere(const lsp::DocumentUri& uri,
                                         const lsp::Position& pos) const
{
    if (!m_requestLog) return {};
    return std::string{uri.path()} + ':' + std::to_string(pos.line) + ':' +
           std::to_string(pos.character);
}

std::optional<std::string> LanguageServer::currentTextFor(const std::string& path)
{
    if (auto doc = m_store.find(pathToUri(path))) return std::move(doc->text);
    return svfront::readFile(path);
}

void LanguageServer::registerHandlers()
{
    m_messageHandler
        .add<lsp::requests::Initialize>(
            [this](lsp::InitializeParams&& params) {
                if (!m_requiredRoot.empty()) {
                    const std::string root = initializeRoot(params);
                    if (!root.empty() && unix_socket::normalizeRoot(root) != m_requiredRoot)
                        throw lsp::RequestError(
                            lsp::MessageError::RequestFailed,
                            "svlsp: this server serves " + m_requiredRoot + ", not " +
                                unix_socket::normalizeRoot(root) +
                                " (start `svlsp --socket` from that project)");
                }
                auto result = m_state.handleInitialize(std::move(params));
                std::lock_guard lock{m_dataMutex};
                m_projects.setExplicitConfigPath(m_state.explicitProjectConfigPath());
                m_compiler.setCollectDocs(m_state.docCommentsEnabled());
                m_symbolDb.setProtectedNotes(m_state.protectedNotesEnabled());
                m_debouncer.setDelay(std::chrono::milliseconds{m_state.debounceMs()});
                // The same string --build-db records (LibraryDbBuilder::build).
                m_buildVersion = m_version.empty() || m_state.docCommentsEnabled()
                    ? m_version
                    : m_version + " (no doc comments)";
                if (!m_state.databasePath().empty() && m_state.databasePath() != ":memory:")
                    openProjectDb(m_state.databasePath());
                return result;
            })
        .add<lsp::notifications::Initialized>(
            [this](lsp::notifications::Initialized::Params&&) {
                m_state.handleInitialized();
                // Watch the sources and configs, so a checkout outside the
                // editor refreshes the project (plan.md §6.34 S6).
                if (!m_state.watchedFilesSupported()) return;
                lsp::DidChangeWatchedFilesRegistrationOptions watch;
                for (const char* glob : {"**/*.{sv,svh,v,vh,svi,f}", "**/.svlsp.json",
                                         "**/svlsp.json", "**/*lint*.json"})
                    watch.watchers.push_back(lsp::FileSystemWatcher{.globPattern = glob});
                m_messageHandler.sendRequest<lsp::requests::Client_RegisterCapability>(
                    lsp::RegistrationParams{.registrations = {lsp::Registration{
                        .id = "svlsp-watched-files",
                        .method = "workspace/didChangeWatchedFiles",
                        .registerOptions = lsp::toJson(std::move(watch))}}},
                    [](lsp::Client_RegisterCapabilityResult&&) {});
            })
        .add<lsp::notifications::Workspace_DidChangeWatchedFiles>(
            [this](lsp::DidChangeWatchedFilesParams&& params) {
                // An open document's buffer is the truth: its events don't
                // count (lsp-mode sends didChange when it reverts one).
                bool relevant = false;
                for (auto& change : params.changes) toInternal(change.uri);
                {
                    std::lock_guard lock{m_dataMutex};
                    for (const auto& change : params.changes)
                        if (!m_store.contains(change.uri)) relevant = true;
                }
                if (relevant) m_refreshDebouncer.schedule("refresh");
            })
        .add<lsp::requests::Workspace_ExecuteCommand>(
            [this](lsp::ExecuteCommandParams&& params)
                -> lsp::AsyncRequestResult<lsp::requests::Workspace_ExecuteCommand> {
                if (params.command == "svlsp.waitForIndexing")
                    // Off the message thread: requests keep being answered.
                    return std::async(std::launch::async, [this] {
                        auto documentsPending = [this] {
                            std::lock_guard l{m_awaitMutex};
                            return !m_awaiting.empty() && !m_dbWaiting.load();
                        };
                        while (m_queue.projectWork() || m_indexing || documentsPending())
                            std::this_thread::sleep_for(std::chrono::milliseconds{20});
                        return lsp::Workspace_ExecuteCommandResult{nullptr};
                    });
                // A code lens's command (plan.md §6.64) in an editor with no
                // handler of its own: opens the first location.
                if (params.command == CodeLensProvider::kShowImplementations) {
                    const auto& args = params.arguments;
                    if (args && args->size() == 3 && (*args)[2].isArray() &&
                        !(*args)[2].array().empty() && (*args)[2].array()[0].isObject()) {
                        const auto& loc = (*args)[2].array()[0].object();
                        lsp::json::Object show;
                        if (const auto* uri = loc.find("uri")) show["uri"] = *uri;
                        if (const auto* range = loc.find("range")) show["selection"] = *range;
                        show["takeFocus"] = true;
                        m_messageHandler.sendRequest(
                            "window/showDocument", lsp::json::Value{std::move(show)},
                            [](lsp::json::Value&&) {}, [](const lsp::ResponseError&) {});
                    }
                    std::promise<lsp::Workspace_ExecuteCommandResult> done;
                    done.set_value(nullptr);
                    return done.get_future();
                }
                if (params.command != "svlsp.refresh")
                    throw lsp::RequestError(lsp::MessageError::InvalidParams,
                                            "unknown command '" + params.command + "'");
                bool rehash = false;
                if (params.arguments)
                    for (const auto& a : *params.arguments)
                        if (a.isString() && a.string() == "--rehash") rehash = true;
                refreshAll(rehash);
                std::promise<lsp::Workspace_ExecuteCommandResult> done;
                done.set_value(nullptr);
                return done.get_future();
            })
        .add<lsp::requests::Shutdown>(
            [this]() {
                return m_state.handleShutdown();
            })
        .add<lsp::notifications::Exit>(
            [this]() {
                m_state.handleExit();
            })
        .add<lsp::notifications::TextDocument_DidOpen>(
            [this](lsp::notifications::TextDocument_DidOpen::Params&& params) {
                toInternal(params.textDocument.uri);
                const auto uri = params.textDocument.uri;
                const std::string path{uri.path()};
                {
                    std::lock_guard lock{m_dataMutex};
                    m_store.open(std::move(params));
                    // Discovers the file's project; a new one is queued to
                    // load first (plan.md §6.34 S4).
                    try {
                        m_projects.configFor(path);
                    } catch (const std::exception& e) {
                        std::cerr << "svlsp: " << e.what() << '\n';
                    }
                }
                awaitCompile(path);
                enqueueCompile(path, CompileQueue::kOpenDocument);
            })
        .add<lsp::notifications::TextDocument_DidChange>(
            [this](lsp::notifications::TextDocument_DidChange::Params&& params) {
                toInternal(params.textDocument.uri);
                const auto uri = params.textDocument.uri;
                {
                    std::lock_guard lock{m_dataMutex};
                    m_store.update(std::move(params));
                }
                // Debounced: coalesces a burst of edits into one compile,
                // queued once typing pauses -- see plan.md §6.8.
                m_debouncer.schedule(uri.toString());
            })
        .add<lsp::notifications::TextDocument_DidSave>(
            [this](lsp::notifications::TextDocument_DidSave::Params&& params) {
                toInternal(params.textDocument.uri);
                const auto uri = params.textDocument.uri;
                // Cancel any pending debounced compile for this URI first, so
                // a stale, already-superseded timer can't fire a redundant
                // publish right after this one — see plan.md §6.18.
                m_debouncer.cancel(uri.toString());
                awaitCompile(std::string{uri.path()}, /*afterSave=*/true);
                enqueueCompile(std::string{uri.path()}, CompileQueue::kOpenDocument);

                // Cross-file invalidation (plan.md §6.4): every file whose
                // own compiled unit `` `include ``s the just-saved file needs
                // recompiling too, since its content just changed under
                // them. Queued after the saved file, forced (their own text
                // may be unchanged), and published even if never opened.
                std::vector<std::string> includers;
                {
                    std::lock_guard lock{m_dataMutex};
                    includers = m_symbolDb.includersOf(std::string{uri.path()});
                }
                for (const auto& includerPath : includers)
                    enqueueCompile(includerPath, CompileQueue::kRest, /*force=*/true,
                                   /*openOnly=*/false);
            })
        .add<lsp::notifications::TextDocument_DidClose>(
            [this](lsp::notifications::TextDocument_DidClose::Params&& params) {
                toInternal(params.textDocument.uri);
                const auto uri = params.textDocument.uri;
                m_debouncer.cancel(uri.toString());
                compiled(std::string{uri.path()});
                std::lock_guard lock{m_dataMutex};
                m_store.close(std::move(params));
            })
        .add<lsp::requests::TextDocument_Hover>(
            [this](lsp::HoverParams&& params) {
                toInternal(params.textDocument.uri);
                const auto uri = params.textDocument.uri;
                return answer<lsp::requests::TextDocument_Hover>(uri, [this, params]() {
                    Request req{*this, "textDocument/hover",
                                requestWhere(params.textDocument.uri, params.position)};
                    const auto doc = m_store.find(params.textDocument.uri);
                    if (!doc) return lsp::TextDocument_HoverResult{nullptr};
                    return HoverProvider::getHover(params, req.db(), doc->text);
                });
            })
        .add<lsp::requests::TextDocument_Definition>(
            [this](lsp::DefinitionParams&& params) {
                toInternal(params.textDocument.uri);
                const auto uri = params.textDocument.uri;
                return answer<lsp::requests::TextDocument_Definition>(uri, [this, params]() {
                    Request req{*this, "textDocument/definition",
                                requestWhere(params.textDocument.uri, params.position)};
                    const auto doc = m_store.find(params.textDocument.uri);
                    if (!doc) return lsp::TextDocument_DefinitionResult{nullptr};
                    return DefinitionProvider::getDefinition(params, req.db(), doc->text);
                });
            })
        .add<lsp::requests::TextDocument_References>(
            [this](lsp::ReferenceParams&& params) {
                toInternal(params.textDocument.uri);
                const auto uri = params.textDocument.uri;
                return answerCancellable<lsp::requests::TextDocument_References>(uri, [this, params]() {
                    Request req{*this, "textDocument/references",
                                requestWhere(params.textDocument.uri, params.position)};
                    const auto doc = m_store.find(params.textDocument.uri);
                    if (!doc) return lsp::TextDocument_ReferencesResult{nullptr};
                    return ReferencesProvider::getReferences(
                        params, req.db(), doc->text,
                        [this](const std::string& path) { return currentTextFor(path); });
                });
            })
        .add<lsp::requests::TextDocument_CodeAction>(
            [this](lsp::CodeActionParams&& params) {
                toInternal(params.textDocument.uri);
                const auto uri = params.textDocument.uri;
                return answer<lsp::requests::TextDocument_CodeAction>(uri, [this, params]() {
                    Request req{*this, "textDocument/codeAction"};
                    const auto doc = m_store.find(params.textDocument.uri);
                    if (!doc) return lsp::TextDocument_CodeActionResult{nullptr};
                    return CodeActionsProvider::getCodeActions(params, req.db(), doc->text);
                });
            })
        // From the live text alone: no compile awaited, no DB lock (plan.md
        // §6.57 D1).
        .add<lsp::requests::TextDocument_FoldingRange>(
            [this](lsp::FoldingRangeParams&& params) -> lsp::TextDocument_FoldingRangeResult {
                toInternal(params.textDocument.uri);
                const auto doc = m_store.find(params.textDocument.uri);
                if (!doc) return nullptr;
                return FoldingRangesProvider::getRanges(doc->text, m_state.lineFoldingOnly());
            })
        .add<lsp::requests::TextDocument_SelectionRange>(
            [this](lsp::SelectionRangeParams&& params) -> lsp::TextDocument_SelectionRangeResult {
                toInternal(params.textDocument.uri);
                const auto doc = m_store.find(params.textDocument.uri);
                if (!doc) return nullptr;
                return SelectionRangesProvider::getRanges(params, doc->text);
            })
        // From the live text alone, like folding (plan.md §6.62).
        .add<lsp::requests::TextDocument_LinkedEditingRange>(
            [this](lsp::LinkedEditingRangeParams&& params) -> lsp::TextDocument_LinkedEditingRangeResult {
                toInternal(params.textDocument.uri);
                const auto doc = m_store.find(params.textDocument.uri);
                if (!doc) return nullptr;
                return LinkedEditingProvider::getRanges(doc->text, params.position);
            })
        .add<lsp::requests::TextDocument_SemanticTokens_Full>(
            [this](lsp::SemanticTokensParams&& params) {
                toInternal(params.textDocument.uri);
                const auto uri = params.textDocument.uri;
                return answer<lsp::requests::TextDocument_SemanticTokens_Full>(uri, [this, params]() {
                    Request req{*this, "textDocument/semanticTokens/full"};
                    const auto doc = m_store.find(params.textDocument.uri);
                    if (!doc) return lsp::TextDocument_SemanticTokens_FullResult{nullptr};
                    return lsp::TextDocument_SemanticTokens_FullResult{SemanticTokensProvider::getTokens(
                        std::string(params.textDocument.uri.path()), doc->text, req.db(), 0,
                        static_cast<unsigned>(std::count(doc->text.begin(), doc->text.end(), '\n') + 1))};
                });
            })
        .add<lsp::requests::TextDocument_SemanticTokens_Range>(
            [this](lsp::SemanticTokensRangeParams&& params) {
                toInternal(params.textDocument.uri);
                const auto uri = params.textDocument.uri;
                return answer<lsp::requests::TextDocument_SemanticTokens_Range>(uri, [this, params]() {
                    Request req{*this, "textDocument/semanticTokens/range"};
                    const auto doc = m_store.find(params.textDocument.uri);
                    if (!doc) return lsp::TextDocument_SemanticTokens_RangeResult{nullptr};
                    const unsigned end = params.range.end.character > 0 ? params.range.end.line + 1
                                                                        : params.range.end.line;
                    return lsp::TextDocument_SemanticTokens_RangeResult{SemanticTokensProvider::getTokens(
                        std::string(params.textDocument.uri.path()), doc->text, req.db(),
                        params.range.start.line, end)};
                });
            })
        .add<lsp::requests::TextDocument_InlayHint>(
            [this](lsp::InlayHintParams&& params) {
                toInternal(params.textDocument.uri);
                const auto uri = params.textDocument.uri;
                return answer<lsp::requests::TextDocument_InlayHint>(uri, [this, params]() {
                    Request req{*this, "textDocument/inlayHint"};
                    const auto doc = m_store.find(params.textDocument.uri);
                    if (!doc) return lsp::TextDocument_InlayHintResult{nullptr};
                    return InlayHintsProvider::getHints(params, req.db(), doc->text);
                });
            })
        .add<lsp::requests::TextDocument_CodeLens>(
            [this](lsp::CodeLensParams&& params) {
                toInternal(params.textDocument.uri);
                const auto uri = params.textDocument.uri;
                return answer<lsp::requests::TextDocument_CodeLens>(uri, [this, uri]() {
                    Request req{*this, "textDocument/codeLens"};
                    const std::string path{uri.path()};
                    const ProjectConfig* config = nullptr;
                    try {
                        config = m_projects.configFor(path);
                    } catch (const std::exception&) {
                    }
                    if (!config || !config->codeLens) return lsp::TextDocument_CodeLensResult{nullptr};
                    return CodeLensProvider::getLenses(path, req.db());
                });
            })
        .add<lsp::requests::TextDocument_DocumentLink>(
            [this](lsp::DocumentLinkParams&& params) {
                toInternal(params.textDocument.uri);
                const auto uri = params.textDocument.uri;
                return answer<lsp::requests::TextDocument_DocumentLink>(uri, [this, params]() {
                    Request req{*this, "textDocument/documentLink"};
                    const auto doc = m_store.find(params.textDocument.uri);
                    if (!doc) return lsp::TextDocument_DocumentLinkResult{nullptr};
                    return DocumentLinksProvider::getLinks(params, req.db(), doc->text);
                });
            })
        .add<lsp::requests::TextDocument_TypeDefinition>(
            [this](lsp::TypeDefinitionParams&& params) {
                toInternal(params.textDocument.uri);
                const auto uri = params.textDocument.uri;
                return answer<lsp::requests::TextDocument_TypeDefinition>(uri, [this, params]() {
                    Request req{*this, "textDocument/typeDefinition",
                                requestWhere(params.textDocument.uri, params.position)};
                    const auto doc = m_store.find(params.textDocument.uri);
                    if (!doc) return lsp::TextDocument_TypeDefinitionResult{nullptr};
                    return DefinitionProvider::getTypeDefinition(params, req.db(), doc->text);
                });
            })
        .add<lsp::requests::TextDocument_Declaration>(
            [this](lsp::DeclarationParams&& params) {
                toInternal(params.textDocument.uri);
                const auto uri = params.textDocument.uri;
                return answer<lsp::requests::TextDocument_Declaration>(uri, [this, params]() {
                    Request req{*this, "textDocument/declaration",
                                requestWhere(params.textDocument.uri, params.position)};
                    const auto doc = m_store.find(params.textDocument.uri);
                    if (!doc) return lsp::TextDocument_DeclarationResult{nullptr};
                    return DefinitionProvider::getDeclaration(params, req.db(), doc->text);
                });
            })
        .add<lsp::requests::TextDocument_Implementation>(
            [this](lsp::ImplementationParams&& params) {
                toInternal(params.textDocument.uri);
                const auto uri = params.textDocument.uri;
                return answer<lsp::requests::TextDocument_Implementation>(uri, [this, params]() {
                    Request req{*this, "textDocument/implementation",
                                requestWhere(params.textDocument.uri, params.position)};
                    const auto doc = m_store.find(params.textDocument.uri);
                    if (!doc) return lsp::TextDocument_ImplementationResult{nullptr};
                    return ImplementationProvider::getImplementation(params, req.db(), doc->text);
                });
            })
        .add<lsp::requests::TextDocument_PrepareCallHierarchy>(
            [this](lsp::CallHierarchyPrepareParams&& params) {
                toInternal(params.textDocument.uri);
                const auto uri = params.textDocument.uri;
                return answer<lsp::requests::TextDocument_PrepareCallHierarchy>(uri, [this, params]() {
                    Request req{*this, "textDocument/prepareCallHierarchy",
                                requestWhere(params.textDocument.uri, params.position)};
                    const auto doc = m_store.find(params.textDocument.uri);
                    if (!doc) return lsp::TextDocument_PrepareCallHierarchyResult{nullptr};
                    return CallHierarchyProvider::prepare(params, req.db(), doc->text);
                });
            })
        .add<lsp::requests::CallHierarchy_IncomingCalls>(
            [this](lsp::CallHierarchyIncomingCallsParams&& params) {
                return answerCancellable<lsp::requests::CallHierarchy_IncomingCalls>(
                    lsp::DocumentUri{}, [this, params]() {
                        Request req{*this, "callHierarchy/incomingCalls"};
                        return CallHierarchyProvider::incoming(
                            params, req.db(),
                            [this](const std::string& path) { return currentTextFor(path); });
                    });
            })
        .add<lsp::requests::CallHierarchy_OutgoingCalls>(
            [this](lsp::CallHierarchyOutgoingCallsParams&& params) {
                Request req{*this, "callHierarchy/outgoingCalls"};
                return CallHierarchyProvider::outgoing(
                    params, req.db(), [this](const std::string& path) { return currentTextFor(path); });
            })
        .add<lsp::requests::TextDocument_PrepareTypeHierarchy>(
            [this](lsp::TypeHierarchyPrepareParams&& params) {
                toInternal(params.textDocument.uri);
                const auto uri = params.textDocument.uri;
                return answer<lsp::requests::TextDocument_PrepareTypeHierarchy>(uri, [this, params]() {
                    Request req{*this, "textDocument/prepareTypeHierarchy",
                                requestWhere(params.textDocument.uri, params.position)};
                    const auto doc = m_store.find(params.textDocument.uri);
                    if (!doc) return lsp::TextDocument_PrepareTypeHierarchyResult{nullptr};
                    return TypeHierarchyProvider::prepare(params, req.db(), doc->text);
                });
            })
        .add<lsp::requests::TypeHierarchy_Supertypes>(
            [this](lsp::TypeHierarchySupertypesParams&& params) {
                Request req{*this, "typeHierarchy/supertypes"};
                return TypeHierarchyProvider::supertypes(params, req.db());
            })
        .add<lsp::requests::TypeHierarchy_Subtypes>(
            [this](lsp::TypeHierarchySubtypesParams&& params) {
                Request req{*this, "typeHierarchy/subtypes"};
                return TypeHierarchyProvider::subtypes(params, req.db());
            })
        // lsp-treemacs's pre-3.17 request (plan.md §6.53 S2): no generated
        // type, so a generic handler.
        .add("textDocument/typeHierarchy",
             lsp::MessageHandler::GenericAsyncMessageCallback(
                 [this](lsp::json::Value&& params)
                     -> lsp::AsyncRequestResult<lsp::MessageHandler::GenericMessage> {
                     lsp::DocumentUri uri;
                     if (params.isObject())
                         if (const auto* td = params.object().find("textDocument");
                             td && td->isObject())
                             if (const auto* u = td->object().find("uri"); u && u->isString())
                                 uri = lsp::DocumentUri{lsp::Uri::parse(u->string())};
                     toInternal(uri);
                     return answer<lsp::MessageHandler::GenericMessage>(
                         uri, [this, uri, params = std::move(params)]() {
                             Request req{*this, "textDocument/typeHierarchy"};
                             const std::string path{uri.path()};
                             if (path.empty()) return lsp::json::Value{nullptr};
                             const auto text = currentTextFor(path);
                             if (!text) return lsp::json::Value{nullptr};
                             return TypeHierarchyProvider::legacy(params, path, *text, req.db());
                         });
                 }))
        .add<lsp::requests::TextDocument_DocumentHighlight>(
            [this](lsp::DocumentHighlightParams&& params) {
                toInternal(params.textDocument.uri);
                const auto uri = params.textDocument.uri;
                return answer<lsp::requests::TextDocument_DocumentHighlight>(uri, [this, params]() {
                    Request req{*this, "textDocument/documentHighlight",
                                requestWhere(params.textDocument.uri, params.position)};
                    const auto doc = m_store.find(params.textDocument.uri);
                    if (!doc) return lsp::TextDocument_DocumentHighlightResult{nullptr};
                    return DocumentHighlightProvider::getHighlights(params, req.db(), doc->text);
                });
            })
        .add<lsp::requests::TextDocument_Completion>(
            [this](lsp::CompletionParams&& params) {
                toInternal(params.textDocument.uri);
                const auto uri = params.textDocument.uri;
                return answer<lsp::requests::TextDocument_Completion>(uri, [this, params](bool stale) {
                    Request req{*this, "textDocument/completion",
                                requestWhere(params.textDocument.uri, params.position)};
                    const auto doc = m_store.find(params.textDocument.uri);
                    if (!doc) return lsp::TextDocument_CompletionResult{nullptr};
                    auto result = CompletionProvider::getCompletion(
                        params, req.db(), doc->text, m_state.fuzzyCompletionEnabled(),
                        m_state.labelDetailsSupported());
                    // While indexing, or answered from the previous compile
                    // (a save's wait timed out, plan.md §6.40 D2), the list
                    // is incomplete: the client asks again as the user types
                    // (plan.md §6.34 S4).
                    if (!m_indexing && !stale) return result;
                    lsp::CompletionList list{.isIncomplete = true, .items = {}};
                    if (!result.isNull()) {
                        if (result.holdsAlternative<lsp::Array<lsp::CompletionItem>>())
                            list.items = std::move(result.get<lsp::Array<lsp::CompletionItem>>());
                        else
                            list.items = std::move(result.get<lsp::CompletionList>().items);
                    }
                    return lsp::TextDocument_CompletionResult{std::move(list)};
                });
            })
        .add<lsp::requests::CompletionItem_Resolve>(
            [this](lsp::CompletionItem&& item) {
                Request req{*this, "completionItem/resolve"};
                return CompletionProvider::resolve(std::move(item), req.db());
            })
        .add<lsp::requests::TextDocument_DocumentSymbol>(
            [this](lsp::DocumentSymbolParams&& params) {
                toInternal(params.textDocument.uri);
                const auto uri = params.textDocument.uri;
                return answer<lsp::requests::TextDocument_DocumentSymbol>(uri, [this, params]() {
                    Request req{*this, "textDocument/documentSymbol"};
                    return DocumentSymbolsProvider::getDocumentSymbols(params, req.db());
                });
            })
        // Through the project's formatter (plan.md §6.65): its command read
        // under the lock, run on a thread of its own -- up to 5 s -- so the
        // other requests go on meanwhile. A failure is a showMessage.
        .add<lsp::requests::TextDocument_Formatting>(
            [this](lsp::DocumentFormattingParams&& params) {
                toInternal(params.textDocument.uri);
                return formatDocument<lsp::requests::TextDocument_Formatting>(
                    params.textDocument.uri, std::nullopt);
            })
        .add<lsp::requests::TextDocument_RangeFormatting>(
            [this](lsp::DocumentRangeFormattingParams&& params) {
                toInternal(params.textDocument.uri);
                // A range ending at a line's start doesn't take that line.
                unsigned last = params.range.end.line;
                if (params.range.end.character == 0 && last > params.range.start.line) --last;
                return formatDocument<lsp::requests::TextDocument_RangeFormatting>(
                    params.textDocument.uri,
                    std::pair<unsigned, unsigned>{params.range.start.line, last});
            })
        .add<lsp::requests::Workspace_WillRenameFiles>(
            [this](lsp::RenameFilesParams&& params) -> lsp::Workspace_WillRenameFilesResult {
                FileRenameProvider::Result r;
                {
                    Request req{*this, "workspace/willRenameFiles"};
                    r = FileRenameProvider::willRename(
                        params, req.db(), [this](const std::string& p) { return currentTextFor(p); });
                }
                for (const auto& w : r.warnings)
                    m_messageHandler.sendNotification<lsp::notifications::Window_ShowMessage>(
                        lsp::ShowMessageParams{.type = lsp::MessageType::Warning,
                                               .message = "svlsp: " + w});
                if (!r.edit.changes) return nullptr;
                return std::move(r.edit);
            })
        .add<lsp::requests::Workspace_Symbol>(
            [this](lsp::WorkspaceSymbolParams&& params) {
                return answerCancellable<lsp::requests::Workspace_Symbol>(
                    lsp::DocumentUri{}, [this, params]() {
                        Request req{*this, "workspace/symbol"};
                        return WorkspaceSymbolsProvider::getWorkspaceSymbols(params, req.db());
                    });
            })
        .add<lsp::notifications::CancelRequest>([this](lsp::CancelParams&& params) {
            if (const auto* i = std::get_if<int>(&params.id))
                cancelRequest("i" + std::to_string(*i));
            else
                cancelRequest("s" + std::get<lsp::String>(params.id));
        })
        .add<lsp::requests::TextDocument_Rename>(
            [this](lsp::RenameParams&& params) {
                toInternal(params.textDocument.uri);
                const auto uri = params.textDocument.uri;
                return answerCancellable<lsp::requests::TextDocument_Rename>(uri, [this, params]() {
                    Request req{*this, "textDocument/rename",
                                requestWhere(params.textDocument.uri, params.position)};
                    const auto doc = m_store.find(params.textDocument.uri);
                    if (!doc) return lsp::TextDocument_RenameResult{nullptr};
                    return RenameProvider::getRename(
                        params, req.db(), doc->text,
                        [this](const std::string& path) { return currentTextFor(path); });
                });
            })
        .add<lsp::requests::TextDocument_PrepareRename>(
            [this](lsp::PrepareRenameParams&& params) {
                toInternal(params.textDocument.uri);
                const auto uri = params.textDocument.uri;
                return answer<lsp::requests::TextDocument_PrepareRename>(uri, [this, params]() {
                    Request req{*this, "textDocument/prepareRename",
                                requestWhere(params.textDocument.uri, params.position)};
                    const auto doc = m_store.find(params.textDocument.uri);
                    if (!doc) return lsp::TextDocument_PrepareRenameResult{nullptr};
                    return RenameProvider::prepareRename(params, req.db(), doc->text);
                });
            })
        .add<lsp::requests::TextDocument_SignatureHelp>(
            [this](lsp::SignatureHelpParams&& params) {
                toInternal(params.textDocument.uri);
                const auto uri = params.textDocument.uri;
                return answer<lsp::requests::TextDocument_SignatureHelp>(uri, [this, params]() {
                    Request req{*this, "textDocument/signatureHelp",
                                requestWhere(params.textDocument.uri, params.position)};
                    const auto doc = m_store.find(params.textDocument.uri);
                    if (!doc) return lsp::TextDocument_SignatureHelpResult{nullptr};
                    return SignatureHelpProvider::getSignatureHelp(params, req.db(), doc->text);
                });
            });
}
