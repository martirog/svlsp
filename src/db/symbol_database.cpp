#include <tuple>
#include "db/symbol_database.h"
#include "db/library_check.h"
#include "compiler/parse_record.h"
#include <svfront/content_hash.h>
#include <algorithm>
#include <filesystem>
#include <limits>
#include <map>
#include <unordered_map>
#include <unordered_set>
#include <string_view>
#include <optional>
#include <set>
#include <ctime>

namespace {

// For a row of attached library DB `lib<libIndex>` joined to its file as
// `f`: AND-ed onto its WHERE, it drops the row when the main DB, or an
// earlier library DB, holds symbols for the same file (plan.md §6.68). The
// same declaration is then seen once, from the copy that wins: the
// project's own (a file open in the editor, or listed in both) is the
// newer one. A main-DB file row with no symbols (one kept only for its
// diagnostics) doesn't hide anything.
std::string unlessShadowed(size_t libIndex)
{
    auto heldIn = [](const std::string& schema) {
        return " AND NOT EXISTS (SELECT 1 FROM " + schema + ".files sf JOIN " + schema +
               ".symbols ss ON ss.file_id = sf.id WHERE sf.path = f.path)";
    };
    std::string cond = heldIn("main");
    for (size_t j = 0; j < libIndex; ++j) cond += heldIn("lib" + std::to_string(j));
    return cond;
}

} // namespace

// Stringify ParseRecordKind for storage.
static std::string kindStr(ParseRecordKind k)
{
    switch (k) {
    case ParseRecordKind::Module:    return "Module";
    case ParseRecordKind::Interface: return "Interface";
    case ParseRecordKind::Package:   return "Package";
    case ParseRecordKind::Class:     return "Class";
    case ParseRecordKind::Function:  return "Function";
    case ParseRecordKind::Task:      return "Task";
    case ParseRecordKind::Port:      return "Port";
    case ParseRecordKind::Signal:    return "Signal";
    case ParseRecordKind::Parameter: return "Parameter";
    case ParseRecordKind::Macro:     return "Macro";
    case ParseRecordKind::Program:   return "Program";
    case ParseRecordKind::Typedef:     return "Typedef";
    case ParseRecordKind::EnumLiteral: return "EnumLiteral";
    case ParseRecordKind::Member:      return "Member";
    case ParseRecordKind::Genvar:      return "Genvar";
    case ParseRecordKind::Block:       return "Block";
    case ParseRecordKind::Instance:    return "Instance";
    case ParseRecordKind::Modport:     return "Modport";
    case ParseRecordKind::Clocking:    return "Clocking";
    case ParseRecordKind::TypeParameter: return "TypeParameter";
    case ParseRecordKind::Covergroup:    return "Covergroup";
    case ParseRecordKind::Sequence:      return "Sequence";
    case ParseRecordKind::Property:      return "Property";
    case ParseRecordKind::Let:           return "Let";
    case ParseRecordKind::Checker:       return "Checker";
    case ParseRecordKind::Constraint:    return "Constraint";
    case ParseRecordKind::Coverpoint:    return "Coverpoint";
    case ParseRecordKind::Cross:         return "Cross";
    }
    return "Unknown";
}

// Shared column projection used by all symbol queries below.
// Columns: 0=id 1=kind 2=name 3=line 4=col 5=parent 6=detail 7=end_line 8=scope 9=path
static SymbolRow rowFromStmt(const Database::Statement& s)
{
    return {s.columnInt(0),
            s.columnText(1),
            s.columnText(2),
            static_cast<int>(s.columnInt(3)),
            static_cast<int>(s.columnInt(4)),
            s.columnText(5),
            s.columnText(6),
            s.columnText(9),
            static_cast<int>(s.columnInt(7)),
            s.columnText(8)};
}

SymbolDatabase::SymbolDatabase(Database& db)
    : m_db{db}
{}

void SymbolDatabase::attachLibraryDbs(const std::vector<std::string>& paths)
{
    for (const auto& path : paths) {
        if (std::find(m_attachedLibraryPaths.begin(), m_attachedLibraryPaths.end(), path)
            != m_attachedLibraryPaths.end())
            continue;
        // ATTACH creates a missing file, empty, and attaches a file that
        // isn't a database, failing every query after (plan.md §6.40 D1):
        // skip both; the project load reports them, and a later load
        // attaches one once it is usable.
        const LibraryDbInfo info = inspectLibraryDb(path);
        if (!info.exists || !info.error.empty()) continue;
        std::string alias = "lib" + std::to_string(m_attachedLibraryPaths.size());
        m_db.prepare("ATTACH DATABASE ? AS " + alias).bind(1, path).step();
        m_attachedLibraryPaths.push_back(path);
        m_libRandKeys.clear();
        clearIncludeCaches();
    }
}

void SymbolDatabase::reattachLibraryDb(const std::string& path)
{
    const auto it = std::find(m_attachedLibraryPaths.begin(), m_attachedLibraryPaths.end(), path);
    if (it == m_attachedLibraryPaths.end()) return;
    const std::string alias = "lib" + std::to_string(it - m_attachedLibraryPaths.begin());
    m_db.execute("DETACH DATABASE " + alias);
    m_db.prepare("ATTACH DATABASE ? AS " + alias).bind(1, path).step();
    m_libRandKeys.clear();
    clearIncludeCaches();
}

std::string SymbolDatabase::shadowClause(size_t libIndex) const
{
    const size_t n = m_attachedLibraryPaths.size();
    if (libIndex >= n) return {};
    std::string key = std::to_string(m_db.totalChanges());
    if (key != m_libShadowedKey || m_libShadowed.size() != n) {
        m_libShadowed.assign(n, 0);
        for (size_t i = 0; i < n; ++i) {
            const std::string lib = "lib" + std::to_string(i);
            auto heldIn = [&](const std::string& schema) {
                return "EXISTS (SELECT 1 FROM " + schema + ".files sf JOIN " + schema +
                       ".symbols ss ON ss.file_id = sf.id WHERE sf.path = lf.path)";
            };
            std::string held = heldIn("main");
            for (size_t j = 0; j < i; ++j) held += " OR " + heldIn("lib" + std::to_string(j));
            auto q = m_db.prepare("SELECT 1 FROM " + lib + ".files lf WHERE " + held + " LIMIT 1");
            m_libShadowed[i] = q.step() ? 1 : 0;
        }
        m_libShadowedKey = std::move(key);
    }
    return m_libShadowed[libIndex] ? unlessShadowed(libIndex) : std::string();
}

std::vector<std::string> SymbolDatabase::shadowClauses() const
{
    std::vector<std::string> out;
    for (size_t i = 0; i < m_attachedLibraryPaths.size(); ++i) out.push_back(shadowClause(i));
    return out;
}

void SymbolDatabase::setLibraryIncludeDirs(const std::vector<std::string>& dirs)
{
    m_db.execute("DELETE FROM library_include_dirs");
    int ordinal = 0;
    for (const auto& dir : dirs) {
        m_db.prepare("INSERT INTO library_include_dirs (ordinal, dir) VALUES (?, ?)")
            .bind(1, ordinal++)
            .bind(2, dir)
            .step();
    }
}

std::vector<std::string> SymbolDatabase::libraryIncludeDirs() const
{
    auto check = m_db.prepare(
        "SELECT COUNT(*) FROM sqlite_master WHERE type='table' AND name='library_include_dirs'");
    check.step();
    if (check.columnInt(0) == 0) return {};

    std::vector<std::string> dirs;
    auto stmt = m_db.prepare("SELECT dir FROM library_include_dirs ORDER BY ordinal");
    while (stmt.step()) dirs.push_back(stmt.columnText(0));
    return dirs;
}

void SymbolDatabase::setBuiltByVersion(const std::string& version)
{
    m_db.execute("DELETE FROM library_build_info");
    m_db.prepare("INSERT INTO library_build_info (svlsp_version) VALUES (?)")
        .bind(1, version)
        .step();
}

std::string SymbolDatabase::builtByVersion() const
{
    auto check = m_db.prepare(
        "SELECT COUNT(*) FROM sqlite_master WHERE type='table' AND name='library_build_info'");
    check.step();
    if (check.columnInt(0) == 0) return "";

    auto stmt = m_db.prepare("SELECT svlsp_version FROM library_build_info LIMIT 1");
    if (stmt.step()) return stmt.columnText(0);
    return "";
}

void SymbolDatabase::resetAllFiles()
{
    m_db.execute("DELETE FROM files");
    clearIncludeCaches();
    m_bindFiles.reset();
}

std::vector<SymbolRow> SymbolDatabase::queryAcrossAttachedDbs(
    const std::string& cond, const std::string& bindValue) const
{
    return queryAcrossAttachedDbs(cond, std::vector<std::string>{bindValue});
}

std::vector<SymbolRow> SymbolDatabase::queryAcrossAttachedDbs(
    const std::string& cond, const std::vector<std::string>& bindValues) const
{
    static constexpr const char* kCols =
        "s.id,s.kind,s.name,s.line,s.col,s.parent,s.detail,s.end_line,s.scope,f.path";

    std::string sql =
        std::string("SELECT ") + kCols + " FROM symbols s JOIN files f ON f.id = s.file_id "
        "WHERE " + cond;
    for (size_t i = 0; i < m_attachedLibraryPaths.size(); ++i) {
        std::string alias = "lib" + std::to_string(i);
        sql += " UNION ALL SELECT " + std::string(kCols) + " FROM " + alias + ".symbols s "
               "JOIN " + alias + ".files f ON f.id = s.file_id WHERE (" + cond + ")" +
               shadowClause(i);
    }

    auto stmt = m_db.prepare(sql);
    int idx = 1;
    for (size_t i = 0; i <= m_attachedLibraryPaths.size(); ++i)
        for (const auto& v : bindValues) stmt.bind(idx++, v);

    std::vector<SymbolRow> rows;
    while (stmt.step()) rows.push_back(rowFromStmt(stmt));
    return rows;
}

int64_t SymbolDatabase::fileIdFor(const std::string& path) const
{
    auto stmt = m_db.prepare("SELECT id FROM files WHERE path = ?");
    stmt.bind(1, path);
    if (stmt.step()) return stmt.columnInt(0);
    return -1;
}

int64_t SymbolDatabase::upsertFile(const std::string& path,
                                   const std::string& contentHash)
{
    // Try to update first; if no row affected, insert.
    auto upd = m_db.prepare(
        "UPDATE files SET inputs_fp = CASE WHEN content_hash = ?1 THEN inputs_fp ELSE '' END, "
        "content_hash = ?1, parsed_at = ?2 WHERE path = ?3");
    upd.bind(1, contentHash)
       .bind(2, static_cast<int64_t>(std::time(nullptr)))
       .bind(3, path);
    upd.step();

    int64_t existing = fileIdFor(path);
    if (existing >= 0) return existing;

    auto ins = m_db.prepare(
        "INSERT INTO files (path, content_hash, parsed_at) VALUES (?, ?, ?)");
    ins.bind(1, path)
       .bind(2, contentHash)
       .bind(3, static_cast<int64_t>(std::time(nullptr)));
    ins.step();
    return m_db.lastInsertRowId();
}

std::string SymbolDatabase::getFileHash(const std::string& path) const
{
    auto stmt = m_db.prepare("SELECT content_hash FROM files WHERE path = ?");
    stmt.bind(1, path);
    if (stmt.step()) return stmt.columnText(0);
    return {};
}

std::optional<SymbolDatabase::StoredFile> SymbolDatabase::storedFile(const std::string& path) const
{
    auto stmt = m_db.prepare(
        "SELECT content_hash, size, mtime_ns, stat_ns, inputs_fp FROM files WHERE path = ?");
    stmt.bind(1, path);
    if (!stmt.step()) return std::nullopt;
    return StoredFile{stmt.columnText(0), stmt.columnInt(1), stmt.columnInt(2),
                      stmt.columnInt(3), stmt.columnText(4)};
}

void SymbolDatabase::clearFileRows(int64_t fileId)
{
    replaceSymbols(fileId, {});
    replaceImports(fileId, {});
    replaceInstantiations(fileId, {});
    replaceMacros(fileId, {});
    auto del = m_db.prepare("DELETE FROM diagnostics WHERE file_id = ?");
    del.bind(1, fileId);
    del.step();
    auto lint = m_db.prepare("DELETE FROM lint_files WHERE file_id = ?");
    lint.bind(1, fileId);
    lint.step();
}

void SymbolDatabase::setFileIdentity(int64_t fileId, const StoredFile& identity)
{
    auto stmt = m_db.prepare("UPDATE files SET content_hash = ?, size = ?, mtime_ns = ?, "
                             "stat_ns = ?, inputs_fp = ? WHERE id = ?");
    stmt.bind(1, identity.hash)
        .bind(2, identity.size)
        .bind(3, identity.mtimeNs)
        .bind(4, identity.statNs)
        .bind(5, identity.inputsFp)
        .bind(6, fileId);
    stmt.step();
}

std::vector<std::string> SymbolDatabase::replaceIncludeSites(
    int64_t primaryFileId, const std::string& primaryPath,
    const std::vector<IncludeSiteRecord>& sites)
{
    clearIncludeCaches();
    std::vector<std::string> previous;
    {
        auto old = m_db.prepare("SELECT f.path FROM include_sites s "
                                "JOIN files f ON f.id = s.included_file_id "
                                "WHERE s.primary_file_id = ?");
        old.bind(1, primaryFileId);
        while (old.step()) previous.push_back(old.columnText(0));
    }
    // A known file keeps its content hash (upsertFile would reset it).
    auto idOf = [&](const std::string& p) {
        if (p.empty() || p == primaryPath) return primaryFileId;
        const int64_t id = fileIdFor(p);
        return id >= 0 ? id : upsertFile(p, "");
    };
    m_db.execute("SAVEPOINT sdb");
    auto del = m_db.prepare("DELETE FROM include_sites WHERE primary_file_id = ?");
    del.bind(1, primaryFileId);
    del.step();

    auto ins = m_db.prepare("INSERT INTO include_sites "
                            "(primary_file_id, included_file_id, includer_file_id, line, scope) "
                            "VALUES (?,?,?,?,?)");
    for (const auto& s : sites) {
        ins.reset();
        ins.bind(1, primaryFileId)
           .bind(2, idOf(s.file))
           .bind(3, idOf(s.includer))
           .bind(4, s.line)
           .bind(5, s.scope);
        ins.step();
    }
    m_db.execute("RELEASE sdb");
    return previous;
}

