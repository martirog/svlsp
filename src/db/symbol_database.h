#pragma once
#include "db/database.h"
#include "compiler/parse_record.h"
#include <svfront/sv_preprocessor.h>
#include <cstdint>
#include <memory>
#include <optional>
#include <map>
#include <string>
#include <tuple>
#include <unordered_map>
#include <set>
#include <unordered_set>
#include <vector>

// Typed rows returned by query methods.
// A cursor position in a file: 1-based line, 0-based column. A scope row
// contains it when it lies between the row's (line, col) and its (end_line,
// end_col) -- plan.md §6.30, "column-granular scopes".
struct SrcPos {
    int line;
    int col;
};

struct SymbolRow {
    int64_t     id;
    std::string kind;
    std::string name;
    int         line;
    int         col;
    std::string parent;
    std::string detail;
    std::string filePath;
    int         endLine; // last line of scope body; 0 for leaf symbols
    std::string scope;   // full enclosing scope chain, e.g. "MyModule::MyClass"
};

// A forward `typedef class C;` row (isForwardTypedefDetail): a fallback
// for when C's real declaration isn't visible.
inline bool isForwardTypedef(const SymbolRow& r)
{
    return r.kind == "Typedef" && isForwardTypedefDetail(r.detail);
}

struct DiagnosticRow {
    int         line;
    int         col;
    std::string message;
    std::string filePath;
    int         severity{1}; // as ParseError::severity
    std::string source{};    // diagnostics.source: 'compile', 'reference', 'call', ...
    int         endCol{0};   // as ParseError::endColumn
    std::string subject{};   // diagnostics.subject: a lint row's rule id, ...
};

// A scope row of one file as scopeAtPosition sees it: its qualified name,
// span and nesting depth (the length of its own scope).
struct ScopeSpan {
    std::string scope;
    int         line;
    int         col;
    int         endLine;
    int         endCol;
    size_t      depth;
};

// A diagnostic with what it is about (diagnostics.subject).
struct SubjectDiagnosticRow {
    int64_t     fileId;
    std::string filePath;
    int         line;
    int         col;
    std::string subject;
    std::string message;
};

struct ImportRow {
    std::string pkgName;
    std::string item;      // symbol name, or "*" for wildcard
    bool        isExport{false};
    std::string scope;     // where it is written ("" = compilation unit)
};

// A stored `bind` directive (plan.md §6.74; schema v30's binds table).
struct BindRow {
    int64_t     fileId{0};
    std::string filePath;
    BindRecord  bind; // file empty; positions in filePath
};

struct InstantiationRow {
    int64_t     fileId;
    std::string filePath;
    int         line;
    bool        conditional{false}; // as InstantiationRecord::conditional
};

// The diagnostic for an instantiation of `typeName` that nothing declares
// (LibraryResolver; re-anchored by refreshLibraryDiagnostics): an Error, or
// a Warning inside a conditional generate branch (plan.md §6.39 S3).
svfront::ParseError unresolvedInstantiationDiagnostic(const std::string& typeName, int line,
                                             bool conditional);

// A protected (encrypted) envelope's row (plan.md §6.41, schema v21):
// its file, lines and the scope open at its first line ("" = compilation
// unit). From this DB or an attached library DB.
struct ProtectedRegionRow {
    std::string filePath;
    int         line{0};
    int         endLine{0};
    std::string scope;
};

// What an unresolved name is (plan.md §6.41 P3), for which protected
// regions could declare it:
//   Type        a type name written at a declaration (qualified or not);
//   Package     an `import p::...` of a package nothing declares;
//   PackageItem an item a known package `p` doesn't declare;
//   Design      a module / interface / program nothing declares.
enum class ProtectedReach { Type, Package, PackageItem, Design };

// The text a note about protected code carries ("; it may be declared in
// protected code (ip.sv:3)"), and whether a message has it.
std::string protectedNoteSuffix(const ProtectedRegionRow& region);
bool isProtectedNote(const std::string& message);

// One `define (plan.md §6.29 part A), from the macros table.
struct MacroRow {
    std::string name;
    int         line; // 1-based
    int         col;  // 0-based column of the name
    bool        isFunctionLike;
    std::vector<std::string> params;
    std::vector<std::optional<std::string>> defaults; // parallel to params
    std::string filePath;
    std::string body; // empty from a library DB built before schema v10
    std::string doc;  // plan.md §6.31; empty from a library DB built before schema v11
};

// One `include of a file, as replaceIncludeSites stores it (paths, not ids).
struct IncludeSiteRecord {
    std::string file;      // the included file
    std::string includer;  // the file holding the `include
    int         line{0};   // its 1-based line in `includer`
    std::string scope;     // the scope chain open there ("" = compilation unit)
};

// One recorded `include of a file (schema v16 include_sites), read back.
struct IncludeSiteRow {
    std::string primaryPath;  // the compiled file whose compile saw the `include
    std::string includerPath; // the file holding the `include
    int         line{0};      // its 1-based line in includerPath
    std::string scope;        // the scope chain open there ("" = compilation unit)
    std::string schema;       // "" = this DB, "lib0." ... = an attached library DB
};

struct UnitOrder; // symbol_database.cpp

// Typed access layer over the svlsp SQLite schema.
// All methods operate on the database reference supplied at construction.
class SymbolDatabase {
public:
    explicit SymbolDatabase(Database& db);