std::vector<IncludeSiteRow> SymbolDatabase::includeSitesOf(const std::string& path) const
{
    if (auto it = m_includeSitesCache.find(path); it != m_includeSitesCache.end())
        return it->second;
    std::vector<IncludeSiteRow> rows;
    for (size_t i = 0; i <= m_attachedLibraryPaths.size(); ++i) {
        const std::string schema = i == 0 ? "" : "lib" + std::to_string(i - 1) + ".";
        auto chk = m_db.prepare("SELECT 1 FROM " + schema +
                                "sqlite_master WHERE type='table' AND name='include_sites'");
        if (!chk.step()) continue; // a library DB built before v16
        auto stmt = m_db.prepare(
            "SELECT p.path, i.path, s.line, s.scope FROM " + schema + "include_sites s "
            "JOIN " + schema + "files f ON f.id = s.included_file_id "
            "JOIN " + schema + "files p ON p.id = s.primary_file_id "
            "JOIN " + schema + "files i ON i.id = s.includer_file_id "
            "WHERE f.path = ? ORDER BY p.path, i.path, s.line");
        stmt.bind(1, path);
        while (stmt.step())
            rows.push_back({stmt.columnText(0), stmt.columnText(1),
                            static_cast<int>(stmt.columnInt(2)), stmt.columnText(3), schema});
    }
    m_includeSitesCache.emplace(path, rows);
    return rows;
}

std::vector<std::pair<int, std::string>> SymbolDatabase::includesWrittenIn(
    const std::string& includerPath) const
{
    const int64_t fid = fileIdFor(includerPath);
    if (fid < 0) return {};
    auto stmt = m_db.prepare(
        "SELECT s.line, f.path FROM include_sites s "
        "JOIN files f ON f.id = s.included_file_id "
        "JOIN files p ON p.id = s.primary_file_id "
        "WHERE s.includer_file_id = ? ORDER BY s.line, p.parsed_at DESC, p.id DESC");
    stmt.bind(1, fid);
    std::vector<std::pair<int, std::string>> out;
    while (stmt.step()) {
        const int line = static_cast<int>(stmt.columnInt(0));
        if (!out.empty() && out.back().first == line) continue;
        out.emplace_back(line, stmt.columnText(1));
    }
    return out;
}

std::vector<IncludeSiteRecord> SymbolDatabase::includeSitesOfUnit(const std::string& primaryPath) const
{
    if (auto it = m_unitSitesCache.find(primaryPath); it != m_unitSitesCache.end())
        return it->second;
    std::vector<IncludeSiteRecord> rows;
    std::set<std::string> seen;
    for (size_t i = 0; i <= m_attachedLibraryPaths.size(); ++i) {
        const std::string schema = i == 0 ? "" : "lib" + std::to_string(i - 1) + ".";
        auto chk = m_db.prepare("SELECT 1 FROM " + schema +
                                "sqlite_master WHERE type='table' AND name='include_sites'");
        if (!chk.step()) continue; // a library DB built before v16
        auto stmt = m_db.prepare(
            "SELECT f.path, i.path, s.line FROM " + schema + "include_sites s "
            "JOIN " + schema + "files f ON f.id = s.included_file_id "
            "JOIN " + schema + "files p ON p.id = s.primary_file_id "
            "JOIN " + schema + "files i ON i.id = s.includer_file_id "
            "WHERE p.path = ? ORDER BY s.rowid");
        stmt.bind(1, primaryPath);
        while (stmt.step()) {
            std::string file = stmt.columnText(0);
            if (!seen.insert(file).second) continue;
            rows.push_back({std::move(file), stmt.columnText(1),
                            static_cast<int>(stmt.columnInt(2)), ""});
        }
    }
    m_unitSitesCache.emplace(primaryPath, rows);
    return rows;
}

std::optional<IncludeSiteRow> SymbolDatabase::includeContextOf(const std::string& path) const
{
    auto sites = includeSitesOf(path);
    if (sites.empty()) return std::nullopt;
    return std::move(sites.front());
}

std::vector<MacroRow> SymbolDatabase::macrosOfUnit(const IncludeSiteRow& site,
                                                   const std::string& excludePath) const
{
    const std::string& sch = site.schema;
    auto stmt = m_db.prepare(
        "SELECT m.name, m.line, m.col, m.is_function_like, m.params, f.path, m.body, m.doc "
        "FROM " + sch + "macros m JOIN " + sch + "files f ON f.id = m.file_id "
        "WHERE f.path != ? AND (f.path = ? OR f.id IN ("
        "  SELECT fi.included_file_id FROM " + sch + "file_includes fi "
        "  JOIN " + sch + "files p ON p.id = fi.includer_file_id WHERE p.path = ?)) "
        "ORDER BY f.path, m.line");
    stmt.bind(1, excludePath).bind(2, site.primaryPath).bind(3, site.primaryPath);
    std::vector<MacroRow> rows;
    while (stmt.step()) rows.push_back(macroRowFromStmt(stmt));
    return rows;
}

std::vector<ImportRow> SymbolDatabase::importsVisibleFrom(const std::string& path) const
{
    std::vector<ImportRow> rows = importsForFile(path);
    auto site = includeContextOf(path);
    std::vector<std::string> visited = {path};
    while (site && std::find(visited.begin(), visited.end(), site->includerPath) == visited.end()) {
        const std::string& includer = site->includerPath;
        visited.push_back(includer);
        auto stmt = m_db.prepare(
            "SELECT im.pkg_name, im.item, im.is_export, im.scope FROM " + site->schema +
            "imports im JOIN " + site->schema + "files f ON f.id = im.file_id WHERE f.path = ?");
        stmt.bind(1, includer);
        while (stmt.step())
            rows.push_back({stmt.columnText(0), stmt.columnText(1), stmt.columnInt(2) != 0,
                            stmt.columnText(3)});
        if (includer == site->primaryPath) break;
        // The includer's own `include, in the same compile.
        std::optional<IncludeSiteRow> next;
        for (auto& s : includeSitesOf(includer))
            if (s.primaryPath == site->primaryPath && s.schema == site->schema) {
                next = std::move(s);
                break;
            }
        site = std::move(next);
    }
    return rows;
}

bool SymbolDatabase::isPackage(const std::string& scope) const
{
    if (scope.empty() || scope.find("::") != std::string::npos) return false;
    for (const auto& r : findSymbolsByName(scope))
        if (r.kind == "Package" && r.scope.empty()) return true;
    return false;
}

std::vector<std::string> SymbolDatabase::allFilePaths() const
{
    auto stmt = m_db.prepare("SELECT path FROM files");
    std::vector<std::string> paths;
    while (stmt.step())
        paths.push_back(stmt.columnText(0));
    return paths;
}

std::vector<std::string> SymbolDatabase::libraryFilePaths() const
{
    std::set<std::string> seen;
    std::vector<std::string> paths;
    for (size_t i = 0; i < m_attachedLibraryPaths.size(); ++i) {
        auto stmt = m_db.prepare("SELECT path FROM lib" + std::to_string(i) + ".files ORDER BY id");
        while (stmt.step()) {
            std::string path = stmt.columnText(0);
            if (seen.insert(path).second) paths.push_back(std::move(path));
        }
    }
    return paths;
}

void SymbolDatabase::replaceSymbols(int64_t fileId,
                                    const std::vector<ParseRecord>& records)
{
    m_db.execute("SAVEPOINT sdb");
    auto del = m_db.prepare("DELETE FROM symbols WHERE file_id = ?");
    del.bind(1, fileId);
    del.step();

    auto ins = m_db.prepare(
        "INSERT INTO symbols "
        "(file_id,kind,name,line,col,parent,detail,end_line,scope,access,end_col,is_static,"
        "type_params,type_args,implements,is_rand) "
        "VALUES (?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?)");
    for (const auto& r : records) {
        ins.reset();
        ins.bind(1, fileId)
           .bind(2, kindStr(r.kind))
           .bind(3, r.name)
           .bind(4, r.line)
           .bind(5, r.column)
           .bind(6, r.parent)
           .bind(7, r.detail)
           .bind(8, r.endLine)
           .bind(9, r.scope)
           .bind(10, r.access)
           .bind(11, r.endCol)
           .bind(12, r.isStatic ? 1 : 0)
           .bind(13, r.typeParams)
           .bind(14, r.typeArgs)
           .bind(15, r.implements)
           .bind(16, r.isRand ? 1 : 0);
        ins.step();
    }

    auto delDocs = m_db.prepare("DELETE FROM symbol_docs WHERE file_id = ?");
    delDocs.bind(1, fileId);
    delDocs.step();
    auto insDoc = m_db.prepare(
        "INSERT OR REPLACE INTO symbol_docs (file_id, line, col, doc) VALUES (?,?,?,?)");
    for (const auto& r : records) {
        if (r.doc.empty()) continue;
        insDoc.reset();
        insDoc.bind(1, fileId).bind(2, r.line).bind(3, r.column).bind(4, r.doc);
        insDoc.step();
    }
    m_db.execute("RELEASE sdb");
}

std::string SymbolDatabase::docFor(const SymbolRow& sym) const
{
    for (size_t i = 0; i <= m_attachedLibraryPaths.size(); ++i) {
        const std::string schema = i == 0 ? "main" : "lib" + std::to_string(i - 1);
        if (i > 0) {
            auto chk = m_db.prepare("SELECT 1 FROM " + schema +
                                    ".sqlite_master WHERE type='table' AND name='symbol_docs'");
            if (!chk.step()) continue; // built before schema v11
        }
        auto stmt = m_db.prepare("SELECT d.doc FROM " + schema + ".symbol_docs d JOIN " + schema +
                                 ".files f ON f.id = d.file_id "
                                 "WHERE f.path = ? AND d.line = ? AND d.col = ?");
        stmt.bind(1, sym.filePath).bind(2, sym.line).bind(3, sym.col);
        if (stmt.step()) return stmt.columnText(0);
    }
    return "";
}

std::unordered_map<std::string, std::string> SymbolDatabase::memberAccess(
    const std::string& scope) const
{
    std::unordered_map<std::string, std::string> access;
    for (size_t i = 0; i <= m_attachedLibraryPaths.size(); ++i) {
        const std::string schema = i == 0 ? "main" : "lib" + std::to_string(i - 1);
        if (i > 0) {
            auto chk = m_db.prepare("SELECT 1 FROM pragma_table_info('symbols', '" + schema +
                                    "') WHERE name = 'access'");
            if (!chk.step()) continue; // built before schema v13
        }
        auto stmt = m_db.prepare("SELECT name, access FROM " + schema +
                                 ".symbols WHERE scope = ? AND access <> ''");
        stmt.bind(1, scope);
        while (stmt.step()) access.emplace(stmt.columnText(0), stmt.columnText(1));
    }
    return access;
}

namespace {
std::string randKey(const std::string& path, int64_t line, int64_t col, const std::string& name)
{
    return path + '\n' + std::to_string(line) + ':' + std::to_string(col) + ':' + name;
}
} // namespace

bool SymbolDatabase::isRandMember(const SymbolRow& row) const
{
    // Typing resolves many signals (plan.md §6.70 S4): the project's own row
    // is one indexed lookup; a library's comes from a set loaded once.
    {
        auto stmt = m_db.prepare("SELECT s.is_rand FROM symbols s JOIN files f ON f.id = s.file_id "
                                 "WHERE f.path = ? AND s.line = ? AND s.col = ? AND s.name = ? "
                                 "LIMIT 1");
        stmt.bind(1, row.filePath).bind(2, row.line).bind(3, row.col).bind(4, row.name);
        if (stmt.step()) return stmt.columnInt(0) != 0;
    }
    const size_t n = m_attachedLibraryPaths.size();
    if (m_libRandKeys.size() != n) {
        m_libRandKeys.assign(n, {});
        for (size_t i = 0; i < n; ++i) {
            const std::string schema = "lib" + std::to_string(i);
            auto chk = m_db.prepare("SELECT 1 FROM pragma_table_info('symbols', '" + schema +
                                    "') WHERE name = 'is_rand'");
            if (!chk.step()) continue; // built before schema v29
            auto stmt = m_db.prepare("SELECT f.path, s.line, s.col, s.name FROM " + schema +
                                     ".symbols s JOIN " + schema +
                                     ".files f ON f.id = s.file_id WHERE s.is_rand <> 0");
            while (stmt.step())
                m_libRandKeys[i].insert(randKey(stmt.columnText(0), stmt.columnInt(1),
                                                stmt.columnInt(2), stmt.columnText(3)));
        }
    }
    const std::string key = randKey(row.filePath, row.line, row.col, row.name);
    for (const auto& keys : m_libRandKeys)
        if (keys.count(key)) return true;
    return false;
}

std::unordered_set<std::string> SymbolDatabase::staticMembers(const std::string& scope) const
{
    std::unordered_set<std::string> names;
    for (size_t i = 0; i <= m_attachedLibraryPaths.size(); ++i) {
        const std::string schema = i == 0 ? "main" : "lib" + std::to_string(i - 1);
        bool known = true;
        if (i > 0) {
            auto chk = m_db.prepare("SELECT 1 FROM pragma_table_info('symbols', '" + schema +
                                    "') WHERE name = 'is_static'");
            known = chk.step(); // built before schema v24: every member counts
        }
        auto stmt = m_db.prepare("SELECT name FROM " + schema + ".symbols WHERE scope = ?" +
                                 (known ? " AND is_static = 1" : ""));
        stmt.bind(1, scope);
        while (stmt.step()) names.insert(stmt.columnText(0));
    }
    return names;
}

SymbolDatabase::TypeArgs SymbolDatabase::typeArgsOf(const SymbolRow& row) const
{
    for (size_t i = 0; i <= m_attachedLibraryPaths.size(); ++i) {
        const std::string schema = i == 0 ? "main" : "lib" + std::to_string(i - 1);
        if (i > 0) {
            auto chk = m_db.prepare("SELECT 1 FROM pragma_table_info('symbols', '" + schema +
                                    "') WHERE name = 'type_args'");
            if (!chk.step()) continue; // built before schema v25
        }
        auto stmt = m_db.prepare("SELECT s.type_params, s.type_args FROM " + schema +
                                 ".symbols s JOIN " + schema +
                                 ".files f ON f.id = s.file_id "
                                 "WHERE f.path = ? AND s.line = ? AND s.col = ? AND s.name = ? "
                                 "AND s.kind = ? LIMIT 1");
        stmt.bind(1, row.filePath).bind(2, row.line).bind(3, row.col).bind(4, row.name).bind(5, row.kind);
        if (stmt.step()) return {stmt.columnText(0), stmt.columnText(1)};
    }
    return {};
}