    // ATTACHes each path in `paths` read-only onto this connection under a
    // generated alias ("lib0", "lib1", ...) so the cross-file symbol
    // queries below (findSymbolsByName, findSymbolsByNamePrefix,
    // findSymbolsInScope, findSymbolsVisibleAt) also search it -- the
    // "attach-and-query" shape for pre-built/shared library DBs (plan.md
    // §6.19), modeled on clangd's query-time MergedIndex rather than a
    // physical merge. A path already attached (by an earlier call, e.g. a
    // second discovered project sharing the same library) is skipped, not
    // re-attached under a second alias. Throws (via Database::prepare/
    // Statement::step) if `path` can't be opened, or if attaching would
    // exceed SQLite's default 10-attached-databases-per-connection limit.
    //
    // Deliberately NOT extended to: scopeAtPosition/scopeKindAtPosition/
    // enclosingClassNameAt (a (path, line) cursor position is always inside
    // a project's own edited file, never a read-only attached library
    // file); unresolvedInstantiatedTypeNames/instantiationsOfType (module/
    // interface instantiation resolution against an attached DB -- library
    // content reused this way is expected to be import'd, not
    // instantiated); or export-chain traversal inside findSymbolsVisibleAt
    // (collectExportedImports/fileIdForPackage only ever look in this
    // connection's own main schema, so `export pkg::*` re-exporting a
    // package that itself lives in an attached DB isn't followed) -- all
    // disclosed limitations for this first cut, not oversights.
    void attachLibraryDbs(const std::vector<std::string>& paths);

    // Detaches and attaches `path` again under its alias, so this
    // connection sees the file now at `path` (a library DB rebuilt and
    // renamed into place, plan.md §6.34 S7). A no-op if it isn't attached.
    // Not inside a transaction.
    void reattachLibraryDb(const std::string& path);

    // Persists `dirs` (in order) into *this connection's own main schema's*
    // library_include_dirs table -- overwriting whatever was stored there
    // before. Called once by LibraryDbBuilder::build, right after building
    // a library DB, so the DB file itself records the includeDirs it was
    // built with (plan.md §6.19 piece 4). Never called by the live server's
    // own :memory: DB -- there's nothing for it to record.
    void setLibraryIncludeDirs(const std::vector<std::string>& dirs);

    // Reads back whatever setLibraryIncludeDirs stored on *this
    // connection's own main schema* (never an attached one -- this is meant
    // to be called on a throwaway SymbolDatabase opened directly against a
    // library .db file, not the live project's own connection), in original
    // order. Returns {} if the table doesn't exist at all (a DB built
    // before this feature existed) or nothing was ever stored -- both
    // treated as "this library has no includeDirs to contribute," not an
    // error.
    std::vector<std::string> libraryIncludeDirs() const;

    // Persists `version` (e.g. SVLSP_GIT_VERSION) into *this connection's own
    // main schema's* library_build_info table -- overwriting whatever was
    // stored there before. Called once by LibraryDbBuilder::build, right
    // after building a library DB, so the DB file records which svlsp build
    // produced it. Never called by the live server's own :memory: DB.
    void setBuiltByVersion(const std::string& version);

    // Reads back whatever setBuiltByVersion stored on *this connection's own
    // main schema*. Returns "" if the table doesn't exist (a DB built before
    // this feature existed) or nothing was ever stored -- both treated as
    // "unknown version," not an error.
    std::string builtByVersion() const;

    // Forces every subsequent CompilationController::compile call against
    // this connection to be a cache miss (full reparse), by deleting every
    // row from `files` -- ON DELETE CASCADE takes symbols/diagnostics/
    // imports/instantiations with it. Used by LibraryDbBuilder::build when
    // builtByVersion() doesn't match the svlsp binary about to rebuild the
    // DB: the per-file content-hash cache alone can't detect that the
    // *parser itself* changed, only that file content didn't.
    void resetAllFiles();

    // Insert or update the file record for `path`, recording `contentHash`.
    // Returns the file_id (stable across calls for the same path). A
    // changed hash clears the row's inputs_fp: its rows no longer come from
    // the compile that fingerprint describes.
    int64_t upsertFile(const std::string& path, const std::string& contentHash);

    // Return the stored content hash for `path`, or "" if the file is unknown.
    std::string getFileHash(const std::string& path) const;

    // A file's recorded identity (schema v17, plan.md §6.34 S1).
    struct StoredFile {
        std::string hash;
        int64_t     size{-1};    // -1: no stat data
        int64_t     mtimeNs{0};
        int64_t     statNs{0};   // when size / mtime were taken
        std::string inputsFp;    // "" unless compiled on its own, unchanged since
    };
    std::optional<StoredFile> storedFile(const std::string& path) const;

    // `path`'s file_id, or -1 if unknown.
    int64_t fileIdFor(const std::string& path) const;

    // Records file `fileId`'s identity and inputs fingerprint.
    void setFileIdentity(int64_t fileId, const StoredFile& identity);

    // Deletes the rows a compile wrote for file `fileId` -- symbols (and
    // their docs), diagnostics of every source, imports, instantiations,
    // macros -- keeping its `files` row. For a file a unit no longer
    // includes and no other unit does (plan.md §6.34 S1).
    void clearFileRows(int64_t fileId);

    // Replaces the include sites recorded by `primaryFileId`'s compile
    // (schema v16): one per included file, the first `include of it.
    // Includer and included files missing from `files` are added (hash "").
    // Returns the files the replaced sites included.
    std::vector<std::string> replaceIncludeSites(int64_t primaryFileId, const std::string& primaryPath,
                             const std::vector<IncludeSiteRecord>& sites);

    // Every recorded `include of `path`, from this DB first, then each
    // attached library DB (one built before v16 has none), each ordered by
    // (primary path, includer path, line). {} for a file never included.
    std::vector<IncludeSiteRow> includeSitesOf(const std::string& path) const;

    // The `include sites written in `includerPath` (this DB): {1-based line,
    // the included file}, one per line, by line. Where units differ on a
    // line's file, the one of the unit compiled last (plan.md §6.60 D1).
    std::vector<std::pair<int, std::string>> includesWrittenIn(const std::string& includerPath) const;

    // Every file `primaryPath`'s compile included, each with its first
    // `include site (scope left ""), in the order the compile recorded them:
    // this DB's first, then each attached library DB's for files not seen
    // yet. {} for a file whose compile included nothing.
    std::vector<IncludeSiteRecord> includeSitesOfUnit(const std::string& primaryPath) const;

    // The include site svlsp takes `path`'s context from: the first of
    // includeSitesOf. A file compiled on its own is seeded from it
    // (CompilationController::compile), and a position none of the file's
    // own scope rows contains is in its scope (scopeAtPosition).
    std::optional<IncludeSiteRow> includeContextOf(const std::string& path) const;

    // The macros the compile of `site.primaryPath` recorded (in site.schema),
    // from the primary and every file it includes, except those defined in
    // `excludePath` -- what an included file compiled on its own is seeded
    // with. Not only those defined before the `include: a superset.
    std::vector<MacroRow> macrosOfUnit(const IncludeSiteRow& site,
                                       const std::string& excludePath) const;

    // The imports that apply in `path`: its own, then those of each file
    // that includes it in its include context, up to that compile's primary
    // (an `import` in a package that `include's `path`). Each row's scope
    // is where the import is written; callers keep those on the position's
    // scope chain.
    std::vector<ImportRow> importsVisibleFrom(const std::string& path) const;

    // True if `scope` names a package (a top-level Package row, this DB or
    // an attached one).
    bool isPackage(const std::string& scope) const;

    // --- Protected code (plan.md §6.41) -------------------------------------

    // Replaces `fileId`'s protected regions (each row's filePath unused).
    void replaceProtectedRegions(int64_t fileId, const std::vector<ProtectedRegionRow>& regions);
    // Every protected region, this DB's then each attached library DB's (one
    // built before schema v21 has none).
    std::vector<ProtectedRegionRow> protectedRegions() const;
    // The region of `regions` that could declare the unresolved name at
    // `path` / `pos`, nullopt if none: for a Type, one in a scope on the
    // position's chain, then in a package imported there, then one at
    // compilation-unit level; a qualified Type (`qualifier` "p" or "p::C")
    // looks in that scope, and at unit level only when `p` itself is
    // unknown. A Package or a Design: unit level; a PackageItem: in the
    // package `qualifier`.
    std::optional<ProtectedRegionRow> protectedRegionReaching(
        const std::vector<ProtectedRegionRow>& regions, ProtectedReach reach,
        const std::string& path, SrcPos pos, const std::string& qualifier = "") const;
    // Whether an unresolved name protected code could declare gets an
    // Information note (the default) or no diagnostic at all
    // (initializationOptions.svlsp.protectedNotes, --no-protected-notes).
    void setProtectedNotes(bool on) { m_protectedNotes = on; }
    bool protectedNotes() const { return m_protectedNotes; }
    // Turns `e` (the unresolved name's diagnostic) into the note about
    // `region`; false when notes are off (drop `e`).
    bool markProtected(svfront::ParseError& e, const ProtectedRegionRow& region) const;

    // Every path in `files`, in no particular order. Used by
    // ReferencesProvider/RenameProvider (plan.md item 3) to scan every file
    // the DB knows about for a name's occurrences -- there is no reference-
    // tracking table, only declarations, so those providers fall back to a
    // lexical, cross-file text search over this file set.
    std::vector<std::string> allFilePaths() const;
    // Every attached library DB's file paths, in attach order, each once.
    // A project that compiled a library file itself has it in
    // allFilePaths() too (with its own, newer rows).
    std::vector<std::string> libraryFilePaths() const;

    // The `import`/`export` rows recorded for `path` (main schema only), in
    // no particular order; {} for an unknown path. Lets the LSP-layer
    // resolver (plan.md §6.30) rank a specific import above a wildcard one.
    std::vector<ImportRow> importsForFile(const std::string& path) const;

    // Delete all symbols for `fileId` then insert `records` in a single
    // transaction. Each record's non-empty `doc` goes to symbol_docs.
    void replaceSymbols(int64_t fileId, const std::vector<ParseRecord>& records);

    // The doc comment recorded for `sym` (plan.md §6.31), from this DB or
    // the attached library DB it came from; "" when it has none (or its
    // library was built before schema v11).
    std::string docFor(const SymbolRow& sym) const;

    // Name -> access ('local' or 'protected') of the members declared with
    // one directly in class scope `scope` (schema v13), across this DB and
    // every attached library DB (one built before v13 contributes none).
    // Members without a qualifier are absent. An extern prototype carries
    // the qualifier, so its out-of-class body's name is included through it.
    std::unordered_map<std::string, std::string> memberAccess(const std::string& scope) const;