namespace {
// A Class row's base (detail) then its '\x1F'-joined implements entries.
std::vector<std::string> splitSupertypes(const std::string& base, const std::string& implements)
{
    std::vector<std::string> out;
    if (!base.empty()) out.push_back(base);
    for (size_t start = 0; start < implements.size();) {
        size_t sep = implements.find('\x1F', start);
        if (sep == std::string::npos) sep = implements.size();
        if (sep > start) out.push_back(implements.substr(start, sep - start));
        start = sep + 1;
    }
    return out;
}
} // namespace

namespace {
std::string lastSegment(const std::string& t)
{
    const auto sep = t.rfind("::");
    return sep == std::string::npos ? t : t.substr(sep + 2);
}
} // namespace

// `name` empty: every Class row with a supertype.
// `shadow[i]`: library arm i's §6.68 clause (SymbolDatabase::shadowClause).
static std::vector<SymbolDatabase::ClassCandidate> classCandidates(
    Database& db, const std::vector<std::string>& shadow, const std::string& name)
{
    const size_t attached = shadow.size();
    std::vector<SymbolDatabase::ClassCandidate> out;
    for (size_t i = 0; i <= attached; ++i) {
        const std::string schema = i == 0 ? "main" : "lib" + std::to_string(i - 1);
        bool hasImplements = true;
        if (i > 0) {
            auto chk = db.prepare("SELECT 1 FROM pragma_table_info('symbols', '" + schema +
                                  "') WHERE name = 'implements'");
            hasImplements = chk.step(); // built before schema v28
        }
        // instr() rather than LIKE: `_` is a LIKE wildcard, and names have it.
        const std::string cond =
            name.empty() ? std::string("(s.detail <> ''") + (hasImplements ? " OR s.implements <> ''" : "") + ")"
                         : std::string("(instr(s.detail, ?1) > 0") +
                               (hasImplements ? " OR instr(s.implements, ?1) > 0" : "") + ")";
        auto stmt = db.prepare(
            "SELECT s.id,s.kind,s.name,s.line,s.col,s.parent,s.detail,s.end_line,s.scope,f.path," +
            std::string(hasImplements ? "s.implements" : "''") + " FROM " + schema +
            ".symbols s JOIN " + schema + ".files f ON f.id = s.file_id "
            "WHERE s.kind = 'Class' AND " + cond + (i > 0 ? shadow[i - 1] : std::string()));
        if (!name.empty()) stmt.bind(1, name);
        while (stmt.step()) {
            SymbolDatabase::ClassCandidate c{rowFromStmt(stmt),
                                             splitSupertypes(stmt.columnText(6), stmt.columnText(10))};
            if (!name.empty() &&
                std::none_of(c.supertypes.begin(), c.supertypes.end(),
                             [&](const std::string& t) { return lastSegment(t) == name; }))
                continue;
            out.push_back(std::move(c));
        }
    }
    return out;
}

std::vector<SymbolDatabase::ClassCandidate> SymbolDatabase::classesNamingSupertype(
    const std::string& name) const
{
    if (name.empty()) return {};
    return classCandidates(m_db, shadowClauses(), name);
}

std::vector<SymbolDatabase::ClassCandidate> SymbolDatabase::classesWithSupertypes() const
{
    return classCandidates(m_db, shadowClauses(), {});
}

std::vector<std::string> SymbolDatabase::supertypeNamesOf(const SymbolRow& row) const
{
    for (size_t i = 0; i <= m_attachedLibraryPaths.size(); ++i) {
        const std::string schema = i == 0 ? "main" : "lib" + std::to_string(i - 1);
        if (i > 0) {
            auto chk = m_db.prepare("SELECT 1 FROM pragma_table_info('symbols', '" + schema +
                                    "') WHERE name = 'implements'");
            if (!chk.step()) {
                // Built before schema v28: only the base is known.
                auto stmt = m_db.prepare("SELECT 1 FROM " + schema + ".symbols s JOIN " + schema +
                                         ".files f ON f.id = s.file_id WHERE f.path = ? AND "
                                         "s.line = ? AND s.col = ? AND s.name = ? AND s.kind = 'Class'");
                stmt.bind(1, row.filePath).bind(2, row.line).bind(3, row.col).bind(4, row.name);
                if (stmt.step()) return splitSupertypes(row.detail, "");
                continue;
            }
        }
        auto stmt = m_db.prepare("SELECT s.implements FROM " + schema + ".symbols s JOIN " +
                                 schema + ".files f ON f.id = s.file_id "
                                 "WHERE f.path = ? AND s.line = ? AND s.col = ? AND s.name = ? "
                                 "AND s.kind = 'Class' LIMIT 1");
        stmt.bind(1, row.filePath).bind(2, row.line).bind(3, row.col).bind(4, row.name);
        if (stmt.step()) return splitSupertypes(row.detail, stmt.columnText(0));
    }
    return splitSupertypes(row.detail, "");
}

void SymbolDatabase::replaceDiagnostics(int64_t fileId, const std::vector<svfront::ParseError>& errors,
                                        const std::vector<std::string>& subjects,
                                        const std::string& source)
{
    m_db.execute("SAVEPOINT sdb");
    auto del = m_db.prepare("DELETE FROM diagnostics WHERE file_id = ? AND source = ?");
    del.bind(1, fileId).bind(2, source);
    del.step();
    auto ins = m_db.prepare(
        "INSERT INTO diagnostics (file_id,line,col,message,source,subject,severity,end_col) "
        "VALUES (?,?,?,?,?,?,?,?)");
    for (size_t i = 0; i < errors.size(); ++i) {
        const auto& e = errors[i];
        ins.reset();
        ins.bind(1, fileId)
            .bind(2, e.line)
            .bind(3, e.column)
            .bind(4, e.message)
            .bind(5, source)
            .bind(6, i < subjects.size() ? subjects[i] : std::string{})
            .bind(7, e.severity)
            .bind(8, e.endColumn);
        ins.step();
    }
    m_db.execute("RELEASE sdb");
}

void SymbolDatabase::replaceDiagnostics(int64_t fileId,
                                        const std::vector<svfront::ParseError>& errors,
                                        const std::string& source)
{
    m_db.execute("SAVEPOINT sdb");
    auto del = m_db.prepare("DELETE FROM diagnostics WHERE file_id = ? AND source = ?");
    del.bind(1, fileId).bind(2, source);
    del.step();

    auto ins = m_db.prepare(
        "INSERT INTO diagnostics (file_id,line,col,message,source,severity,end_col) "
        "VALUES (?,?,?,?,?,?,?)");
    for (const auto& e : errors) {
        ins.reset();
        ins.bind(1, fileId)
           .bind(2, e.line)
           .bind(3, e.column)
           .bind(4, e.message)
           .bind(5, source)
           .bind(6, e.severity)
           .bind(7, e.endColumn);
        ins.step();
    }
    m_db.execute("RELEASE sdb");
}

void SymbolDatabase::replaceImports(int64_t fileId,
                                    const std::vector<ImportRecord>& imports)
{
    m_db.execute("SAVEPOINT sdb");
    auto del = m_db.prepare("DELETE FROM imports WHERE file_id = ?");
    del.bind(1, fileId);
    del.step();

    auto ins = m_db.prepare(
        "INSERT INTO imports (file_id, pkg_name, item, is_export, scope) VALUES (?,?,?,?,?)");
    for (const auto& imp : imports) {
        ins.reset();
        ins.bind(1, fileId)
           .bind(2, imp.pkgName)
           .bind(3, imp.item)
           .bind(4, imp.isExport ? 1 : 0)
           .bind(5, imp.scope);
        ins.step();
    }
    m_db.execute("RELEASE sdb");
}

namespace {
constexpr char kMacroParamSep = '\x1f';

// A LIKE pattern matching names that start with `prefix` literally, for use
// with `ESCAPE '\'` -- '_' is common in SystemVerilog names.
std::string likePrefixPattern(const std::string& prefix)
{
    std::string out;
    for (char c : prefix) {
        if (c == '\\' || c == '%' || c == '_') out += '\\';
        out += c;
    }
    return out + "%";
}
}

void SymbolDatabase::replaceMacros(int64_t fileId, const std::vector<svfront::MacroRecord>& macros)
{
    m_db.execute("SAVEPOINT sdb");
    auto del = m_db.prepare("DELETE FROM macros WHERE file_id = ?");
    del.bind(1, fileId);
    del.step();

    auto ins = m_db.prepare(
        "INSERT INTO macros (file_id, name, line, col, is_function_like, params, body, doc) "
        "VALUES (?,?,?,?,?,?,?,?)");
    for (const auto& m : macros) {
        std::string params;
        for (size_t i = 0; i < m.params.size(); ++i) {
            if (i > 0) params += kMacroParamSep;
            params += m.params[i];
            if (i < m.defaults.size() && m.defaults[i]) params += "=" + *m.defaults[i];
        }
        ins.reset();
        ins.bind(1, fileId)
           .bind(2, m.name)
           .bind(3, m.line)
           .bind(4, m.column)
           .bind(5, m.isFunctionLike ? 1 : 0)
           .bind(6, params)
           .bind(7, m.body)
           .bind(8, m.doc);
        ins.step();
    }
    m_db.execute("RELEASE sdb");
}

std::vector<MacroRow> SymbolDatabase::findMacros(const std::string& name) const
{
    auto rows = queryMacros("m.name = ?", name);
    std::stable_sort(rows.begin(), rows.end(), [](const MacroRow& a, const MacroRow& b) {
        return a.filePath != b.filePath ? a.filePath < b.filePath : a.line < b.line;
    });
    return rows;
}

std::vector<MacroRow> SymbolDatabase::findMacrosByNamePrefix(const std::string& prefix) const
{
    auto rows = queryMacros("m.name LIKE ? ESCAPE '\\'", likePrefixPattern(prefix));
    std::stable_sort(rows.begin(), rows.end(), [](const MacroRow& a, const MacroRow& b) {
        if (a.name != b.name) return a.name < b.name;
        return a.filePath != b.filePath ? a.filePath < b.filePath : a.line < b.line;
    });
    return rows;
}

std::vector<MacroRow> SymbolDatabase::queryMacros(const std::string& cond,
                                                  const std::string& bindValue) const
{
    auto select = [](const std::string& bodyCol, const std::string& docCol) {
        return "SELECT m.name, m.line, m.col, m.is_function_like, m.params, f.path, " + bodyCol +
               ", " + docCol + " FROM ";
    };
    std::string sql = select("m.body", "m.doc") +
        "macros m JOIN files f ON f.id = m.file_id WHERE " + cond;
    int binds = 1;
    for (size_t i = 0; i < m_attachedLibraryPaths.size(); ++i) {
        const std::string alias = "lib" + std::to_string(i);
        auto chk = m_db.prepare("SELECT sql FROM " + alias +
                                ".sqlite_master WHERE type='table' AND name='macros'");
        if (!chk.step()) continue; // schema < 9: no macros table
        const std::string ddl = chk.columnText(0);
        const bool hasBody = ddl.find("body") != std::string::npos;
        const bool hasDoc  = ddl.find("doc") != std::string::npos;
        sql += " UNION ALL " + select(hasBody ? "m.body" : "''", hasDoc ? "m.doc" : "''") + alias + ".macros m JOIN " +
               alias + ".files f ON f.id = m.file_id WHERE " + cond;
        ++binds;
    }

    auto stmt = m_db.prepare(sql);
    for (int i = 1; i <= binds; ++i) stmt.bind(i, bindValue);

    std::vector<MacroRow> rows;
    while (stmt.step()) rows.push_back(macroRowFromStmt(stmt));
    return rows;
}

// Columns: name, line, col, is_function_like, params, path, body, doc.
MacroRow SymbolDatabase::macroRowFromStmt(Database::Statement& stmt)
{
    MacroRow row{stmt.columnText(0), static_cast<int>(stmt.columnInt(1)),
                 static_cast<int>(stmt.columnInt(2)), stmt.columnInt(3) != 0,
                 {}, {}, stmt.columnText(5), stmt.columnText(6), stmt.columnText(7)};
    const std::string params = stmt.columnText(4);
    if (row.isFunctionLike && !params.empty()) {
        for (size_t start = 0;;) {
            size_t sep = params.find(kMacroParamSep, start);
            std::string p = params.substr(start, sep == std::string::npos ? std::string::npos
                                                                          : sep - start);
            size_t eq = p.find('=');
            row.params.push_back(p.substr(0, eq));
            row.defaults.push_back(eq == std::string::npos
                                       ? std::nullopt
                                       : std::optional<std::string>(p.substr(eq + 1)));
            if (sep == std::string::npos) break;
            start = sep + 1;
        }
    }
    return row;
}

std::vector<SymbolRow> SymbolDatabase::firstPortSet(std::vector<SymbolRow> ports)
{
    std::sort(ports.begin(), ports.end(), [](const SymbolRow& a, const SymbolRow& b) {
        if (a.filePath != b.filePath) return a.filePath < b.filePath;
        return a.line != b.line ? a.line < b.line : a.col < b.col;
    });
    std::vector<SymbolRow> first;
    for (auto& p : ports) {
        const bool repeated = std::any_of(first.begin(), first.end(),
                                          [&](const SymbolRow& q) { return q.name == p.name; });
        if (repeated) break;
        first.push_back(std::move(p));
    }
    return first;
}

std::vector<SymbolRow> SymbolDatabase::portsOf(const std::string& scope) const
{
    auto byScope = portsOfScopes({scope});
    auto it = byScope.find(scope);
    return it == byScope.end() ? std::vector<SymbolRow>{} : std::move(it->second);
}

std::vector<SymbolRow> SymbolDatabase::rowsOfKindInScopes(const std::string& kind,
                                                          std::vector<std::string> scopes) const
{
    std::sort(scopes.begin(), scopes.end());
    scopes.erase(std::unique(scopes.begin(), scopes.end()), scopes.end());

    // Each value is bound once per attached DB: stay well under SQLite's
    // host-parameter limit (999 on older builds).
    const size_t perDb = 899 / (1 + m_attachedLibraryPaths.size()); // kind + scopes
    const size_t chunk = perDb > 1 ? perDb - 1 : 1;
    std::vector<SymbolRow> rows;
    for (size_t start = 0; start < scopes.size(); start += chunk) {
        const size_t n = std::min(chunk, scopes.size() - start);
        std::string cond = "s.kind = ? AND s.scope IN (";
        for (size_t i = 0; i < n; ++i) cond += i ? ",?" : "?";
        cond += ")";
        std::vector<std::string> binds{kind};
        binds.insert(binds.end(), scopes.begin() + start, scopes.begin() + start + n);
        auto part = queryAcrossAttachedDbs(cond, binds);
        rows.insert(rows.end(), std::make_move_iterator(part.begin()),
                    std::make_move_iterator(part.end()));
    }
    return rows;
}