    // Names of the members declared `static` directly in class scope `scope`
    // (schema v24, plan.md §6.44 S2), across this DB and every attached
    // library DB. A library DB built before v24 can't tell, so every member
    // name of `scope` it holds counts as static there (offered rather than
    // hidden). An extern prototype carries `static`, so its out-of-class
    // body's name is included through it.
    std::unordered_set<std::string> staticMembers(const std::string& scope) const;

    // Whether `row` (a class property) is declared `rand`/`randc` (plan.md
    // §6.70 S4). False for a row from a library DB built before schema v29.
    bool isRandMember(const SymbolRow& row) const;

    // A row's specialization data (schema v25, plan.md §6.44 S6), found by
    // its file, position, name and kind in this DB or an attached library
    // DB: a Class's parameter port names (`params`), and the `#(...)` actuals
    // of a Signal's / Typedef's declared class type or a Class's `extends`
    // (`args`), '\x1F'-joined (ParseRecord::typeParams / typeArgs). Empty
    // for a row without them, or from a library DB built before v25.
    struct TypeArgs {
        std::string params;
        std::string args;
    };
    TypeArgs typeArgsOf(const SymbolRow& row) const;

    // A Class row that may name `name` as a supertype (plan.md §6.52): its
    // base (`detail`) or one of its `implements` (schema v28) is `name` or
    // ends in `::name`. A superset (the caller resolves each written name);
    // from this DB and every attached one. `supertypes` is the row's
    // written supertype names: its base first (if any), then each
    // `implements` entry.
    struct ClassCandidate {
        SymbolRow                row;
        std::vector<std::string> supertypes;
    };
    std::vector<ClassCandidate> classesNamingSupertype(const std::string& name) const;
    // Every Class row with a supertype, as ClassCandidate (one scan per DB;
    // a walk down a whole hierarchy).
    std::vector<ClassCandidate> classesWithSupertypes() const;
    // A Class row's written supertype names, as ClassCandidate::supertypes.
    std::vector<std::string> supertypeNamesOf(const SymbolRow& row) const;

    // Delete `fileId`'s diagnostics from `source` (schema.h's
    // diagnostics.source) then insert `errors` as that source's. Other
    // sources' rows are left alone.
    void replaceDiagnostics(int64_t fileId, const std::vector<svfront::ParseError>& errors,
                            const std::string& source = "compile");
    // The same, each row with its subject (`subjects[i]` for errors[i]).
    void replaceDiagnostics(int64_t fileId, const std::vector<svfront::ParseError>& errors,
                            const std::vector<std::string>& subjects, const std::string& source);

    // Delete all imports for `fileId` then insert `imports`.
    void replaceImports(int64_t fileId, const std::vector<ImportRecord>& imports);

    // Replaces every macro recorded for `fileId` (plan.md §6.29 part A).
    // Each record's name/line/column/parameters/body are stored; `file` is
    // ignored (the caller has already partitioned by file).
    void replaceMacros(int64_t fileId, const std::vector<svfront::MacroRecord>& macros);

    // Every recorded `define of `name`, in this DB and every attached
    // library DB, ordered by (file path, line). An attached DB built before
    // the macros table existed (schema < 9) is skipped; one built before
    // macros.body (schema 9) reads with an empty body.
    std::vector<MacroRow> findMacros(const std::string& name) const;

    // Every recorded `define whose name starts with `prefix` (literally --
    // '_' and '%' are not wildcards), across attached library DBs like
    // findMacros, ordered by (name, file path, line). Workspace symbols.
    std::vector<MacroRow> findMacrosByNamePrefix(const std::string& prefix) const;

    // Delete all instantiations for `fileId` then insert `insts`.
    void replaceInstantiations(int64_t fileId, const std::vector<InstantiationRecord>& insts);

    // plan.md §6.74: the file's `bind` directives, replaced; the one whose
    // text spans `at` in `path` (main schema only, like instantiations);
    // every stored one (a project has few).
    void replaceBinds(int64_t fileId, const std::vector<BindRecord>& binds);
    std::optional<BindRow> bindAt(const std::string& path, SrcPos at) const;
    std::vector<BindRow> allBinds() const;
    // Whether any bind is stored: lets a request skip bindAt.
    bool hasBinds() const;
    // The design unit `bind`'s target names (plan.md §6.74 S3): a module /
    // interface / program of that name, else -- and always for an instance
    // path, `top.u_cpu.u_alu` (selects dropped) -- the type of the instance
    // it names, from a top-level unit or the bind's own scope. One in
    // `preferPath` wins over another of the same name. nullopt: unknown.
    std::optional<SymbolRow> bindTargetUnit(const BindRow& bind,
                                            const std::string& preferPath = "") const;
    // A top-level Module / Interface / Program named `name` (one in
    // `preferPath` first), in this DB or an attached one.
    std::optional<SymbolRow> designUnitNamed(const std::string& name,
                                             const std::string& preferPath = "") const;

    // Distinct type names instantiated somewhere with no matching Module/
    // Interface/Program declaration anywhere in the DB. Drives library resolution.
    std::vector<std::string> unresolvedInstantiatedTypeNames() const;

    // Every instantiation of `typeName`, with the referencing file's id/path
    // and the instantiation's line — used to attach a diagnostic to each
    // referencing file when `typeName` can't be resolved by LibraryResolver.
    std::vector<InstantiationRow> instantiationsOfType(const std::string& typeName) const;

    // Insert-only: appends diagnostics from `source`, about `subject`,
    // without deleting existing rows for `fileId` (unlike replaceDiagnostics).
    void appendDiagnostics(int64_t fileId, const std::vector<svfront::ParseError>& extra,
                           const std::string& source = "compile",
                           const std::string& subject = "");

    // Deletes every diagnostic from `source`, in every file.
    void clearDiagnostics(const std::string& source);
    // Whether any file has a diagnostic from `source`.
    bool hasDiagnosticsFrom(const std::string& source) const;

    // Every diagnostic from `source` in this DB (not attached ones), with
    // its subject, ordered by (file, line, col).
    std::vector<SubjectDiagnosticRow> diagnosticsFromSource(const std::string& source) const;

    // Deletes the diagnostics from `source` of every file in `paths`.
    void clearDiagnostics(const std::string& source, const std::vector<std::string>& paths);

    // Deletes `fileId`'s diagnostics from `source` at (line, col).
    // Whether a row was there to delete.
    bool deleteDiagnostic(int64_t fileId, int line, int col, const std::string& source);

    // Re-anchors `fileId`'s 'library' diagnostics (LibraryResolver's
    // unresolved instantiations) to its current instantiations, once a
    // recompile has replaced them: each module name (subject) they were
    // about gets one row per instantiation of it still in the file, or none
    // once something declares it (unresolvedInstantiationDiagnostic). Returns
    // the resulting rows. Never adds a
    // name that had no row (library resolution only runs on a project
    // compile).
    std::vector<svfront::ParseError> refreshLibraryDiagnostics(int64_t fileId);

    // Delete all file_includes rows where `fileId` is the includer, then
    // insert one row per path in `includedPaths` (each already upserted into
    // `files` by the caller). Records "fileId's own compiled unit
    // transitively includes each of these files" (plan.md §6.4) — called on
    // every real recompile, never on a cache hit.
    void replaceFileIncludes(int64_t fileId, const std::vector<std::string>& includedPaths);

    // Every file whose own compiled unit `` `include ``s `path` — the
    // reverse of replaceFileIncludes, used to find who needs a forced
    // recompile when `path` itself changes (plan.md §6.4). {} if nothing
    // includes `path`, or `path` is unknown.
    std::vector<std::string> includersOf(const std::string& path) const;

    // The files `path`'s own compiled unit includes (replaceFileIncludes'
    // list for it), sorted. {} if none, or `path` is unknown.
    std::vector<std::string> includedFilesOf(const std::string& path) const;

    // The `include directives the last compile of `primaryFileId` followed
    // (schema v17, plan.md §6.34 S1), replacing the previous ones.
    void replaceIncludeDirectives(int64_t primaryFileId,
                                  const std::vector<svfront::IncludeDirective>& directives);
    // Those of `path`'s last compile, in order. {} if none or unknown.
    std::vector<svfront::IncludeDirective> includeDirectivesOf(const std::string& path) const;

    // The connection this works on (a Database::Transaction around several
    // writes, plan.md §6.34 S5).
    Database& database() const { return m_db; }

    // Forgets every cached query result: another connection committed
    // (a reader's, plan.md §6.34 S5).
    void clearCaches() const { clearIncludeCaches(); }

    // After the Database was reopened on another file (plan.md §6.34 S3):
    // forgets the attached library DBs and every cached query result.
    void connectionChanged()
    {
        m_attachedLibraryPaths.clear();
        m_libRandKeys.clear();
        clearIncludeCaches();
    }

    // --- Projects and refresh (schema v18, plan.md §6.34 S2) ---------------

    // Deletes `path`'s `files` row and, through ON DELETE CASCADE, every row
    // that names it: its symbols, docs, diagnostics, imports,
    // instantiations, macros, include sites and directives, file_includes
    // on both sides, project_units and unit_checks. False if unknown.
    bool removeFile(const std::string& path);

    struct ProjectInfo {
        std::string configFp;
        std::string svlspVersion;
    };
    std::optional<ProjectInfo> projectInfo(const std::string& configPath) const;
    void setProjectInfo(const std::string& configPath, const ProjectInfo& info);

    // The units project `configPath`'s last refresh compiled, with their
    // origin ('config' or 'library'), by path.
    std::vector<std::pair<std::string, std::string>> projectUnits(
        const std::string& configPath) const;
    void addProjectUnit(const std::string& configPath, int64_t fileId, const std::string& origin);
    void removeProjectUnit(const std::string& configPath, int64_t fileId);
    // Whether a project other than `configPath` has `fileId` as a unit.
    bool isUnitOfOtherProject(const std::string& configPath, int64_t fileId) const;

    // A unit's stored check inputs (unit_checks): replaced per kind; "" data
    // deletes the row.
    void replaceUnitChecks(int64_t fileId, const std::string& kind, const std::string& data);
    // A unit's macro reads (plan.md §6.43): name -> what it found ("" = none).
    void replaceMacroReads(int64_t fileId, const std::map<std::string, svfront::MacroRead>& reads);
    std::map<std::string, std::string> macroReadsOf(int64_t fileId) const;
    // Where the `define of `name` that `path`'s compile inherited is: the
    // file and 1-based line, from the reads of `path`'s own unit, or of the
    // unit it is `include'd in. nullopt when the compile didn't inherit it.
    std::optional<std::pair<std::string, int>> inheritedMacroAt(const std::string& path,
                                                               const std::string& name) const;
    // The units that read any of `names` (all units with reads when `all`),
    // by path, sorted.
    std::vector<std::string> unitsReadingMacros(const std::vector<std::string>& names,
                                                bool all = false) const;
    // Every unit with stored check inputs, by primary path, sorted by path.
    std::vector<std::string> unitsWithChecks() const;
    // The names `fileId`'s stored checks are about (plan.md §6.48 S3).
    void replaceUnitCheckNames(int64_t fileId, const std::set<std::string>& names);
    // The units whose stored checks are about one of `names`, by path.
    std::vector<std::string> unitsCheckingNames(const std::unordered_set<std::string>& names) const;
    // Whether every unit with stored calls/types/imports has its names
    // (a DB from before v26 doesn't until each unit recompiles).
    bool unitCheckNamesComplete() const;
    // `fileId`'s stored `kind` data, "" if none.
    std::string unitChecks(int64_t fileId, const std::string& kind) const;