std::unordered_map<std::string, std::vector<SymbolRow>> SymbolDatabase::portsOfScopes(
    const std::vector<std::string>& scopes) const
{
    std::unordered_map<std::string, std::vector<SymbolRow>> raw;
    for (auto& row : rowsOfKindInScopes("Port", scopes)) {
        std::string scope = row.scope;
        raw[std::move(scope)].push_back(std::move(row));
    }
    for (auto& [scope, ports] : raw) ports = firstPortSet(std::move(ports));
    return raw;
}

std::unordered_set<std::string> SymbolDatabase::scopesWithTypeParameters(
    const std::vector<std::string>& scopes) const
{
    std::unordered_set<std::string> out;
    for (auto& row : rowsOfKindInScopes("TypeParameter", scopes)) out.insert(std::move(row.scope));
    return out;
}

std::vector<ImportRow> SymbolDatabase::importsForFile(const std::string& path) const
{
    const int64_t fid = fileIdFor(path);
    return fid < 0 ? std::vector<ImportRow>{} : importsForFileId(fid);
}

std::vector<ImportRow> SymbolDatabase::importsForFileId(int64_t fileId) const
{
    auto stmt = m_db.prepare(
        "SELECT pkg_name, item, is_export, scope FROM imports WHERE file_id = ?");
    stmt.bind(1, fileId);
    std::vector<ImportRow> rows;
    while (stmt.step())
        rows.push_back({stmt.columnText(0), stmt.columnText(1), stmt.columnInt(2) != 0,
                        stmt.columnText(3)});
    return rows;
}

void SymbolDatabase::replaceInstantiations(int64_t fileId,
                                           const std::vector<InstantiationRecord>& insts)
{
    m_db.execute("SAVEPOINT sdb");
    auto del = m_db.prepare("DELETE FROM instantiations WHERE file_id = ?");
    del.bind(1, fileId);
    del.step();

    auto ins = m_db.prepare(
        "INSERT INTO instantiations (file_id, type_name, inst_name, line, conditional) "
        "VALUES (?,?,?,?,?)");
    for (const auto& inst : insts) {
        ins.reset();
        ins.bind(1, fileId)
           .bind(2, inst.typeName)
           .bind(3, inst.instName)
           .bind(4, inst.line)
           .bind(5, inst.conditional ? 1 : 0);
        ins.step();
    }
    m_db.execute("RELEASE sdb");
}

void SymbolDatabase::replaceBinds(int64_t fileId, const std::vector<BindRecord>& binds)
{
    m_db.execute("SAVEPOINT sdb");
    auto del = m_db.prepare("DELETE FROM binds WHERE file_id = ?");
    del.bind(1, fileId);
    del.step();
    auto ins = m_db.prepare(
        "INSERT INTO binds (file_id, line, col, end_line, end_col, scope, target, target_line, "
        "target_col, instance_form, target_instances, inst_type, inst_name, inst_line, inst_col) "
        "VALUES (?,?,?,?,?,?,?,?,?,?,?,?,?,?,?)");
    for (const auto& b : binds) {
        std::string instances;
        for (size_t i = 0; i < b.targetInstances.size(); ++i)
            instances += (i ? "\x1F" : "") + b.targetInstances[i];
        ins.reset();
        ins.bind(1, fileId).bind(2, b.line).bind(3, b.column).bind(4, b.endLine)
           .bind(5, b.endColumn).bind(6, b.scope).bind(7, b.target).bind(8, b.targetLine)
           .bind(9, b.targetColumn).bind(10, b.instanceForm ? 1 : 0).bind(11, instances)
           .bind(12, b.instType).bind(13, b.instName).bind(14, b.instLine).bind(15, b.instColumn);
        ins.step();
    }
    m_db.execute("RELEASE sdb");
    m_bindFiles.reset();
}

namespace {
constexpr const char* kBindColumns =
    "b.file_id, f.path, b.line, b.col, b.end_line, b.end_col, b.scope, b.target, b.target_line, "
    "b.target_col, b.instance_form, b.target_instances, b.inst_type, b.inst_name, b.inst_line, "
    "b.inst_col";

BindRow bindRowFrom(Database::Statement& q)
{
    BindRow r;
    r.fileId   = q.columnInt(0);
    r.filePath = q.columnText(1);
    auto& b = r.bind;
    b.line = static_cast<int>(q.columnInt(2));
    b.column = static_cast<int>(q.columnInt(3));
    b.endLine = static_cast<int>(q.columnInt(4));
    b.endColumn = static_cast<int>(q.columnInt(5));
    b.scope = q.columnText(6);
    b.target = q.columnText(7);
    b.targetLine = static_cast<int>(q.columnInt(8));
    b.targetColumn = static_cast<int>(q.columnInt(9));
    b.instanceForm = q.columnInt(10) != 0;
    const std::string instances = q.columnText(11);
    for (size_t start = 0; !instances.empty();) {
        const size_t sep = instances.find('\x1F', start);
        b.targetInstances.push_back(instances.substr(start, sep - start));
        if (sep == std::string::npos) break;
        start = sep + 1;
    }
    b.instType = q.columnText(12);
    b.instName = q.columnText(13);
    b.instLine = static_cast<int>(q.columnInt(14));
    b.instColumn = static_cast<int>(q.columnInt(15));
    return r;
}
} // namespace

std::optional<BindRow> SymbolDatabase::bindAt(const std::string& path, SrcPos at) const
{
    if (!bindFiles().count(path)) return std::nullopt;
    auto q = m_db.prepare(std::string("SELECT ") + kBindColumns +
                          " FROM binds b JOIN files f ON f.id = b.file_id WHERE f.path = ?1 "
                          "AND (b.line < ?2 OR (b.line = ?2 AND b.col <= ?3)) "
                          "AND (b.end_line > ?2 OR (b.end_line = ?2 AND b.end_col >= ?3)) "
                          "ORDER BY b.line DESC LIMIT 1");
    q.bind(1, path).bind(2, at.line).bind(3, at.col);
    if (!q.step()) return std::nullopt;
    return bindRowFrom(q);
}

std::vector<BindRow> SymbolDatabase::allBinds() const
{
    std::vector<BindRow> out;
    if (!hasBinds()) return out;
    auto q = m_db.prepare(std::string("SELECT ") + kBindColumns +
                          " FROM binds b JOIN files f ON f.id = b.file_id ORDER BY f.path, b.line");
    while (q.step()) out.push_back(bindRowFrom(q));
    return out;
}

std::optional<SymbolRow> SymbolDatabase::designUnitNamed(const std::string& name,
                                                         const std::string& preferPath) const
{
    std::optional<SymbolRow> best;
    for (auto& r : findSymbolsByName(name)) {
        if ((r.kind != "Module" && r.kind != "Interface" && r.kind != "Program") ||
            !r.scope.empty())
            continue;
        if (!best || (r.filePath == preferPath && best->filePath != preferPath))
            best = std::move(r);
    }
    return best;
}

std::optional<SymbolRow> SymbolDatabase::bindTargetUnit(const BindRow& bind,
                                                        const std::string& preferPath) const
{
    const auto& b = bind.bind;
    if (b.target.empty()) return std::nullopt;
    if (!b.instanceForm)
        if (auto unit = designUnitNamed(b.target, preferPath)) return unit;
    std::vector<std::string> segs;
    for (size_t start = 0;;) {
        const size_t dot = b.target.find('.', start);
        std::string seg = b.target.substr(start, dot == std::string::npos ? dot : dot - start);
        if (const size_t br = seg.find('['); br != std::string::npos) seg.resize(br);
        segs.push_back(std::move(seg));
        if (dot == std::string::npos) break;
        start = dot + 1;
    }
    // An Instance row's type: its detail's last layer.
    auto instanceType = [&](const std::string& scope,
                            const std::string& name) -> std::optional<SymbolRow> {
        for (const auto& r : findSymbolsInScope(scope, name)) {
            if (r.kind != "Instance") continue;
            const size_t colon = r.detail.rfind(':');
            return designUnitNamed(colon == std::string::npos ? r.detail
                                                              : r.detail.substr(colon + 1),
                                   preferPath);
        }
        return std::nullopt;
    };
    std::optional<SymbolRow> unit;
    if (segs.size() > 1) unit = designUnitNamed(segs[0], preferPath);
    if (!unit) unit = instanceType(b.scope, segs[0]);
    for (size_t i = 1; unit && i < segs.size(); ++i)
        unit = instanceType(unit->scope.empty() ? unit->name : unit->scope + "::" + unit->name,
                            segs[i]);
    return unit;
}

bool SymbolDatabase::hasDiagnosticsFrom(const std::string& source) const
{
    auto q = m_db.prepare("SELECT 1 FROM diagnostics WHERE source = ? LIMIT 1");
    q.bind(1, source);
    return q.step();
}

const std::unordered_set<std::string>& SymbolDatabase::bindFiles() const
{
    if (!m_bindFiles) {
        m_bindFiles.emplace();
        auto q = m_db.prepare(
            "SELECT DISTINCT f.path FROM binds b JOIN files f ON f.id = b.file_id");
        while (q.step()) m_bindFiles->insert(q.columnText(0));
    }
    return *m_bindFiles;
}

bool SymbolDatabase::hasBinds() const
{
    return !bindFiles().empty();
}

std::string SymbolDatabase::designUnitDeclaredSql(const std::string& nameExpr) const
{
    auto in = [&](const std::string& schema, const std::string& shadow) {
        return "EXISTS (SELECT 1 FROM " + schema + ".symbols s JOIN " + schema +
               ".files f ON f.id = s.file_id WHERE s.name = " + nameExpr +
               " AND s.kind IN ('Module','Interface','Program')" + shadow + ")";
    };
    std::string sql = in("main", "");
    for (size_t i = 0; i < m_attachedLibraryPaths.size(); ++i)
        sql += " OR " + in("lib" + std::to_string(i), shadowClause(i));
    return sql;
}

std::vector<std::string> SymbolDatabase::unresolvedInstantiatedTypeNames() const
{
    auto stmt = m_db.prepare("SELECT DISTINCT i.type_name FROM instantiations i WHERE NOT (" +
                             designUnitDeclaredSql("i.type_name") + ")");
    std::vector<std::string> names;
    while (stmt.step()) names.push_back(stmt.columnText(0));
    return names;
}

std::vector<InstantiationRow> SymbolDatabase::instantiationsOfType(
    const std::string& typeName) const
{
    auto stmt = m_db.prepare(
        "SELECT i.file_id, f.path, i.line, i.conditional FROM instantiations i "
        "JOIN files f ON f.id = i.file_id WHERE i.type_name = ?");
    stmt.bind(1, typeName);
    std::vector<InstantiationRow> rows;
    while (stmt.step())
        rows.push_back({stmt.columnInt(0), stmt.columnText(1),
                        static_cast<int>(stmt.columnInt(2)), stmt.columnInt(3) != 0});
    return rows;
}

svfront::ParseError unresolvedInstantiationDiagnostic(const std::string& typeName, int line,
                                             bool conditional)
{
    std::string message = "Unresolved instantiation of '" + typeName +
                          "': not found in project files, -v library files, or -y library "
                          "directories.";
    if (!conditional) return {line, 0, std::move(message)};
    message += " It is in a conditional generate branch, which may not be elaborated.";
    svfront::ParseError e{line, 0, std::move(message)};
    e.severity = 2;
    return e;
}

void SymbolDatabase::appendDiagnostics(int64_t fileId, const std::vector<svfront::ParseError>& extra,
                                       const std::string& source, const std::string& subject)
{
    m_db.execute("SAVEPOINT sdb");
    auto ins = m_db.prepare("INSERT INTO diagnostics "
                            "(file_id,line,col,message,source,subject,severity,end_col) "
                            "VALUES (?,?,?,?,?,?,?,?)");
    for (const auto& e : extra) {
        ins.reset();
        ins.bind(1, fileId)
           .bind(2, e.line)
           .bind(3, e.column)
           .bind(4, e.message)
           .bind(5, source)
           .bind(6, subject)
           .bind(7, e.severity)
           .bind(8, e.endColumn);
        ins.step();
    }
    m_db.execute("RELEASE sdb");
}

void SymbolDatabase::clearDiagnostics(const std::string& source)
{
    auto del = m_db.prepare("DELETE FROM diagnostics WHERE source = ?");
    del.bind(1, source);
    del.step();
}

std::vector<SubjectDiagnosticRow> SymbolDatabase::diagnosticsFromSource(
    const std::string& source) const
{
    auto q = m_db.prepare("SELECT d.file_id, f.path, d.line, d.col, d.subject, d.message "
                          "FROM diagnostics d JOIN files f ON f.id = d.file_id "
                          "WHERE d.source = ? ORDER BY f.path, d.line, d.col");
    q.bind(1, source);
    std::vector<SubjectDiagnosticRow> rows;
    while (q.step())
        rows.push_back({q.columnInt(0), q.columnText(1), static_cast<int>(q.columnInt(2)),
                        static_cast<int>(q.columnInt(3)), q.columnText(4), q.columnText(5)});
    return rows;
}

void SymbolDatabase::clearDiagnostics(const std::string& source,
                                      const std::vector<std::string>& paths)
{
    if (paths.empty()) return;
    std::string ph;
    for (size_t i = 0; i < paths.size(); ++i) ph += i ? ",?" : "?";
    auto del = m_db.prepare("DELETE FROM diagnostics WHERE source = ? AND file_id IN "
                            "(SELECT id FROM files WHERE path IN (" + ph + "))");
    int idx = 1;
    del.bind(idx++, source);
    for (const auto& p : paths) del.bind(idx++, p);
    del.step();
}

bool SymbolDatabase::deleteDiagnostic(int64_t fileId, int line, int col, const std::string& source)
{
    auto del = m_db.prepare(
        "DELETE FROM diagnostics WHERE file_id = ? AND line = ? AND col = ? AND source = ?");
    del.bind(1, fileId).bind(2, line).bind(3, col).bind(4, source);
    del.step();
    return m_db.changes() > 0;
}