    // What `fileId` was last linted with (plan.md §6.50 D6): (text hash,
    // rules hash), nullopt when never.
    std::optional<std::pair<std::string, std::string>> lintState(int64_t fileId) const;
    void setLintState(int64_t fileId, const std::string& textHash, const std::string& rulesHash);
    // Forgets every file's lint state (the rules changed or went).
    void clearLintState();

    // One declaration of a unit, as a refresh compares them (plan.md §6.34
    // D3): its scope, name and kind, and a port's detail (which says
    // whether it has a default).
    struct Declaration {
        std::string scope, name, kind, detail;
        bool operator<(const Declaration& o) const
        {
            return std::tie(scope, name, kind, detail) < std::tie(o.scope, o.name, o.kind, o.detail);
        }
        bool operator==(const Declaration& o) const
        {
            return std::tie(scope, name, kind, detail) == std::tie(o.scope, o.name, o.kind, o.detail);
        }
    };
    // The declarations of the files of `primaryPath`'s unit (the primary and
    // every file it includes), sorted. {} for an unknown file.
    std::vector<Declaration> declarationsOfUnit(const std::string& primaryPath) const;

    // Each file with diagnostics (this DB) and a digest of them, by path.
    std::unordered_map<std::string, std::string> diagnosticsDigest() const;

    // Whether `fileId` declares a Module/Interface/Program that something in
    // this DB outside `fileId` instantiates.
    bool declaresInstantiatedDesign(int64_t fileId) const;

    // LSP query helpers (used by Phase-6 feature providers).
    std::vector<SymbolRow>     symbolsForFile(const std::string& path) const;
    std::vector<SymbolRow>     findSymbolsByName(const std::string& name) const;
    std::vector<DiagnosticRow> diagnosticsForFile(const std::string& path) const;

    // Whether this DB or an attached library DB declares package `pkg`.
    bool packageKnown(const std::string& pkg) const;

    // Whether `pkg::name` names something (the import check, plan.md
    // §6.37): `pkg` declares `name`, or exports it -- `export q::name`,
    // `export q::*` of a package q that provides it, or `export *::*`
    // (taken to cover any name: what it re-exports isn't worked out).
    // Exports are followed in this DB and every attached one.
    bool packageProvides(const std::string& pkg, const std::string& name) const;

    // The rows package `pkg` re-exports but doesn't declare (LRM 26.6):
    // each `export q::name` gives q's `name`, each `export q::*` all of q's
    // members, followed through q's own exports in turn; `export *::*` is
    // not followed. With `name`, only the rows of that name. What `pkg`
    // declares itself is findSymbolsInScope(pkg).
    std::vector<SymbolRow> reexportedMembers(const std::string& pkg,
                                             const std::string& name = {}) const;

    // All symbols whose direct enclosing scope equals `scope`
    // (pass "" for top-level symbols).  Ordered by name. With `name`, only
    // the rows of that name.
    std::vector<SymbolRow> findSymbolsInScope(const std::string& scope,
                                              const std::string& name = {}) const;

    // The Port rows declared directly in `scope` (a module/interface/
    // program or a function/task's qualified scope), in declaration order
    // (file, line, column). An extern method's prototype and its
    // out-of-class body declare the same parameters in the same scope
    // (plan.md §6.30 step D); only the first declaration's ports are kept
    // -- the list stops at the first repeated name -- so callers never see
    // each parameter twice, and a default written only on the prototype
    // (which precedes the body in the same file) still applies.
    std::vector<SymbolRow> portsOf(const std::string& scope) const;

    // The scopes among `scopes` that declare a TypeParameter (a
    // parameterized class's own scope), in one query per chunk.
    std::unordered_set<std::string> scopesWithTypeParameters(
        const std::vector<std::string>& scopes) const;

    // One scope's Port rows put in declaration order (file, line, column)
    // and cut at the first repeated name, as portsOf returns them.
    static std::vector<SymbolRow> firstPortSet(std::vector<SymbolRow> ports);

    // portsOf for many scopes in one query per chunk (plan.md §6.46 S1):
    // scope -> its ports, ordered and de-duplicated as portsOf does. A
    // scope with no ports has no entry.
    std::unordered_map<std::string, std::vector<SymbolRow>> portsOfScopes(
        const std::vector<std::string>& scopes) const;

    // Cross-file prefix search: symbols whose name starts with `prefix`.
    // Used for workspace/symbol queries and completion filtering.
    std::vector<SymbolRow> findSymbolsByNamePrefix(const std::string& prefix) const;

    // Returns the full scope path (e.g. "MyModule::MyClass::myFunc") of the
    // innermost scope-defining symbol that contains `pos` in `path`. Outside
    // all of the file's own scope rows it is the file's include scope (""
    // for a compiled file). Block scopes (begin/end, fork/join, generate,
    // for/foreach; plan.md §6.30) count unless `withBlocks` is false, which
    // gives the innermost design unit, package, class or subroutine instead.
    std::string scopeAtPosition(const std::string& path, SrcPos pos, bool withBlocks = true) const;

    // scopeAtPosition (with blocks) for a caller asking about many positions
    // in one file: the file's scope rows once, then scopeAt for each
    // position, with `outside` the scope beyond them all (the include
    // context's, scopeOutside).
    std::vector<ScopeSpan> scopeSpansOf(const std::string& path) const;
    // The scope rows (design units, packages, classes, subroutines, named
    // and unnamed blocks, ...) declared in `path`, in this DB or an attached
    // one (plan.md §6.54: the caller a call sits in, in a library file too).
    std::vector<SymbolRow> scopeRowsOfFile(const std::string& path) const;
    std::string scopeOutside(const std::string& path) const;
    static std::string scopeAt(const std::vector<ScopeSpan>& spans, SrcPos pos,
                               const std::string& outside);

    // Returns the ParseRecordKind string (e.g. "Module", "Class", "Function")
    // of the innermost scope-defining symbol that contains `pos` in `path`.
    // Outside all of the file's own scope rows it is the kind of the file's
    // include scope, "" at the top level (compilation unit). Sibling of
    // scopeAtPosition, same query shape, used by keyword completion's
    // context-legality check (src/lsp/sv_keywords.h). Never "Block": inside
    // a block it reports the enclosing unit's kind.
    std::string scopeKindAtPosition(const std::string& path, SrcPos pos) const;

    // Returns the bare name of the nearest enclosing `Class` scope that
    // contains `line` in `path` -- unlike scopeAtPosition/scopeKindAtPosition
    // (which report the innermost scope of *any* kind), this specifically
    // finds the nearest Class ancestor even when the cursor is nested inside
    // one of its methods (innermost scope kind there is Function, not
    // Class). Inside an out-of-class method body (`function void C::m();`
    // after `endclass`, plan.md §6.30 step D) it's the class named on the
    // body's scope chain. "" when no enclosing class exists. Powers
    // `this`/`super` resolution in chained dot-completion (plan.md §6.14).
    std::string enclosingClassNameAt(const std::string& path, SrcPos pos) const;

    // The qualified scopes of the classes enclosing `line` in `path`,
    // innermost first: the class itself, then any class it's nested in
    // ("p::Outer::Inner", "p::Outer"). Inside an out-of-class method body
    // that's the body's class. Empty outside any class.
    std::vector<std::string> enclosingClassScopesAt(const std::string& path, SrcPos pos) const;

    // `innermost` followed by each enclosing scope, ending with "" (top
    // level): "p::C::m" -> {"p::C::m", "p::C", "p", ""}.
    static std::vector<std::string> scopeChain(const std::string& innermost);

    // The first of `rows` (non-empty) declared in `curPath`, else the first
    // -- the simpler half of lsp::pickBestSymbol, for svlsp_db code, which
    // has no dependency on svlsp_lib.
    static const SymbolRow& pickSameFilePreferred(const std::vector<SymbolRow>& rows,
                                                  const std::string& curPath);

    // All symbols visible from `(path, line)`: every symbol in the scope chain
    // at that position (local → enclosing scopes; a package's from every
    // file, since a package is often spread over `include'd files) plus all
    // top-level symbols from every file.  Outside a class, a name declared
    // later in the compilation unit is left out (keepDeclaredBefore).
    // Ordered innermost-scope-first, then by name. With `name`, only the
    // rows of that name -- the same rows the unfiltered set has of it, but
    // without fetching the rest (a bare-name lookup inside uvm_pkg would
    // otherwise read all of its members). `chain`, if the caller has it, is
    // scopeChain(scopeAtPosition(path, pos)).
    std::vector<SymbolRow> findSymbolsVisibleAt(const std::string& path, SrcPos pos,
                                                const std::string& name = {},
                                                const std::vector<std::string>* chain = nullptr) const;

    // `className`'s own `extends` ancestor chain (plan.md §6.26): starts
    // with `className`'s own fully-qualified scope name ("MyPkg::MyClass"
    // form), then walks outward one class at a time via each Class symbol's own single
    // recorded parent name (`detail` -- see enterClass_declaration/
    // enterInterface_class_declaration, sv_tree_walker.cpp; no dedicated
    // inheritance-edge table exists yet). Returns {} if `className` isn't a
    // known Class at all -- a package name, an unresolved typedef alias
    // (e.g. UVM's own `typedef uvm_object_registry#(T) type_id;` idiom), or
    // a genuine unknown -- callers rely on this emptiness to tell "known
    // class, safe to walk its hierarchy" apart from "not a class, don't
    // guess," per this section's fail-closed design. A class typedef is
    // followed to the type it aliases, looked up from the typedef's own
    // scope outward. A same-named-class collision is broken by
    // pickSameFilePreferred (`curPath`). A cycle guard
    // stops the walk if a class ever (directly or transitively) names
    // itself as its own ancestor, rather than looping forever.
    std::vector<std::string> baseClassChain(const std::string& className,
                                             const std::string& curPath) const;

private:
    Database& m_db;
    std::vector<std::string> m_attachedLibraryPaths; // dedup guard for attachLibraryDbs
    // The files with a `bind` (plan.md §6.74), read on first use, until
    // replaceBinds: a lookup outside them skips bindAt's query.
    mutable std::optional<std::unordered_set<std::string>> m_bindFiles;
    const std::unordered_set<std::string>& bindFiles() const;
    bool m_protectedNotes{true}; // plan.md §6.41