std::vector<svfront::ParseError> SymbolDatabase::refreshLibraryDiagnostics(int64_t fileId)
{
    std::vector<std::string> tagged; // the module names
    {
        auto q = m_db.prepare(
            "SELECT DISTINCT subject FROM diagnostics "
            "WHERE file_id = ? AND source = 'library'");
        q.bind(1, fileId);
        while (q.step()) tagged.push_back(q.columnText(0));
    }
    if (tagged.empty()) return {};

    m_db.execute("SAVEPOINT sdb");
    auto del = m_db.prepare("DELETE FROM diagnostics WHERE file_id = ? AND source = 'library'");
    del.bind(1, fileId);
    del.step();

    std::vector<svfront::ParseError> kept;
    auto declared = m_db.prepare("SELECT 1 WHERE " + designUnitDeclaredSql("?1"));
    auto lines = m_db.prepare("SELECT line, conditional FROM instantiations "
                              "WHERE file_id = ? AND type_name = ? ORDER BY line");
    auto ins = m_db.prepare(
        "INSERT INTO diagnostics (file_id,line,col,message,source,subject,severity) "
        "VALUES (?,?,?,?,'library',?,?)");
    // A design protected code may declare (plan.md §6.41): a note, or none.
    const auto hidden =
        protectedRegionReaching(protectedRegions(), ProtectedReach::Design, "", {0, 0});
    for (const auto& typeName : tagged) {
        declared.reset();
        declared.bind(1, typeName);
        if (declared.step()) continue;
        lines.reset();
        lines.bind(1, fileId).bind(2, typeName);
        while (lines.step()) {
            svfront::ParseError e = unresolvedInstantiationDiagnostic(
                typeName, static_cast<int>(lines.columnInt(0)), lines.columnInt(1) != 0);
            if (hidden && !markProtected(e, *hidden)) continue;
            ins.reset();
            ins.bind(1, fileId).bind(2, e.line).bind(3, 0).bind(4, e.message).bind(5, typeName)
               .bind(6, e.severity);
            ins.step();
            kept.push_back(std::move(e));
        }
    }
    m_db.execute("RELEASE sdb");
    return kept;
}

void SymbolDatabase::replaceFileIncludes(int64_t fileId,
                                         const std::vector<std::string>& includedPaths)
{
    m_db.execute("SAVEPOINT sdb");
    auto del = m_db.prepare("DELETE FROM file_includes WHERE includer_file_id = ?");
    del.bind(1, fileId);
    del.step();

    auto ins = m_db.prepare(
        "INSERT INTO file_includes (includer_file_id, included_file_id) VALUES (?,?)");
    for (const auto& path : includedPaths) {
        int64_t includedId = fileIdFor(path);
        if (includedId < 0) continue; // shouldn't happen -- caller already upserted it
        ins.reset();
        ins.bind(1, fileId)
           .bind(2, includedId);
        ins.step();
    }
    m_db.execute("RELEASE sdb");
}

std::vector<std::string> SymbolDatabase::includersOf(const std::string& path) const
{
    int64_t fid = fileIdFor(path);
    if (fid < 0) return {};

    auto stmt = m_db.prepare(
        "SELECT f.path FROM file_includes fi "
        "JOIN files f ON f.id = fi.includer_file_id "
        "WHERE fi.included_file_id = ?");
    stmt.bind(1, fid);

    std::vector<std::string> result;
    while (stmt.step())
        result.push_back(stmt.columnText(0));
    return result;
}

std::vector<std::string> SymbolDatabase::includedFilesOf(const std::string& path) const
{
    auto stmt = m_db.prepare(
        "SELECT f.path FROM file_includes fi "
        "JOIN files f ON f.id = fi.included_file_id "
        "JOIN files p ON p.id = fi.includer_file_id "
        "WHERE p.path = ? ORDER BY f.path");
    stmt.bind(1, path);
    std::vector<std::string> result;
    while (stmt.step()) result.push_back(stmt.columnText(0));
    return result;
}

void SymbolDatabase::replaceIncludeDirectives(int64_t primaryFileId,
                                              const std::vector<svfront::IncludeDirective>& directives)
{
    m_db.execute("SAVEPOINT sdb");
    auto del = m_db.prepare("DELETE FROM include_directives WHERE primary_file_id = ?");
    del.bind(1, primaryFileId);
    del.step();
    auto ins = m_db.prepare("INSERT INTO include_directives "
                            "(primary_file_id, from_path, name, resolved) VALUES (?,?,?,?)");
    for (const auto& d : directives) {
        ins.reset();
        ins.bind(1, primaryFileId).bind(2, d.fromFile).bind(3, d.name).bind(4, d.resolved);
        ins.step();
    }
    m_db.execute("RELEASE sdb");
}

std::vector<svfront::IncludeDirective> SymbolDatabase::includeDirectivesOf(const std::string& path) const
{
    auto stmt = m_db.prepare("SELECT d.name, d.from_path, d.resolved FROM include_directives d "
                             "JOIN files p ON p.id = d.primary_file_id "
                             "WHERE p.path = ? ORDER BY d.rowid");
    stmt.bind(1, path);
    std::vector<svfront::IncludeDirective> result;
    while (stmt.step())
        result.push_back({stmt.columnText(0), stmt.columnText(1), stmt.columnText(2)});
    return result;
}

int64_t SymbolDatabase::fileIdForPackage(const std::string& pkgName) const
{
    auto stmt = m_db.prepare(
        "SELECT file_id FROM symbols WHERE kind = 'Package' AND name = ? LIMIT 1");
    stmt.bind(1, pkgName);
    if (stmt.step()) return stmt.columnInt(0);
    return -1;
}

void SymbolDatabase::collectExportedImports(
    const std::string& pkgName,
    std::vector<std::string>& outWildcardPkgs,
    std::vector<std::pair<std::string, std::string>>& outSpecific,
    std::vector<std::string>& visited) const
{
    if (std::find(visited.begin(), visited.end(), pkgName) != visited.end())
        return;
    visited.push_back(pkgName);

    int64_t fid = fileIdForPackage(pkgName);
    if (fid < 0) return;

    // Only this package's own exports: its file may declare other packages.
    // (A pre-v14 row has no scope and is taken as before.)
    for (auto& imp : importsForFileId(fid)) {
        if (!imp.isExport || (imp.scope != pkgName && !imp.scope.empty())) continue;
        if (imp.item == "*") {
            outWildcardPkgs.push_back(imp.pkgName);
            collectExportedImports(imp.pkgName, outWildcardPkgs, outSpecific, visited);
        } else {
            outSpecific.emplace_back(imp.pkgName, imp.item);
        }
    }
}

bool SymbolDatabase::packageKnown(const std::string& pkg) const
{
    for (const auto& r : findSymbolsInScope("", pkg))
        if (r.kind == "Package") return true;
    return false;
}

std::vector<std::pair<std::string, std::string>> SymbolDatabase::exportsOfPackage(
    const std::string& pkg) const
{
    // In every schema: the package's own exports (scope = the package; a
    // pre-v14 row has no scope and counts in the package's declaring file).
    std::vector<std::pair<std::string, std::string>> out;
    for (size_t i = 0; i <= m_attachedLibraryPaths.size(); ++i) {
        const std::string sch = i == 0 ? "" : "lib" + std::to_string(i - 1) + ".";
        auto stmt = m_db.prepare(
            "SELECT im.pkg_name, im.item FROM " + sch + "imports im WHERE im.is_export = 1 AND "
            "(im.scope = ? OR (im.scope = '' AND im.file_id IN (SELECT file_id FROM " + sch +
            "symbols WHERE kind = 'Package' AND name = ?)))");
        stmt.bind(1, pkg).bind(2, pkg);
        while (stmt.step()) out.emplace_back(stmt.columnText(0), stmt.columnText(1));
    }
    return out;
}

bool SymbolDatabase::packageProvides(const std::string& pkg, const std::string& name) const
{
    std::vector<std::string> todo{pkg}, visited;
    while (!todo.empty()) {
        const std::string p = std::move(todo.back());
        todo.pop_back();
        if (std::find(visited.begin(), visited.end(), p) != visited.end()) continue;
        visited.push_back(p);
        if (p == "*") return true; // `export *::*`
        if (!findSymbolsInScope(p, name).empty()) return true;
        for (auto& [from, item] : exportsOfPackage(p)) {
            if (item == "*") todo.push_back(std::move(from));
            else if (item == name) return true;
        }
    }
    return false;
}

std::vector<SymbolRow> SymbolDatabase::reexportedMembers(const std::string& pkg,
                                                       const std::string& name) const
{
    // {package, name filter ("" = every member)} still to look at.
    std::vector<std::pair<std::string, std::string>> todo, seen;
    auto exportsOf = [&](const std::string& p, const std::string& filter) {
        for (auto& [from, item] : exportsOfPackage(p)) {
            if (from == "*" || from == pkg) continue;
            if (item == "*") todo.emplace_back(from, filter);
            else if (filter.empty() || item == filter) todo.emplace_back(from, item);
        }
    };
    exportsOf(pkg, name);
    std::vector<SymbolRow> out;
    while (!todo.empty()) {
        auto cur = std::move(todo.back());
        todo.pop_back();
        if (std::find(seen.begin(), seen.end(), cur) != seen.end()) continue;
        seen.push_back(cur);
        for (auto& r : findSymbolsInScope(cur.first, cur.second))
            if (std::none_of(out.begin(), out.end(), [&](const SymbolRow& o) {
                    return o.id == r.id && o.filePath == r.filePath;
                }))
                out.push_back(std::move(r));
        exportsOf(cur.first, cur.second);
    }
    return out;
}

std::vector<SymbolRow> SymbolDatabase::symbolsForFile(
    const std::string& path) const
{
    int64_t fid = fileIdFor(path);
    if (fid < 0) return {};

    auto stmt = m_db.prepare(
        "SELECT id,kind,name,line,col,parent,detail,end_line,scope FROM symbols "
        "WHERE file_id = ? ORDER BY line");
    stmt.bind(1, fid);

    std::vector<SymbolRow> rows;
    while (stmt.step()) {
        rows.push_back({stmt.columnInt(0),
                        stmt.columnText(1),
                        stmt.columnText(2),
                        static_cast<int>(stmt.columnInt(3)),
                        static_cast<int>(stmt.columnInt(4)),
                        stmt.columnText(5),
                        stmt.columnText(6),
                        path,
                        static_cast<int>(stmt.columnInt(7)),
                        stmt.columnText(8)});
    }
    return rows;
}

std::vector<SymbolRow> SymbolDatabase::findSymbolsByName(
    const std::string& name) const
{
    auto rows = queryAcrossAttachedDbs("s.name = ?", name);
    std::stable_sort(rows.begin(), rows.end(), [](const SymbolRow& a, const SymbolRow& b) {
        if (a.filePath != b.filePath) return a.filePath < b.filePath;
        return a.line < b.line;
    });
    return rows;
}

std::vector<DiagnosticRow> SymbolDatabase::diagnosticsForFile(
    const std::string& path) const
{
    int64_t fid = fileIdFor(path);
    if (fid < 0) return {};

    auto stmt = m_db.prepare(
        "SELECT line,col,message,severity,source,end_col,subject FROM diagnostics "
        "WHERE file_id = ? ORDER BY line");
    stmt.bind(1, fid);

    std::vector<DiagnosticRow> rows;
    while (stmt.step())
        rows.push_back({static_cast<int>(stmt.columnInt(0)),
                        static_cast<int>(stmt.columnInt(1)),
                        stmt.columnText(2),
                        path,
                        static_cast<int>(stmt.columnInt(3)),
                        stmt.columnText(4),
                        static_cast<int>(stmt.columnInt(5)),
                        stmt.columnText(6)});
    return rows;
}

// ---------------------------------------------------------------------------
// Context-aware query helpers
// ---------------------------------------------------------------------------

std::vector<SymbolRow> SymbolDatabase::findSymbolsInScope(
    const std::string& scope, const std::string& name) const
{
    auto rows = name.empty() ? queryAcrossAttachedDbs("s.scope = ?", scope)
                             : queryAcrossAttachedDbs("s.scope = ? AND s.name = ?", {scope, name});
    std::stable_sort(rows.begin(), rows.end(), [](const SymbolRow& a, const SymbolRow& b) {
        return a.name < b.name;
    });
    return rows;
}

std::vector<SymbolRow> SymbolDatabase::findSymbolsByNamePrefix(
    const std::string& prefix) const
{
    auto rows = queryAcrossAttachedDbs("s.name LIKE ? ESCAPE '\\'", likePrefixPattern(prefix));
    std::stable_sort(rows.begin(), rows.end(), [](const SymbolRow& a, const SymbolRow& b) {
        if (a.name != b.name) return a.name < b.name;
        return a.filePath < b.filePath;
    });
    return rows;
}

namespace {

// WHERE fragment: scope row `s` contains the position bound by
// bindContains -- from its (line, col) through (end_line, end_col), the
// whole end line when end_col is 0 (unknown: a row written before v15).
constexpr const char* kContains =
    "  AND (s.line < ? OR (s.line = ? AND s.col <= ?)) "
    "  AND (s.end_line > ? OR (s.end_line = ? AND (s.end_col = 0 OR s.end_col >= ?))) ";

void bindContains(Database::Statement& stmt, int first, SrcPos pos)
{
    stmt.bind(first, pos.line).bind(first + 1, pos.line).bind(first + 2, pos.col)
        .bind(first + 3, pos.line).bind(first + 4, pos.line).bind(first + 5, pos.col);
}

} // namespace

std::string SymbolDatabase::scopeAtPosition(
    const std::string& path, SrcPos pos, bool withBlocks) const
{
    // Find the innermost scope-defining symbol (Module/Interface/Program/
    // Package/Class/Function/Task, and Block unless !withBlocks) that
    // contains `pos`.  Deepest nesting wins (longest scope chain).
    auto stmt = m_db.prepare(
        std::string("SELECT CASE WHEN s.scope = '' THEN s.name ELSE s.scope || '::' || s.name END "
        "FROM symbols s JOIN files f ON f.id = s.file_id "
        "WHERE f.path = ? "
        "  AND s.kind IN ('Module','Interface','Program','Package','Class','Function','Task',"
        "'Sequence','Property','Let'") +
        (withBlocks ? ",'Block'" : "") + ") " + kContains +
        "ORDER BY length(s.scope) DESC, s.line DESC, s.col DESC "
        "LIMIT 1");
    stmt.bind(1, path);
    bindContains(stmt, 2, pos);
    if (stmt.step()) return stmt.columnText(0);
    return scopeOutside(path);
}