    // includeSitesOf / includeSitesOfUnit results, by path. Every visible-
    // set query reads them (scopeAtPosition, keepDeclaredBefore), and
    // include_sites only changes through replaceIncludeSites, resetAllFiles
    // and attachLibraryDbs, which clear them.
    mutable std::unordered_map<std::string, std::vector<IncludeSiteRow>>    m_includeSitesCache;
    mutable std::unordered_map<std::string, std::vector<IncludeSiteRecord>> m_unitSitesCache;
    // keepDeclaredBefore's unit order: each file's key prefix, by the
    // unit's primary path; and each file's primary.
    mutable std::unordered_map<std::string, std::shared_ptr<const UnitOrder>> m_unitOrderCache;
    mutable std::unordered_map<std::string, std::string> m_unitPrimaryCache;
    const UnitOrder& unitOrderFor(const std::string& path) const;

    // §6.68's shadowing clause for library arm `libIndex`, or "" when that
    // library holds no file that the main DB (with symbols) or an earlier
    // library also holds -- the usual case, where the clause's per-row
    // lookups would only cost time. Which libraries overlap is cached, keyed
    // on this connection's change count, so a write here recomputes it; a
    // commit by another connection, an attach and a reattach clear it
    // (clearIncludeCaches).
    std::string shadowClause(size_t libIndex) const;
    std::vector<std::string> shadowClauses() const; // one per attached library
    // SQL true when a Module/Interface/Program named `nameExpr` is declared
    // in the project or an attached library DB (a shadowed one skipped).
    std::string designUnitDeclaredSql(const std::string& nameExpr) const;
    // isRandMember's library half: each attached library's rand members, as
    // randKey()s, loaded on first use. A library DB only changes through
    // attachLibraryDbs / reattachLibraryDb, which reset it.
    mutable std::vector<std::unordered_set<std::string>> m_libRandKeys;
    mutable std::vector<char> m_libShadowed;
    mutable std::string m_libShadowedKey;
    void clearIncludeCaches() const
    {
        m_libShadowedKey.clear();
        m_includeSitesCache.clear();
        m_unitSitesCache.clear();
        m_unitOrderCache.clear();
        m_unitPrimaryCache.clear();
    }

    // Runs "SELECT <symbol cols> FROM symbols s JOIN files f ON f.id=s.file_id
    // WHERE <cond>" (cond must reference only s/f and exactly one `?`)
    // against this connection's main schema, UNION ALL'd with the same
    // shape against every attached library schema (plan.md §6.19),
    // `bindValue` bound identically in each arm. No ORDER BY -- like
    // findSymbolsVisibleAt's own established precedent, callers sort the
    // result in C++ rather than relying on ORDER BY across a UNION ALL.
    std::vector<SymbolRow> queryAcrossAttachedDbs(
        const std::string& cond, const std::string& bindValue) const;
    // The same with `cond` taking one `?` per `bindValues` entry, in order.
    std::vector<SymbolRow> queryAcrossAttachedDbs(
        const std::string& cond, const std::vector<std::string>& bindValues) const;
    // Rows of `kind` whose scope is one of `scopes` (deduplicated), in
    // queries chunked under SQLite's host-parameter limit.
    std::vector<SymbolRow> rowsOfKindInScopes(const std::string& kind,
                                              std::vector<std::string> scopes) const;

    // The macros-table counterpart: `cond` references only m/f and exactly
    // one `?`. Unordered.
    std::vector<MacroRow> queryMacros(const std::string& cond,
                                      const std::string& bindValue) const;
    static MacroRow macroRowFromStmt(Database::Statement& stmt);

    std::vector<ImportRow> importsForFileId(int64_t fileId) const;

    // {package, item} of each `export` package `pkg` writes, in this DB and
    // every attached one ({"*", "*"} for `export *::*`).
    std::vector<std::pair<std::string, std::string>> exportsOfPackage(const std::string& pkg) const;

    // The file_id of the file that declares top-level package `pkgName`,
    // or -1 if no such package is known.
    int64_t fileIdForPackage(const std::string& pkgName) const;

    // Recursively resolves `export pkg::*` / `export pkg::item` declarations
    // reachable from `pkgName`, appending re-exported wildcard package names
    // and specific {pkg, name} imports. `visited` guards against export cycles.
    void collectExportedImports(
        const std::string& pkgName,
        std::vector<std::string>& outWildcardPkgs,
        std::vector<std::pair<std::string, std::string>>& outSpecific,
        std::vector<std::string>& visited) const;

    // Declare-before-use (plan.md §6.30, "Follow-up: forward typedefs and
    // declare-before-use"), applied to findSymbolsVisibleAt's rows: drops a
    // Signal/Parameter/Typedef/Class/EnumLiteral/Genvar row of a non-class
    // scope on `scopes` declared after `pos` in the compilation unit's
    // include order, unless a forward typedef of it (same scope and name)
    // comes at or before `pos`; then drops each forward typedef row whose
    // real declaration remains.
    void keepDeclaredBefore(std::vector<SymbolRow>& rows, const std::string& path, SrcPos pos,
                            const std::vector<std::string>& scopes) const;
};