std::string SymbolDatabase::scopeOutside(const std::string& path) const
{
    const auto site = includeContextOf(path);
    return site ? site->scope : std::string{};
}

std::vector<SymbolRow> SymbolDatabase::scopeRowsOfFile(const std::string& path) const
{
    // The file's id first, so the symbols are read by idx_symbols_file_id.
    std::vector<SymbolRow> rows;
    for (size_t i = 0; i <= m_attachedLibraryPaths.size(); ++i) {
        const std::string schema = i == 0 ? "main" : "lib" + std::to_string(i - 1);
        auto id = m_db.prepare("SELECT id FROM " + schema + ".files WHERE path = ?");
        id.bind(1, path);
        if (!id.step()) continue;
        auto stmt = m_db.prepare(
            "SELECT s.id,s.kind,s.name,s.line,s.col,s.parent,s.detail,s.end_line,s.scope,? FROM " +
            schema + ".symbols s WHERE s.file_id = ? AND s.end_line > 0 AND s.kind IN "
            "('Module','Interface','Program','Package','Class','Function','Task','Sequence',"
            "'Property','Let','Block','Checker')");
        stmt.bind(1, path).bind(2, id.columnInt(0));
        while (stmt.step()) rows.push_back(rowFromStmt(stmt));
    }
    return rows;
}

std::vector<ScopeSpan> SymbolDatabase::scopeSpansOf(const std::string& path) const
{
    auto stmt = m_db.prepare(
        "SELECT CASE WHEN s.scope = '' THEN s.name ELSE s.scope || '::' || s.name END, "
        "       s.line, s.col, s.end_line, s.end_col, length(s.scope) "
        "FROM symbols s JOIN files f ON f.id = s.file_id "
        "WHERE f.path = ? "
        "  AND s.kind IN ('Module','Interface','Program','Package','Class','Function','Task',"
        "'Sequence','Property','Let','Block')");
    stmt.bind(1, path);
    std::vector<ScopeSpan> spans;
    while (stmt.step())
        spans.push_back({stmt.columnText(0), static_cast<int>(stmt.columnInt(1)),
                         static_cast<int>(stmt.columnInt(2)), static_cast<int>(stmt.columnInt(3)),
                         static_cast<int>(stmt.columnInt(4)),
                         static_cast<size_t>(stmt.columnInt(5))});
    return spans;
}

// kContains and scopeAtPosition's ORDER BY, over spans in memory.
std::string SymbolDatabase::scopeAt(const std::vector<ScopeSpan>& spans, SrcPos pos,
                                    const std::string& outside)
{
    const ScopeSpan* best = nullptr;
    for (const auto& s : spans) {
        const bool starts = s.line < pos.line || (s.line == pos.line && s.col <= pos.col);
        const bool ends = s.endLine > pos.line ||
                          (s.endLine == pos.line && (s.endCol == 0 || s.endCol >= pos.col));
        if (!starts || !ends) continue;
        if (!best || std::tie(s.depth, s.line, s.col) > std::tie(best->depth, best->line, best->col))
            best = &s;
    }
    return best ? best->scope : outside;
}

std::string SymbolDatabase::scopeKindAtPosition(
    const std::string& path, SrcPos pos) const
{
    // Same shape as scopeAtPosition (and the same kind list) but selects the
    // kind of the innermost scope-defining symbol instead of its full name
    // path.
    auto stmt = m_db.prepare(
        std::string("SELECT s.kind "
        "FROM symbols s JOIN files f ON f.id = s.file_id "
        "WHERE f.path = ? "
        "  AND s.kind IN ('Module','Interface','Program','Package','Class','Function','Task') ") +
        kContains +
        "ORDER BY length(s.scope) DESC, s.line DESC, s.col DESC "
        "LIMIT 1");
    stmt.bind(1, path);
    bindContains(stmt, 2, pos);
    if (stmt.step()) return stmt.columnText(0);

    // Outside the file's own scopes: the kind of its include scope's row.
    const auto site = includeContextOf(path);
    const std::string inc = site ? site->scope : std::string{};
    if (inc.empty()) return {};
    const auto sep = inc.rfind("::");
    const std::string name  = sep == std::string::npos ? inc : inc.substr(sep + 2);
    const std::string scope = sep == std::string::npos ? "" : inc.substr(0, sep);
    static const std::set<std::string> kScopeKinds = {
        "Module", "Interface", "Program", "Package", "Class", "Function", "Task"};
    for (const auto& r : findSymbolsByName(name))
        if (r.scope == scope && kScopeKinds.count(r.kind)) return r.kind;
    return {};
}

std::vector<std::string> SymbolDatabase::enclosingClassScopesAt(
    const std::string& path, SrcPos pos) const
{
    // scopeAtPosition already lands inside an out-of-class body's class
    // ("p::C::m"); keep each scope on its chain that is a Class row.
    std::vector<std::string> classes;
    const std::string innermost = scopeAtPosition(path, pos);
    if (innermost.empty()) return classes;
    for (const auto& cur : scopeChain(innermost)) {
        if (cur.empty()) break;
        const auto sep = cur.rfind("::");
        const std::string name  = sep == std::string::npos ? cur : cur.substr(sep + 2);
        const std::string scope = sep == std::string::npos ? "" : cur.substr(0, sep);
        for (const auto& r : findSymbolsByName(name))
            if (r.kind == "Class" && r.scope == scope) {
                classes.push_back(cur);
                break;
            }
    }
    return classes;
}

std::string SymbolDatabase::enclosingClassNameAt(
    const std::string& path, SrcPos pos) const
{
    // Same shape as scopeAtPosition/scopeKindAtPosition, but filtered to
    // Class specifically -- finds the nearest enclosing class even when the
    // innermost scope at `line` is one of its Function/Task members. Falls
    // back to the scope chain for an out-of-class method body (below).
    auto stmt = m_db.prepare(
        std::string("SELECT s.name "
        "FROM symbols s JOIN files f ON f.id = s.file_id "
        "WHERE f.path = ? "
        "  AND s.kind = 'Class' ") + kContains +
        "ORDER BY length(s.scope) DESC, s.line DESC, s.col DESC "
        "LIMIT 1");
    stmt.bind(1, path);
    bindContains(stmt, 2, pos);
    if (stmt.step()) return stmt.columnText(0);

    // An out-of-class method body (plan.md §6.30 step D) lies outside its
    // class's line range but is scoped under it: the innermost scope is
    // "<class scope>::m", so find the nearest class on the scope chain.
    std::string cur = scopeAtPosition(path, pos);
    for (auto sep = cur.rfind("::"); sep != std::string::npos; sep = cur.rfind("::")) {
        cur = cur.substr(0, sep);
        const auto nameSep = cur.rfind("::");
        const std::string name  = nameSep == std::string::npos ? cur : cur.substr(nameSep + 2);
        const std::string scope = nameSep == std::string::npos ? "" : cur.substr(0, nameSep);
        for (const auto& r : findSymbolsByName(name))
            if (r.kind == "Class" && r.scope == scope) return name;
    }
    return {};
}

// A position's place in its compilation unit's text order: the `include
// line of each file from the primary down, then (line, col) in the file
// itself. An `include line sorts after everything else written on that
// line of its includer, so the included text comes after the include line
// and before the next one. Compared lexicographically.
using UnitKey = std::vector<std::pair<int, int>>;

struct UnitOrder {
    // Each file of the unit's key prefix (the primary's is empty).
    std::unordered_map<std::string, UnitKey> prefixes;

    UnitOrder(const std::string& primary, const std::vector<IncludeSiteRecord>& sites)
    {
        std::unordered_map<std::string, std::pair<std::string, int>> site; // file -> (includer, line)
        for (const auto& s : sites) site.emplace(s.file, std::make_pair(s.includer, s.line));
        prefixes.emplace(primary, UnitKey{});
        for (const auto& s : sites) {
            UnitKey prefix;
            std::string cur = s.file;
            bool ok = true;
            for (int depth = 0; cur != primary; ++depth) {
                auto it = site.find(cur);
                if (it == site.end() || depth > 64) { ok = false; break; }
                prefix.emplace_back(it->second.second, std::numeric_limits<int>::max());
                cur = it->second.first;
            }
            if (!ok) continue;
            std::reverse(prefix.begin(), prefix.end());
            prefixes.emplace(s.file, std::move(prefix));
        }
    }

    // `file`'s key prefix, null for a file outside the unit.
    const UnitKey* prefixOf(const std::string& file) const
    {
        auto it = prefixes.find(file);
        return it == prefixes.end() ? nullptr : &it->second;
    }
};

namespace {

// (a, at) <= (b, bt) as unit keys: prefix + the position itself.
bool keyLessEq(const UnitKey& a, std::pair<int, int> at, const UnitKey& b, std::pair<int, int> bt)
{
    const size_t n = std::min(a.size(), b.size());
    for (size_t i = 0; i < n; ++i)
        if (a[i] != b[i]) return a[i] < b[i];
    const auto& x = a.size() > n ? a[n] : at;
    const auto& y = b.size() > n ? b[n] : bt;
    if (a.size() == b.size()) return at <= bt;
    return x < y || (x == y && a.size() < b.size());
}

} // namespace

const UnitOrder& SymbolDatabase::unitOrderFor(const std::string& path) const
{
    // The unit's primary file: follow include contexts up from `path` (an
    // included file compiled on its own records its own includes under
    // itself, so its includees' first context may be it).
    auto pit = m_unitPrimaryCache.find(path);
    if (pit == m_unitPrimaryCache.end()) {
        std::string primary = path;
        std::set<std::string> visited{path};
        while (auto site = includeContextOf(primary)) {
            if (!visited.insert(site->primaryPath).second) break;
            primary = site->primaryPath;
        }
        pit = m_unitPrimaryCache.emplace(path, std::move(primary)).first;
    }
    const std::string& primary = pit->second;
    auto oit = m_unitOrderCache.find(primary);
    if (oit == m_unitOrderCache.end())
        oit = m_unitOrderCache
                  .emplace(primary, std::make_shared<const UnitOrder>(primary,
                                                                      includeSitesOfUnit(primary)))
                  .first;
    return *oit->second;
}

void SymbolDatabase::keepDeclaredBefore(std::vector<SymbolRow>& rows, const std::string& path,
                                        SrcPos pos, const std::vector<std::string>& scopes) const
{
    const UnitOrder& order = unitOrderFor(path);

    // Rows are only marked here and compacted once at the end, so views
    // into them stay valid throughout. Forward rows are few: key sets hold
    // only their (scope, name)s, and a row's name is checked against
    // `forwardNames` before any pair lookup.
    using Key = std::pair<std::string_view, std::string_view>; // (scope, name)
    std::unordered_set<std::string_view> forwardNames;
    for (const auto& r : rows)
        if (isForwardTypedef(r)) forwardNames.insert(r.name);
    const bool anyForward = !forwardNames.empty();
    auto keyIn = [&](const std::set<Key>& set, const SymbolRow& r) {
        return forwardNames.count(r.name) && set.count({r.scope, r.name});
    };
    std::vector<char> drop(rows.size(), 0);

    if (const UnitKey* cursor = order.prefixOf(path)) {
        const std::pair<int, int> cursorAt{pos.line, pos.col};
        // The classes on the chain: each one's own row is among `rows` (a
        // chain scope's parent is on the chain too, and the class is in the
        // cursor's file, its package or the top level).
        std::vector<std::string> classes;
        for (const auto& r : rows)
            if (r.kind == "Class") {
                const std::string q = r.scope.empty() ? r.name : r.scope + "::" + r.name;
                if (std::find(scopes.begin(), scopes.end(), q) != scopes.end()) classes.push_back(q);
            }
        auto in = [](const std::vector<std::string>& v, const std::string& s) {
            return std::find(v.begin(), v.end(), s) != v.end();
        };
        auto subject = [&](const SymbolRow& r) {
            const std::string& k = r.kind;
            return (k == "Signal" || k == "Parameter" || k == "Typedef" || k == "Class" ||
                    k == "EnumLiteral" || k == "Genvar" || k == "TypeParameter" ||
                    k == "Covergroup") &&
                   in(scopes, r.scope) && !in(classes, r.scope);
        };
        // Rows come grouped by file: remember the last file's prefix.
        std::string_view lastFile;
        const UnitKey* lastPrefix = nullptr;
        bool haveLast = false;
        auto before = [&](const SymbolRow& r) {
            if (!haveLast || lastFile != r.filePath) {
                lastFile = r.filePath;
                lastPrefix = order.prefixOf(r.filePath);
                haveLast = true;
            }
            const UnitKey* prefix = lastPrefix;
            return !prefix || // outside the unit: exempt
                   keyLessEq(*prefix, {r.line, r.col}, *cursor, cursorAt);
        };
        std::set<Key> forwardDeclared;
        if (anyForward)
            for (const auto& r : rows)
                if (isForwardTypedef(r) && (!subject(r) || before(r)))
                    forwardDeclared.insert({r.scope, r.name});
        for (size_t i = 0; i < rows.size(); ++i)
            if (subject(rows[i]) && !before(rows[i]) && !keyIn(forwardDeclared, rows[i]))
                drop[i] = 1;
    }

    if (anyForward) {
        std::set<Key> real;
        for (size_t i = 0; i < rows.size(); ++i)
            if (!drop[i] && !isForwardTypedef(rows[i]) && forwardNames.count(rows[i].name))
                real.insert({rows[i].scope, rows[i].name});
        for (size_t i = 0; i < rows.size(); ++i)
            if (!drop[i] && isForwardTypedef(rows[i]) && real.count({rows[i].scope, rows[i].name}))
                drop[i] = 1;
    }

    size_t kept = 0;
    for (size_t i = 0; i < rows.size(); ++i)
        if (!drop[i]) {
            if (kept != i) rows[kept] = std::move(rows[i]);
            ++kept;
        }
    rows.resize(kept);
}

std::vector<SymbolRow> SymbolDatabase::findSymbolsVisibleAt(
    const std::string& path, SrcPos pos, const std::string& name,
    const std::vector<std::string>* chain) const
{
    // The scope chain from innermost outward, ending with "".
    const std::vector<std::string> scopes = chain ? *chain : scopeChain(scopeAtPosition(path, pos));

    // With `name`, every arm also keeps only rows named `name` or the last
    // segment of a chain scope: keepDeclaredBefore needs the chain's own
    // Class rows. The extra names are dropped after it.
    std::vector<std::string> names;
    if (!name.empty()) {
        names.push_back(name);
        for (const auto& sc : scopes) {
            if (sc.empty()) continue;
            const auto sep = sc.rfind("::");
            std::string last = sep == std::string::npos ? sc : sc.substr(sep + 2);
            if (std::find(names.begin(), names.end(), last) == names.end())
                names.push_back(std::move(last));
        }
    }
    std::string nameCond;
    if (!names.empty()) {
        nameCond = " AND s.name IN (";
        for (size_t i = 0; i < names.size(); ++i) nameCond += i ? ",?" : "?";
        nameCond += ")";
    }

    // Load the imports that apply here: wildcard (`import pkg::*`) and
    // specific (`import pkg::Name`), each only if the scope it is written
    // in is on the cursor's scope chain -- an import in one module doesn't
    // reach the next one (LRM 26.3). Wildcards extend the cross-file scope
    // search; specific imports are fetched with an extra name-filtered
    // UNION ALL.
    int64_t fid = fileIdFor(path);
    std::vector<std::string> wildcardPkgs;
    std::vector<std::pair<std::string, std::string>> specificImports; // {pkg, name}
    if (fid >= 0) {
        for (auto& imp : importsVisibleFrom(path)) {
            if (std::find(scopes.begin(), scopes.end(), imp.scope) == scopes.end()) continue;
            if (imp.item == "*")
                wildcardPkgs.push_back(imp.pkgName);
            else
                specificImports.emplace_back(imp.pkgName, imp.item);
        }
    }

    // Follow `export pkg::*` / `export pkg::item` declarations inside each
    // wildcard-imported package, so re-exported symbols become visible too.
    // Plain (non-exported) imports of an imported package are intentionally
    // NOT followed — only the immediately imported scope is visible unless
    // that scope explicitly re-exports it.
    {
        std::vector<std::string> visited;
        // Copy: collectExportedImports may append to wildcardPkgs while we
        // iterate the original set of directly wildcard-imported packages.
        auto directWildcards = wildcardPkgs;
        for (auto& pkg : directWildcards)
            collectExportedImports(pkg, wildcardPkgs, specificImports, visited);
    }

    // A specific import of a re-exported name (`import PB::a_t;` where PB
    // has `import PA::a_t; export PA::a_t;`, or `export PA::*;`): the row
    // is declared in PA, not PB, so follow PB's exports of that name to the
    // package(s) that may declare it. `export *::*` is not followed.
    {
        const size_t direct = specificImports.size();
        for (size_t i = 0; i < direct; ++i) {
            const std::string item = specificImports[i].second;
            std::vector<std::string> todo{specificImports[i].first}, seen;
            while (!todo.empty()) {
                const std::string p = std::move(todo.back());
                todo.pop_back();
                if (std::find(seen.begin(), seen.end(), p) != seen.end()) continue;
                seen.push_back(p);
                for (auto& [from, exported] : exportsOfPackage(p)) {
                    if (from == "*" || (exported != "*" && exported != item)) continue;
                    const std::pair<std::string, std::string> imp{from, item};
                    if (std::find(specificImports.begin(), specificImports.end(), imp) ==
                        specificImports.end())
                        specificImports.push_back(imp);
                    todo.push_back(from);
                }
            }
        }
    }

    // The packages on the chain: their members are visible from every file,
    // not just this one -- a package is often spread over `include'd files
    // (uvm_pkg over ~150), each of whose rows is attributed to its own file.
    std::vector<std::string> chainPkgs;
    for (const auto& sc : scopes)
        if (isPackage(sc)) chainPkgs.push_back(sc);

    // Part 1 placeholders: one ? per local scope.
    std::string localPh;
    for (size_t i = 0; i < scopes.size(); ++i) { if (i) localPh += ','; localPh += '?'; }
    std::string chainPkgPh;
    for (size_t i = 0; i < chainPkgs.size(); ++i) { if (i) chainPkgPh += ','; chainPkgPh += '?'; }

    // Part 2 placeholders: one ? per wildcard-imported package.
    std::string wildPh;
    for (size_t i = 0; i < wildcardPkgs.size(); ++i) { if (i) wildPh += ','; wildPh += '?'; }

    // SQLite does not allow expressions in ORDER BY after UNION ALL; sort in C++.
    // Part 2 (top-level + wildcard-package scopes) and Part 3 (specific
    // imports) also search every attached library schema (plan.md §6.19) --
    // one arm per schema, "" (main, unqualified table names) first, then
    // "lib0.", "lib1.", ... Part 1 (the local scope chain) never does: the
    // cursor's own file is always in this connection's main schema, never a
    // read-only attached one.
    std::vector<std::string> schemas = {""};
    for (size_t i = 0; i < m_attachedLibraryPaths.size(); ++i)
        schemas.push_back("lib" + std::to_string(i) + ".");
    // A library arm skips the files a schema before it holds (§6.68).
    auto shadow = [&](size_t schemaIndex) {
        return schemaIndex == 0 ? std::string() : shadowClause(schemaIndex - 1);
    };

    std::string sql =
        "SELECT s.id,s.kind,s.name,s.line,s.col,s.parent,s.detail,s.end_line,s.scope,f.path "
        "FROM symbols s JOIN files f ON f.id = s.file_id "
        "WHERE f.path = ? AND s.scope IN (" + localPh + ")" + nameCond;
    // Part 1b: the chain's packages' members from every other file.
    if (!chainPkgs.empty())
        sql += " UNION ALL "
               "SELECT s.id,s.kind,s.name,s.line,s.col,s.parent,s.detail,s.end_line,s.scope,f.path "
               "FROM symbols s JOIN files f ON f.id = s.file_id "
               "WHERE f.path != ? AND s.scope IN (" + chainPkgPh + ")" + nameCond;

    // Part 2: top-level symbols from every *other* file (this file's own are
    // already in Part 1's chain, which always ends with ""), plus every
    // wildcard-imported package's members from *any* file -- including this
    // one, since a package can be declared and imported in the same file
    // (plan.md §6.30 step 1). The one exclusion keeps a wildcard package
    // that is also on the cursor's own scope chain (the cursor is inside the
    // imported package itself) from returning its rows twice.
    // In the main schema, Part 1b already has a chain package's rows from
    // the other files too.
    std::string part2Cond = "(f.path != ? AND s.scope = '')";
    if (!wildcardPkgs.empty())
        part2Cond += " OR (s.scope IN (" + wildPh + ") AND NOT (f.path = ? AND s.scope IN (" +
                     localPh + ")))";
    for (size_t si = 0; si < schemas.size(); ++si) {
        const std::string& schema = schemas[si];
        std::string cond = part2Cond;
        if (schema.empty() && !wildcardPkgs.empty() && !chainPkgs.empty())
            cond = "(" + cond + ") AND s.scope NOT IN (" + chainPkgPh + ")";
        sql += " UNION ALL "
               "SELECT s.id,s.kind,s.name,s.line,s.col,s.parent,s.detail,s.end_line,s.scope,f.path "
               "FROM " + schema + "symbols s JOIN " + schema + "files f ON f.id = s.file_id "
               "WHERE (" + cond + ")" + nameCond + shadow(si);
    }

    // Part 3: one UNION ALL per specific import, per schema, filtered by scope + name.
    for (size_t si = 0; si < schemas.size(); ++si)
        for (size_t i = 0; i < specificImports.size(); ++i)
            sql += " UNION ALL "
                   "SELECT s.id,s.kind,s.name,s.line,s.col,s.parent,s.detail,s.end_line,s.scope,f.path "
                   "FROM " + schemas[si] + "symbols s JOIN " + schemas[si] +
                   "files f ON f.id = s.file_id WHERE s.scope = ? AND s.name = ?" + nameCond +
                   shadow(si);

    auto stmt = m_db.prepare(sql);
    int idx = 1;
    auto bindNames = [&] { for (const auto& n : names) stmt.bind(idx++, n); };
    stmt.bind(idx++, path);
    for (const auto& sc : scopes) stmt.bind(idx++, sc);
    bindNames();
    if (!chainPkgs.empty()) {
        stmt.bind(idx++, path);
        for (const auto& pkg : chainPkgs) stmt.bind(idx++, pkg);
        bindNames();
    }
    for (size_t i = 0; i < schemas.size(); ++i) {
        stmt.bind(idx++, path);
        if (!wildcardPkgs.empty()) {
            for (const auto& pkg : wildcardPkgs) stmt.bind(idx++, pkg);
            stmt.bind(idx++, path);
            for (const auto& sc : scopes) stmt.bind(idx++, sc);
            if (i == 0 && !chainPkgs.empty())
                for (const auto& pkg : chainPkgs) stmt.bind(idx++, pkg);
        }
        bindNames();
    }
    for (size_t i = 0; i < schemas.size(); ++i) {
        for (auto& [pkg, item] : specificImports) {
            stmt.bind(idx++, pkg);
            stmt.bind(idx++, item);
            bindNames();
        }
    }

    std::vector<SymbolRow> rows;
    while (stmt.step()) rows.push_back(rowFromStmt(stmt));
    keepDeclaredBefore(rows, path, pos, scopes);
    if (!name.empty())
        std::erase_if(rows, [&](const SymbolRow& r) { return r.name != name; });

    // Stable: rows that tie keep the arms' order (the cursor's file, the
    // chain's packages, the rest), which doesn't depend on the query plan
    // -- the name-filtered query's plan differs from the unfiltered one's.
    std::stable_sort(rows.begin(), rows.end(), [](const SymbolRow& a, const SymbolRow& b) {
        if (a.scope.size() != b.scope.size())
            return a.scope.size() > b.scope.size();
        return a.name < b.name;
    });
    return rows;
}

std::vector<std::string> SymbolDatabase::scopeChain(const std::string& innermost)
{
    std::vector<std::string> chain;
    std::string cur = innermost;
    while (true) {
        chain.push_back(cur);
        auto sep = cur.rfind("::");
        if (sep == std::string::npos) break;
        cur = cur.substr(0, sep);
    }
    if (!chain.back().empty()) chain.push_back("");
    return chain;
}

const SymbolRow& SymbolDatabase::pickSameFilePreferred(const std::vector<SymbolRow>& rows,
                                                       const std::string& curPath)
{
    for (const auto& r : rows)
        if (r.filePath == curPath) return r;
    return rows.front();
}

std::vector<std::string> SymbolDatabase::baseClassChain(
    const std::string& className, const std::string& curPath) const
{
    std::vector<std::string> chain;
    std::vector<std::string> visited;
    std::string current = className;
    while (!current.empty()) {
        if (std::find(visited.begin(), visited.end(), current) != visited.end())
            break; // cycle guard: a class (in)directly naming itself as parent
        visited.push_back(current);

        // A `pkg::`/`Outer::`/`$unit::`-qualified name (plan.md §6.30 step A
        // -- userTypeName and a class's own `extends` detail keep the
        // qualifier) only matches a class declared in exactly that scope.
        // The qualifier may omit leading enclosing scopes (`Outer::Inner`
        // written inside package p is scope "p::Outer"), so a suffix match on
        // whole `::` segments is accepted too.
        std::string bare = current;
        std::optional<std::string> qualifier;
        if (auto sep = current.rfind("::"); sep != std::string::npos) {
            qualifier = current.substr(0, sep);
            bare      = current.substr(sep + 2);
            if (*qualifier == "$unit") qualifier = "";
        }
        auto inQualifier = [&](const SymbolRow& row) {
            if (!qualifier) return true;
            if (row.scope == *qualifier) return true;
            return !qualifier->empty() && row.scope.size() > qualifier->size() + 2 &&
                   row.scope.compare(row.scope.size() - qualifier->size(), qualifier->size(),
                                     *qualifier) == 0 &&
                   row.scope.compare(row.scope.size() - qualifier->size() - 2, 2, "::") == 0;
        };

        std::vector<SymbolRow> classRows, typedefRows;
        for (auto& row : findSymbolsByName(bare)) {
            if (row.kind == "Class" && inQualifier(row)) classRows.push_back(row);
            if (row.kind == "Typedef" && !isForwardTypedef(row) && inQualifier(row))
                typedefRows.push_back(row);
        }
        if (classRows.empty() && !typedefRows.empty()) {
            // A class typedef (`typedef C alias_t;`, `typedef C#(int) c_t;`):
            // continue with the aliased type, qualified with the innermost
            // scope around the typedef that declares it -- a bare `Reg` in
            // p::User's typedef is p's Reg, not another package's. The
            // visited guard covers loops.
            const SymbolRow& td = pickSameFilePreferred(typedefRows, curPath);
            current = td.detail;
            if (current.find("::") == std::string::npos) {
                const auto aliased = findSymbolsByName(current);
                for (const auto& scope : scopeChain(td.scope)) {
                    auto declares = [&](const SymbolRow& r) {
                        return (r.kind == "Class" || r.kind == "Typedef") && r.scope == scope;
                    };
                    if (std::any_of(aliased.begin(), aliased.end(), declares)) {
                        current = (scope.empty() ? "$unit" : scope) + "::" + current;
                        break;
                    }
                }
            }
            continue;
        }
        if (classRows.empty()) break; // not a known class -- stop (fail closed)

        const SymbolRow& best = pickSameFilePreferred(classRows, curPath);
        chain.push_back(best.scope.empty() ? best.name : best.scope + "::" + best.name);
        current = best.detail; // single recorded parent name, "" if none
    }
    return chain;
}

// ---------------------------------------------------------------------------
// Projects and refresh (schema v18, plan.md §6.34 S2)
// ---------------------------------------------------------------------------

bool SymbolDatabase::removeFile(const std::string& path)
{
    const int64_t fid = fileIdFor(path);
    if (fid < 0) return false;
    auto del = m_db.prepare("DELETE FROM files WHERE id = ?");
    del.bind(1, fid);
    del.step();
    clearIncludeCaches();
    m_bindFiles.reset();
    return true;
}

std::optional<SymbolDatabase::ProjectInfo> SymbolDatabase::projectInfo(
    const std::string& configPath) const
{
    auto stmt = m_db.prepare(
        "SELECT config_fp, svlsp_version FROM project_info WHERE config_path = ?");
    stmt.bind(1, configPath);
    if (!stmt.step()) return std::nullopt;
    return ProjectInfo{stmt.columnText(0), stmt.columnText(1)};
}

void SymbolDatabase::setProjectInfo(const std::string& configPath, const ProjectInfo& info)
{
    auto stmt = m_db.prepare("INSERT INTO project_info (config_path, config_fp, svlsp_version) "
                             "VALUES (?1, ?2, ?3) ON CONFLICT(config_path) DO UPDATE SET "
                             "config_fp = ?2, svlsp_version = ?3");
    stmt.bind(1, configPath).bind(2, info.configFp).bind(3, info.svlspVersion);
    stmt.step();
}

std::vector<std::pair<std::string, std::string>> SymbolDatabase::projectUnits(
    const std::string& configPath) const
{
    auto stmt = m_db.prepare("SELECT f.path, u.origin FROM project_units u "
                             "JOIN files f ON f.id = u.file_id WHERE u.config_path = ? "
                             "ORDER BY f.path");
    stmt.bind(1, configPath);
    std::vector<std::pair<std::string, std::string>> result;
    while (stmt.step()) result.emplace_back(stmt.columnText(0), stmt.columnText(1));
    return result;
}

void SymbolDatabase::addProjectUnit(const std::string& configPath, int64_t fileId,
                                    const std::string& origin)
{
    auto stmt = m_db.prepare("INSERT INTO project_units (config_path, file_id, origin) "
                             "VALUES (?1, ?2, ?3) ON CONFLICT(config_path, file_id) "
                             "DO UPDATE SET origin = ?3");
    stmt.bind(1, configPath).bind(2, fileId).bind(3, origin);
    stmt.step();
}

void SymbolDatabase::removeProjectUnit(const std::string& configPath, int64_t fileId)
{
    auto stmt = m_db.prepare("DELETE FROM project_units WHERE config_path = ? AND file_id = ?");
    stmt.bind(1, configPath).bind(2, fileId);
    stmt.step();
}

bool SymbolDatabase::isUnitOfOtherProject(const std::string& configPath, int64_t fileId) const
{
    auto stmt = m_db.prepare(
        "SELECT 1 FROM project_units WHERE file_id = ? AND config_path <> ? LIMIT 1");
    stmt.bind(1, fileId).bind(2, configPath);
    return stmt.step();
}

void SymbolDatabase::replaceUnitChecks(int64_t fileId, const std::string& kind,
                                       const std::string& data)
{
    auto del = m_db.prepare("DELETE FROM unit_checks WHERE file_id = ? AND kind = ?");
    del.bind(1, fileId).bind(2, kind);
    del.step();
    if (data.empty()) return;
    auto ins = m_db.prepare("INSERT INTO unit_checks (file_id, kind, data) VALUES (?, ?, ?)");
    ins.bind(1, fileId).bind(2, kind).bind(3, data);
    ins.step();
}

void SymbolDatabase::replaceMacroReads(int64_t fileId,
                                       const std::map<std::string, svfront::MacroRead>& reads)
{
    auto del = m_db.prepare("DELETE FROM macro_reads WHERE file_id = ?");
    del.bind(1, fileId);
    del.step();
    auto ins = m_db.prepare("INSERT INTO macro_reads (file_id, name, seen, def_file, def_line) "
                            "VALUES (?, ?, ?, ?, ?)");
    for (const auto& [name, r] : reads) {
        ins.reset();
        ins.bind(1, fileId).bind(2, name).bind(3, r.seen).bind(4, r.file).bind(5, r.line);
        ins.step();
    }
}

std::optional<std::pair<std::string, int>> SymbolDatabase::inheritedMacroAt(
    const std::string& path, const std::string& name) const
{
    auto lookup = [&](const std::string& unit) -> std::optional<std::pair<std::string, int>> {
        auto stmt = m_db.prepare("SELECT r.def_file, r.def_line FROM macro_reads r "
                                 "JOIN files f ON f.id = r.file_id "
                                 "WHERE f.path = ? AND r.name = ? AND r.def_file != ''");
        stmt.bind(1, unit).bind(2, name);
        if (!stmt.step()) return std::nullopt;
        return std::pair{stmt.columnText(0), static_cast<int>(stmt.columnInt(1))};
    };
    if (auto own = lookup(path)) return own;
    if (const auto ctx = includeContextOf(path); ctx && ctx->schema.empty())
        return lookup(ctx->primaryPath);
    return std::nullopt;
}

std::map<std::string, std::string> SymbolDatabase::macroReadsOf(int64_t fileId) const
{
    auto stmt = m_db.prepare("SELECT name, seen FROM macro_reads WHERE file_id = ?");
    stmt.bind(1, fileId);
    std::map<std::string, std::string> reads;
    while (stmt.step()) reads.emplace(stmt.columnText(0), stmt.columnText(1));
    return reads;
}

std::vector<std::string> SymbolDatabase::unitsReadingMacros(const std::vector<std::string>& names,
                                                            bool all) const
{
    std::set<std::string> paths;
    if (all) {
        auto stmt = m_db.prepare("SELECT DISTINCT f.path FROM macro_reads r "
                                 "JOIN files f ON f.id = r.file_id");
        while (stmt.step()) paths.insert(stmt.columnText(0));
    } else {
        auto stmt = m_db.prepare("SELECT DISTINCT f.path FROM macro_reads r "
                                 "JOIN files f ON f.id = r.file_id WHERE r.name = ?");
        for (const auto& n : names) {
            stmt.reset();
            stmt.bind(1, n);
            while (stmt.step()) paths.insert(stmt.columnText(0));
        }
    }
    return {paths.begin(), paths.end()};
}

std::vector<std::string> SymbolDatabase::unitsWithChecks() const
{
    auto stmt = m_db.prepare("SELECT DISTINCT f.path FROM unit_checks c "
                             "JOIN files f ON f.id = c.file_id ORDER BY f.path");
    std::vector<std::string> result;
    while (stmt.step()) result.push_back(stmt.columnText(0));
    return result;
}

void SymbolDatabase::replaceUnitCheckNames(int64_t fileId, const std::set<std::string>& names)
{
    auto del = m_db.prepare("DELETE FROM unit_check_names WHERE file_id = ?");
    del.bind(1, fileId);
    del.step();
    auto ins = m_db.prepare("INSERT OR IGNORE INTO unit_check_names (file_id, name) VALUES (?, ?)");
    for (const auto& n : names) {
        ins.reset();
        ins.bind(1, fileId).bind(2, n);
        ins.step();
    }
}

std::vector<std::string> SymbolDatabase::unitsCheckingNames(
    const std::unordered_set<std::string>& names) const
{
    std::set<std::string> paths;
    auto stmt = m_db.prepare("SELECT f.path FROM unit_check_names n "
                             "JOIN files f ON f.id = n.file_id WHERE n.name = ?");
    for (const auto& n : names) {
        stmt.reset();
        stmt.bind(1, n);
        while (stmt.step()) paths.insert(stmt.columnText(0));
    }
    return {paths.begin(), paths.end()};
}

bool SymbolDatabase::unitCheckNamesComplete() const
{
    auto stmt = m_db.prepare(
        "SELECT (SELECT COUNT(DISTINCT file_id) FROM unit_checks "
        "        WHERE kind IN ('calls', 'types', 'imports')) "
        "     = (SELECT COUNT(DISTINCT file_id) FROM unit_check_names)");
    return stmt.step() && stmt.columnInt(0) != 0;
}

std::string SymbolDatabase::unitChecks(int64_t fileId, const std::string& kind) const
{
    auto stmt = m_db.prepare("SELECT data FROM unit_checks WHERE file_id = ? AND kind = ?");
    stmt.bind(1, fileId).bind(2, kind);
    return stmt.step() ? stmt.columnText(0) : std::string{};
}

std::optional<std::pair<std::string, std::string>> SymbolDatabase::lintState(int64_t fileId) const
{
    auto stmt = m_db.prepare("SELECT text_hash, rules_hash FROM lint_files WHERE file_id = ?");
    stmt.bind(1, fileId);
    if (!stmt.step()) return std::nullopt;
    return std::pair{stmt.columnText(0), stmt.columnText(1)};
}

void SymbolDatabase::setLintState(int64_t fileId, const std::string& textHash,
                                  const std::string& rulesHash)
{
    auto stmt = m_db.prepare(
        "INSERT OR REPLACE INTO lint_files (file_id, text_hash, rules_hash) VALUES (?, ?, ?)");
    stmt.bind(1, fileId).bind(2, textHash).bind(3, rulesHash);
    stmt.step();
}

void SymbolDatabase::clearLintState()
{
    m_db.execute("DELETE FROM lint_files");
}

std::vector<SymbolDatabase::Declaration> SymbolDatabase::declarationsOfUnit(
    const std::string& primaryPath) const
{
    const int64_t fid = fileIdFor(primaryPath);
    if (fid < 0) return {};
    auto stmt = m_db.prepare(
        "SELECT s.scope, s.name, s.kind, CASE WHEN s.kind = 'Port' THEN s.detail ELSE '' END "
        "FROM symbols s WHERE s.file_id = ?1 OR s.file_id IN "
        "(SELECT included_file_id FROM file_includes WHERE includer_file_id = ?1)");
    stmt.bind(1, fid);
    std::vector<Declaration> out;
    while (stmt.step())
        out.push_back({stmt.columnText(0), stmt.columnText(1), stmt.columnText(2),
                       stmt.columnText(3)});
    std::sort(out.begin(), out.end());
    return out;
}

std::unordered_map<std::string, std::string> SymbolDatabase::diagnosticsDigest() const
{
    auto stmt = m_db.prepare(
        "SELECT f.path, d.line, d.col, d.severity, d.source, d.message, d.end_col "
        "FROM diagnostics d "
        "JOIN files f ON f.id = d.file_id ORDER BY f.path, d.line, d.col, d.message");
    std::unordered_map<std::string, std::string> all;
    while (stmt.step()) {
        std::string& acc = all[stmt.columnText(0)];
        for (int i = 1; i < 7; ++i) {
            acc += stmt.columnText(i);
            acc += '\x1f';
        }
        acc += '\n';
    }
    for (auto& [path, acc] : all) acc = svfront::contentHash(acc);
    return all;
}

bool SymbolDatabase::declaresInstantiatedDesign(int64_t fileId) const
{
    auto stmt = m_db.prepare(
        "SELECT 1 FROM symbols s JOIN instantiations i ON i.type_name = s.name "
        "WHERE s.file_id = ?1 AND s.kind IN ('Module', 'Interface', 'Program') "
        "AND i.file_id <> ?1 LIMIT 1");
    stmt.bind(1, fileId);
    return stmt.step();
}

// --- Protected code (plan.md §6.41) -----------------------------------------

std::string protectedNoteSuffix(const ProtectedRegionRow& region)
{
    return "; it may be declared in protected code (" +
           std::filesystem::path(region.filePath).filename().string() + ":" +
           std::to_string(region.line) + ")";
}

bool isProtectedNote(const std::string& message)
{
    return message.find("; it may be declared in protected code (") != std::string::npos;
}

void SymbolDatabase::replaceProtectedRegions(int64_t fileId,
                                             const std::vector<ProtectedRegionRow>& regions)
{
    m_db.execute("SAVEPOINT sdb");
    auto del = m_db.prepare("DELETE FROM protected_regions WHERE file_id = ?");
    del.bind(1, fileId);
    del.step();
    auto ins = m_db.prepare(
        "INSERT INTO protected_regions (file_id, line, end_line, scope) VALUES (?,?,?,?)");
    for (const auto& r : regions) {
        ins.reset();
        ins.bind(1, fileId).bind(2, r.line).bind(3, r.endLine).bind(4, r.scope);
        ins.step();
    }
    m_db.execute("RELEASE sdb");
}

std::vector<ProtectedRegionRow> SymbolDatabase::protectedRegions() const
{
    std::vector<ProtectedRegionRow> rows;
    for (size_t i = 0; i <= m_attachedLibraryPaths.size(); ++i) {
        const std::string schema = i == 0 ? "main" : "lib" + std::to_string(i - 1);
        if (i > 0) {
            auto chk = m_db.prepare("SELECT 1 FROM " + schema +
                                    ".sqlite_master WHERE type='table' AND "
                                    "name='protected_regions'");
            if (!chk.step()) continue; // built before schema v21
        }
        auto stmt = m_db.prepare("SELECT f.path, r.line, r.end_line, r.scope FROM " + schema +
                                 ".protected_regions r JOIN " + schema +
                                 ".files f ON f.id = r.file_id ORDER BY f.path, r.line");
        while (stmt.step())
            rows.push_back({stmt.columnText(0), static_cast<int>(stmt.columnInt(1)),
                            static_cast<int>(stmt.columnInt(2)), stmt.columnText(3)});
    }
    return rows;
}

std::optional<ProtectedRegionRow> SymbolDatabase::protectedRegionReaching(
    const std::vector<ProtectedRegionRow>& regions, ProtectedReach reach, const std::string& path,
    SrcPos pos, const std::string& qualifier) const
{
    if (regions.empty()) return std::nullopt;
    auto inScope = [&](const std::string& scope) -> std::optional<ProtectedRegionRow> {
        for (const auto& r : regions)
            if (r.scope == scope) return r;
        return std::nullopt;
    };
    switch (reach) {
    case ProtectedReach::Package:
    case ProtectedReach::Design:
        return inScope("");
    case ProtectedReach::PackageItem:
        return qualifier.empty() ? std::nullopt : inScope(qualifier);
    case ProtectedReach::Type:
        break;
    }
    if (!qualifier.empty()) {
        if (auto r = inScope(qualifier)) return r;
        // `p::T` with `p` itself unknown: p may be protected.
        const std::string first = qualifier.substr(0, qualifier.find("::"));
        if (!isPackage(first) && findSymbolsByName(first).empty()) return inScope("");
        return std::nullopt;
    }
    const auto chain = scopeChain(scopeAtPosition(path, pos, false));
    for (const auto& scope : chain)
        if (!scope.empty())
            if (auto r = inScope(scope)) return r;
    for (const auto& imp : importsVisibleFrom(path))
        if (std::find(chain.begin(), chain.end(), imp.scope) != chain.end())
            if (auto r = inScope(imp.pkgName)) return r;
    return inScope("");
}

bool SymbolDatabase::markProtected(svfront::ParseError& e, const ProtectedRegionRow& region) const
{
    if (!m_protectedNotes) return false;
    if (!isProtectedNote(e.message)) e.message += protectedNoteSuffix(region);
    e.severity = 3;
    return true;
}
