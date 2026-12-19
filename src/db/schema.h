#pragma once

namespace db {

// Current schema version.  Increment and add a migration in Database::initSchema
// whenever the schema changes.
inline constexpr int SCHEMA_VERSION = 30;

// DDL executed on a fresh (version-0) database — always reflects the latest schema.
inline constexpr const char* SCHEMA_DDL = R"sql(
CREATE TABLE schema_version (
    version INTEGER NOT NULL
);

-- A file's identity (schema v17, plan.md §6.34 S1): content_hash is the
-- SHA-256 of the text last compiled for it (an included file: as read from
-- disk). size and mtime_ns are its stat data taken at stat_ns just before
-- that text was read (size -1: none -- the text was an unsaved buffer, or
-- the row predates v17). inputs_fp is set on a file compiled on its own:
-- the fingerprint of everything that compile's result depends on, cleared
-- when another compile rewrites its rows.
CREATE TABLE files (
    id           INTEGER PRIMARY KEY AUTOINCREMENT,
    path         TEXT    NOT NULL UNIQUE,
    content_hash TEXT    NOT NULL,
    parsed_at    INTEGER NOT NULL DEFAULT (strftime('%s','now')),
    size         INTEGER NOT NULL DEFAULT -1,
    mtime_ns     INTEGER NOT NULL DEFAULT 0,
    stat_ns      INTEGER NOT NULL DEFAULT 0,
    inputs_fp    TEXT    NOT NULL DEFAULT ''
);

-- `access` is a class member's access qualifier: 'local', 'protected' or ''
-- (schema v13). `end_col` is a scope row's end column (0-based, just past
-- its last token; schema v15): it spans (line, col) to (end_line, end_col).
-- 0 means unknown, and the scope then spans its whole end line.
-- `is_static` is 1 for a class member declared `static` (schema v24, plan.md
-- §6.44 S2); an out-of-class method body never carries it (its extern
-- prototype does). `type_params` / `type_args` (schema v25, plan.md §6.44
-- S6), '\x1F'-joined: a Class row's parameter port names in order; the
-- `#(...)` actuals of the class type a Signal / Typedef is declared with, or
-- of a Class's `extends` (a named one written `.N(text)`). `implements`
-- (schema v28, plan.md §6.52 S3), '\x1F'-joined: a Class row's `implements`
-- interface classes, or an interface class's `extends` after the first
-- (the first is its detail), each as written without `#(...)`. `is_rand`
-- (schema v29, plan.md §6.70 S4) is 1 for a `rand`/`randc` class property.
CREATE TABLE symbols (
    id       INTEGER PRIMARY KEY AUTOINCREMENT,
    file_id  INTEGER NOT NULL REFERENCES files(id) ON DELETE CASCADE,
    kind     TEXT    NOT NULL,
    name     TEXT    NOT NULL,
    line     INTEGER NOT NULL,
    col      INTEGER NOT NULL,
    parent   TEXT    NOT NULL DEFAULT '',
    detail   TEXT    NOT NULL DEFAULT '',
    end_line INTEGER NOT NULL DEFAULT 0,
    scope    TEXT    NOT NULL DEFAULT '',
    access   TEXT    NOT NULL DEFAULT '',
    end_col  INTEGER NOT NULL DEFAULT 0,
    is_static INTEGER NOT NULL DEFAULT 0,
    type_params TEXT NOT NULL DEFAULT '',
    type_args   TEXT NOT NULL DEFAULT '',
    implements  TEXT NOT NULL DEFAULT '',
    is_rand     INTEGER NOT NULL DEFAULT 0
);

-- Exact-name lookup (workspace/definition queries).
CREATE INDEX idx_symbols_name       ON symbols(name);
-- All symbols in a file (document-symbol and diagnostics queries).
CREATE INDEX idx_symbols_file_id    ON symbols(file_id);
-- All symbols whose direct enclosing scope is X (completion, hover context).
CREATE INDEX idx_symbols_scope      ON symbols(scope);
-- Scope + name together (context-aware exact lookup).
CREATE INDEX idx_symbols_scope_name ON symbols(scope, name);
-- Position queries: find which scope contains a given line.
CREATE INDEX idx_symbols_file_line  ON symbols(file_id, line, end_line);

CREATE TABLE diagnostics (
    id      INTEGER PRIMARY KEY AUTOINCREMENT,
    file_id INTEGER NOT NULL REFERENCES files(id) ON DELETE CASCADE,
    line    INTEGER NOT NULL,
    col     INTEGER NOT NULL,
    message TEXT    NOT NULL,
    -- Who produced the row, so each producer replaces only its own:
    -- 'compile' (CompilationController: parse errors, missing arguments) or
    -- 'library' (LibraryResolver's unresolved instantiations).
    source  TEXT    NOT NULL DEFAULT 'compile',
    -- What the row is about, where its producer needs it: the module name
    -- of a 'library' row, so a recompile can re-anchor it.
    subject TEXT    NOT NULL DEFAULT '',
    -- LSP DiagnosticSeverity (schema v16): 1 = error and 3 = information.
    -- end_col (schema v19): the 0-based, end-exclusive end column on
    -- `line`; 0 = a one-character range. 'include' rows cover their
    -- directive. (No comment between the two: SQLite's DROP COLUMN
    -- rewrites this text.)
    severity INTEGER NOT NULL DEFAULT 1,
    end_col  INTEGER NOT NULL DEFAULT 0
);

CREATE INDEX idx_diagnostics_file_id ON diagnostics(file_id);

CREATE TABLE imports (
    id        INTEGER PRIMARY KEY AUTOINCREMENT,
    file_id   INTEGER NOT NULL REFERENCES files(id) ON DELETE CASCADE,
    pkg_name  TEXT    NOT NULL,
    item      TEXT    NOT NULL,           -- symbol name, or "*" for wildcard import
    -- 1 for `export pkg::item`, 0 for plain import.
    is_export INTEGER NOT NULL DEFAULT 0,
    -- The scope the import is written in (empty for the compilation unit;
    -- else e.g. m or p or m::f). It applies only where that scope is on
    -- the scope chain of the position being looked up. (No commas here:
    -- DROP COLUMN finds the start of this column by scanning back to one.)
    scope     TEXT    NOT NULL DEFAULT ''
);

CREATE INDEX idx_imports_file_id ON imports(file_id);

-- conditional (schema v20): 1 for an instantiation inside an if/case
-- generate branch (plan.md §6.39 S3). (No comment inside the table: SQLite's
-- DROP COLUMN rewrites its text.)
CREATE TABLE instantiations (
    id        INTEGER PRIMARY KEY AUTOINCREMENT,
    file_id   INTEGER NOT NULL REFERENCES files(id) ON DELETE CASCADE,
    type_name TEXT    NOT NULL,
    inst_name TEXT    NOT NULL DEFAULT '',
    line      INTEGER NOT NULL,
    conditional INTEGER NOT NULL DEFAULT 0
);

CREATE INDEX idx_instantiations_file_id   ON instantiations(file_id);
CREATE INDEX idx_instantiations_type_name ON instantiations(type_name);

-- `bind` directives (schema v30, plan.md §6.74 S1): target is a module /
-- interface name, or with instance_form an instance's hierarchical path;
-- target_instances the `: u1, u2` list, '\x1F'-joined. Lines 1-based,
-- columns 0-based; (end_line, end_col) is just past the closing ';'.
CREATE TABLE binds (
    id               INTEGER PRIMARY KEY AUTOINCREMENT,
    file_id          INTEGER NOT NULL REFERENCES files(id) ON DELETE CASCADE,
    line             INTEGER NOT NULL,
    col              INTEGER NOT NULL,
    end_line         INTEGER NOT NULL,
    end_col          INTEGER NOT NULL,
    scope            TEXT    NOT NULL DEFAULT '',
    target           TEXT    NOT NULL,
    target_line      INTEGER NOT NULL,
    target_col       INTEGER NOT NULL,
    instance_form    INTEGER NOT NULL DEFAULT 0,
    target_instances TEXT    NOT NULL DEFAULT '',
    inst_type        TEXT    NOT NULL DEFAULT '',
    inst_name        TEXT    NOT NULL DEFAULT '',
    inst_line        INTEGER NOT NULL DEFAULT 0,
    inst_col         INTEGER NOT NULL DEFAULT 0
);

CREATE INDEX idx_binds_file_id ON binds(file_id);
CREATE INDEX idx_binds_target  ON binds(target);

-- Populated only by LibraryDbBuilder::build (plan.md §6.19 piece 4), never
-- by the live server's own :memory: DB: the includeDirs a library DB was
-- itself built with, baked into the DB file so a project referencing it via
-- libraryDbs can adopt them for its own `` `include `` resolution without
-- needing that library's source .f/.json config to still exist (or still
-- match) alongside the .db file -- multiple versions of a library DB can
-- then sit in one directory, each self-describing and independently
-- correct, rather than sharing one ambient sidecar config file.
CREATE TABLE library_include_dirs (
    id      INTEGER PRIMARY KEY AUTOINCREMENT,
    ordinal INTEGER NOT NULL, -- preserves original search order
    dir     TEXT    NOT NULL
);

CREATE INDEX idx_library_include_dirs_ordinal ON library_include_dirs(ordinal);

-- Populated only by LibraryDbBuilder::build, never by the live server's own
-- :memory: DB (same "library DB self-description" rationale as
-- library_include_dirs above): which svlsp build (SVLSP_GIT_VERSION)
-- actually produced this DB. The per-file content-hash cache in
-- CompilationController has no way to know the *parser itself* changed
-- between two --build-db runs against the same output path -- re-running
-- --build-db with a fixed/upgraded binary against an already-populated DB
-- would otherwise silently skip every unchanged file and never apply the
-- fix. Checked at the start of a build; a mismatch (including "no row at
-- all", e.g. a DB built before this feature existed) forces a full
-- rebuild by clearing `files` (see SymbolDatabase::resetAllFiles) rather
-- than trusting the stale per-file hashes.
CREATE TABLE library_build_info (
    id            INTEGER PRIMARY KEY AUTOINCREMENT,
    svlsp_version TEXT    NOT NULL
);

-- Each `include directive a compile of primary_file_id followed (schema
-- v17, plan.md §6.34 S1): the name as written, the file it is written in,
-- and the file it resolved to ('' = not found). The compile's result is
-- reused only while each still resolves the same way.
CREATE TABLE include_directives (
    primary_file_id INTEGER NOT NULL REFERENCES files(id) ON DELETE CASCADE,
    from_path       TEXT    NOT NULL,
    name            TEXT    NOT NULL,
    resolved        TEXT    NOT NULL
);

CREATE INDEX idx_include_directives_primary ON include_directives(primary_file_id);

-- Projects refreshed into this DB (schema v18, plan.md §6.34 S2), by the
-- config file's absolute path: the fingerprint of the config's
-- parse-affecting settings (CompilationController::configFingerprint) and
-- the svlsp build that last refreshed it ('' = unknown).
CREATE TABLE project_info (
    config_path   TEXT PRIMARY KEY,
    config_fp     TEXT NOT NULL DEFAULT '',
    svlsp_version TEXT NOT NULL DEFAULT ''
);

-- The compilation units a project's last refresh compiled: its config's
-- files ('config') and those LibraryResolver pulled in ('library').
CREATE TABLE project_units (
    config_path TEXT    NOT NULL,
    file_id     INTEGER NOT NULL REFERENCES files(id) ON DELETE CASCADE,
    origin      TEXT    NOT NULL,
    PRIMARY KEY (config_path, file_id)
);

-- What the cross-file checks of a unit read (plan.md §6.34 D3), so they can
-- be re-run without parsing: kind 'types' (the declared-type check's
-- TypeRefRecords) or 'calls' (the missing-argument check's CallRecords),
-- serialized one record per line by CompilationController.
CREATE TABLE unit_checks (
    file_id INTEGER NOT NULL REFERENCES files(id) ON DELETE CASCADE,
    kind    TEXT    NOT NULL,
    data    TEXT    NOT NULL,
    PRIMARY KEY (file_id, kind)
);

-- The names a unit's stored checks are about (plan.md §6.48 S3, schema
-- v26): each callee, each type reference's name and qualifier segments,
-- each import's package and item. A live commit whose declarations lose a
-- name re-checks only the units listed under it.
CREATE TABLE unit_check_names (
    file_id INTEGER NOT NULL REFERENCES files(id) ON DELETE CASCADE,
    name    TEXT    NOT NULL,
    PRIMARY KEY (name, file_id)
);
CREATE INDEX idx_unit_check_names_file ON unit_check_names(file_id);

-- What each file was last linted with (plan.md §6.50 D6, schema v27): a
-- hash of the text the lint read and of the rules file. A lint job whose
-- pair is unchanged keeps the file's 'lint' diagnostics as they are.
CREATE TABLE lint_files (
    file_id    INTEGER PRIMARY KEY REFERENCES files(id) ON DELETE CASCADE,
    text_hash  TEXT NOT NULL,
    rules_hash TEXT NOT NULL
);

-- What each unit read of the macros the files before it left (plan.md
-- §6.43, schema v23): a name it looked up before defining or undefining
-- it, and what it found -- a definition's fingerprint, '' for none, and
-- where that `define is (what go-to-definition opens there). A unit
-- recompiles when a name it read means something else now, and the units
-- reading a name are found by it when an earlier unit's macros change.
CREATE TABLE macro_reads (
    file_id INTEGER NOT NULL REFERENCES files(id) ON DELETE CASCADE,
    name    TEXT    NOT NULL,
    seen    TEXT    NOT NULL DEFAULT '',
    def_file TEXT   NOT NULL DEFAULT '',
    def_line INTEGER NOT NULL DEFAULT 0
);
CREATE INDEX idx_macro_reads_name ON macro_reads(name);
CREATE INDEX idx_macro_reads_file ON macro_reads(file_id);

-- One row per (includer, included) pair: `includer_file_id`'s own compiled
-- unit transitively `` `include ``s `included_file_id`'s text (plan.md
-- §6.4). Populated by CompilationController::compile on every real recompile
-- (never on a cache hit) from the same already-computed, fully-transitive
-- `includedFiles` list the diagnostics-visibility fix (2026-09-12) uses --
-- one compile of a top-level file already discovers its *entire* include
-- tree, so a reverse lookup here needs no further recursion to find every
-- file that would need recompiling if `included_file_id` changes.
CREATE TABLE file_includes (
    id                INTEGER PRIMARY KEY AUTOINCREMENT,
    includer_file_id  INTEGER NOT NULL REFERENCES files(id) ON DELETE CASCADE,
    included_file_id  INTEGER NOT NULL REFERENCES files(id) ON DELETE CASCADE
);

CREATE INDEX idx_file_includes_includer ON file_includes(includer_file_id);
CREATE INDEX idx_file_includes_included ON file_includes(included_file_id);

-- Where each compile of `primary_file_id` included a file (schema v16):
-- the file holding the `include (the primary itself or another included
-- file), its line, and the scope chain open there ('' = the compilation
-- unit). Replaced per primary on every real recompile, like file_includes.
-- An included file compiled on its own is seeded from one of its sites
-- (SymbolDatabase::includeContextOf), and a position in it that none of its
-- own scope rows contains is in that site's scope.
CREATE TABLE include_sites (
    primary_file_id  INTEGER NOT NULL REFERENCES files(id) ON DELETE CASCADE,
    included_file_id INTEGER NOT NULL REFERENCES files(id) ON DELETE CASCADE,
    includer_file_id INTEGER NOT NULL REFERENCES files(id) ON DELETE CASCADE,
    line             INTEGER NOT NULL,
    scope            TEXT    NOT NULL DEFAULT ''
);

CREATE INDEX idx_include_sites_primary  ON include_sites(primary_file_id);
CREATE INDEX idx_include_sites_included ON include_sites(included_file_id);

-- `define macros (plan.md §6.29 part A). A table of their own, not symbols
-- rows: SV macro names are a separate namespace (`` `define WIDTH `` and
-- `localparam WIDTH` routinely coexist), so keeping them out of symbols
-- keeps every existing name lookup unaffected. One row per `define in an
-- active branch, attributed to the file it's written in. `params` holds
-- one entry per parameter, "NAME" or "NAME=default", separated by U+001F;
-- `body` is the macro body (continuation lines joined, trailing comment
-- stripped), shown by hover (schema v10). `doc` is the comment block
-- documenting the `define (plan.md §6.31, schema v11).
CREATE TABLE macros (
    id               INTEGER PRIMARY KEY AUTOINCREMENT,
    file_id          INTEGER NOT NULL REFERENCES files(id) ON DELETE CASCADE,
    name             TEXT    NOT NULL,
    line             INTEGER NOT NULL,
    col              INTEGER NOT NULL,
    is_function_like INTEGER NOT NULL DEFAULT 0,
    params           TEXT    NOT NULL DEFAULT '',
    body             TEXT    NOT NULL DEFAULT '',
    doc              TEXT    NOT NULL DEFAULT ''
);

CREATE INDEX idx_macros_name    ON macros(name);
CREATE INDEX idx_macros_file_id ON macros(file_id);

-- Doc comments of declarations (plan.md §6.31), one row per documented
-- symbol, keyed by the symbol's position rather than symbols.id (ids
-- collide across attached library DBs). Replaced with the file's symbols.
CREATE TABLE symbol_docs (
    file_id INTEGER NOT NULL REFERENCES files(id) ON DELETE CASCADE,
    line    INTEGER NOT NULL,
    col     INTEGER NOT NULL,
    doc     TEXT    NOT NULL,
    PRIMARY KEY (file_id, line, col)
) WITHOUT ROWID;

-- Protected (encrypted) envelopes (plan.md §6.41, schema v21): the lines
-- `pragma protect begin_protected .. end_protected span in a file, and
-- the scope open at the first ('' = compilation unit). A name that doesn't
-- resolve may be declared in one the lookup reaches.
CREATE TABLE protected_regions (
    file_id  INTEGER NOT NULL REFERENCES files(id) ON DELETE CASCADE,
    line     INTEGER NOT NULL,
    end_line INTEGER NOT NULL,
    scope    TEXT    NOT NULL DEFAULT ''
);

CREATE INDEX idx_protected_regions_file ON protected_regions(file_id);
)sql";

// The external read-only interface (plan.md §6.20, schema v22): views a
// tool outside svlsp reads instead of the raw tables, documented in
// docs/db-schema.md. Their names and columns are a promise: a later schema
// may add columns or views, never rename or remove one. Lines are 1-based,
// as in the tables. initSchema drops and re-creates them whenever it
// migrates, so a migration may change the columns they read (SQLite's
// ALTER TABLE DROP COLUMN refuses a column a view reads: drop the views
// first, VIEWS_DROP).
inline constexpr const char* VIEWS_DROP = R"sql(
DROP VIEW IF EXISTS v_design_units;
DROP VIEW IF EXISTS v_instances;
DROP VIEW IF EXISTS v_classes;
DROP VIEW IF EXISTS v_class_members;
DROP VIEW IF EXISTS v_imports;
DROP VIEW IF EXISTS v_diagnostics;
DROP VIEW IF EXISTS v_ports;
)sql";

inline constexpr const char* VIEWS_DDL = R"sql(
-- Modules, interfaces, programs and packages: the top-level design units.
CREATE VIEW IF NOT EXISTS v_design_units AS
SELECT s.kind AS kind, s.name AS name, f.path AS file, s.line AS line,
       s.end_line AS end_line
FROM symbols s JOIN files f ON f.id = s.file_id
WHERE s.kind IN ('Module', 'Interface', 'Program', 'Package') AND s.scope = '';

-- One row per instance of a module, interface or program. parent is the
-- design unit it is written in; scope adds the generate blocks it is in
-- (top::gen_a::gen_b). type_name is the instantiated unit; is_array is 1
-- for an instance array (u[4]); conditional is 1 inside an if/case
-- generate branch.
CREATE VIEW IF NOT EXISTS v_instances AS
SELECT CASE WHEN instr(s.scope, '::') > 0
            THEN substr(s.scope, 1, instr(s.scope, '::') - 1)
            ELSE s.scope END AS parent,
       s.scope AS scope, s.name AS inst_name,
       replace(s.detail, '$fixed_array:', '') AS type_name,
       CASE WHEN s.detail LIKE '$fixed_array:%' THEN 1 ELSE 0 END AS is_array,
       COALESCE((SELECT MAX(i.conditional) FROM instantiations i
                 WHERE i.file_id = s.file_id AND i.line = s.line
                   AND i.inst_name = s.name), 0) AS conditional,
       f.path AS file, s.line AS line
FROM symbols s JOIN files f ON f.id = s.file_id
WHERE s.kind = 'Instance';

-- The ports of each module, interface and program (not of functions and
-- tasks). direction is input, output, inout or ref, '' for an interface
-- port; type is the rest as written (logic [31:0], intf.mp); a default
-- value is left out.
CREATE VIEW IF NOT EXISTS v_ports AS
SELECT p.scope AS unit, p.name AS name,
       CASE WHEN p.w IN ('input', 'output', 'inout', 'ref') THEN p.w ELSE '' END AS direction,
       CASE WHEN p.w IN ('input', 'output', 'inout', 'ref')
            THEN ltrim(substr(p.d, length(p.w) + 1)) ELSE p.d END AS type,
       f.path AS file, p.line AS line
FROM (SELECT q.*, CASE WHEN instr(q.d, ' ') > 0 THEN substr(q.d, 1, instr(q.d, ' ') - 1)
                       ELSE q.d END AS w
      FROM (SELECT s.file_id, s.scope, s.name, s.line,
                   CASE WHEN instr(s.detail, char(31)) > 0
                        THEN substr(s.detail, 1, instr(s.detail, char(31)) - 1)
                        ELSE s.detail END AS d
            FROM symbols s
            WHERE s.kind = 'Port'
              AND s.scope IN (SELECT u.name FROM symbols u WHERE u.scope = ''
                              AND u.kind IN ('Module', 'Interface', 'Program'))) q) p
JOIN files f ON f.id = p.file_id;

-- Classes. scope is where the class is declared (a package, a module, ''
-- for the compilation unit); qualified_name is scope::name. base is the
-- class it extends, as written without parameters ('' for none).
CREATE VIEW IF NOT EXISTS v_classes AS
SELECT s.name AS name, s.scope AS scope,
       CASE WHEN s.scope = '' THEN s.name ELSE s.scope || '::' || s.name END
           AS qualified_name,
       s.detail AS base, f.path AS file, s.line AS line, s.end_line AS end_line,
       replace(s.implements, char(31), ', ') AS implements
FROM symbols s JOIN files f ON f.id = s.file_id
WHERE s.kind = 'Class';

-- What each class declares itself (not what it inherits): properties
-- (kind Signal), methods (Function, Task), typedefs, parameters,
-- covergroups. type is the symbols.detail encoding: for a
-- property its named type, ':'-joined outermost first with $-tags for
-- containers ($queue:item), '' for a built-in one (int, logic); a virtual
-- interface is its interface's name (intf or intf.mp); for a function its
-- return type. access is 'local',
-- 'protected' or ''. is_static is 1 for a `static` property or method
-- (schema v24; an out-of-class method body has 0, its prototype 1).
CREATE VIEW IF NOT EXISTS v_class_members AS
SELECT c.qualified_name AS class_qualified_name, c.name AS class_name,
       m.kind AS kind, m.name AS name, m.detail AS type, m.access AS access,
       f.path AS file, m.line AS line, m.is_static AS is_static
FROM v_classes c
JOIN symbols m ON m.scope = c.qualified_name
JOIN files f ON f.id = m.file_id;

-- Package imports and exports. scope is where the import is written (''
-- for the compilation unit, else a package, module or module::function);
-- item is a name or '*'.
CREATE VIEW IF NOT EXISTS v_imports AS
SELECT f.path AS file, i.scope AS scope, i.pkg_name AS package, i.item AS item,
       i.is_export AS is_export
FROM imports i JOIN files f ON f.id = i.file_id;

-- Diagnostics. severity is LSP's: 1 error, 2 warning, 3 information, 4
-- hint. col and end_col are 0-based, end_col exclusive (0: one character).
-- rule is a lint row's rule id (source 'lint', schema v27), else ''.
CREATE VIEW IF NOT EXISTS v_diagnostics AS
SELECT f.path AS file, d.line AS line, d.col AS col, d.end_col AS end_col,
       d.severity AS severity, d.message AS message, d.source AS source,
       CASE WHEN d.source = 'lint' THEN d.subject ELSE '' END AS rule
FROM diagnostics d JOIN files f ON f.id = d.file_id;
)sql";

// SQL applied when migrating an existing v26 database to v27: what each
// file was last linted with (plan.md §6.50 D6).
inline constexpr const char* MIGRATION_V26_TO_V27 = R"sql(
CREATE TABLE IF NOT EXISTS lint_files (
    file_id    INTEGER PRIMARY KEY REFERENCES files(id) ON DELETE CASCADE,
    text_hash  TEXT NOT NULL,
    rules_hash TEXT NOT NULL
);
UPDATE schema_version SET version = 27;
)sql";

// SQL applied when migrating an existing v27 database to v28: a class's
// `implements` list (plan.md §6.52 S3). Existing rows read '' until their
// file is recompiled (a new svlsp build resets every file anyway).
// SQL applied when migrating an existing v29 database to v30: the `bind`
// directives (plan.md §6.74 S1). Empty until each file is recompiled (a new
// svlsp build resets every file anyway).
inline constexpr const char* MIGRATION_V29_TO_V30 = R"sql(
CREATE TABLE IF NOT EXISTS binds (
    id               INTEGER PRIMARY KEY AUTOINCREMENT,
    file_id          INTEGER NOT NULL REFERENCES files(id) ON DELETE CASCADE,
    line             INTEGER NOT NULL,
    col              INTEGER NOT NULL,
    end_line         INTEGER NOT NULL,
    end_col          INTEGER NOT NULL,
    scope            TEXT    NOT NULL DEFAULT '',
    target           TEXT    NOT NULL,
    target_line      INTEGER NOT NULL,
    target_col       INTEGER NOT NULL,
    instance_form    INTEGER NOT NULL DEFAULT 0,
    target_instances TEXT    NOT NULL DEFAULT '',
    inst_type        TEXT    NOT NULL DEFAULT '',
    inst_name        TEXT    NOT NULL DEFAULT '',
    inst_line        INTEGER NOT NULL DEFAULT 0,
    inst_col         INTEGER NOT NULL DEFAULT 0
);
CREATE INDEX IF NOT EXISTS idx_binds_file_id ON binds(file_id);
CREATE INDEX IF NOT EXISTS idx_binds_target  ON binds(target);
UPDATE schema_version SET version = 30;
)sql";

// SQL applied when migrating an existing v28 database to v29: whether a
// class property is `rand`/`randc` (plan.md §6.70 S4). Existing rows read 0
// until their file is recompiled (a new svlsp build resets every file).
inline constexpr const char* MIGRATION_V28_TO_V29 = R"sql(
ALTER TABLE symbols ADD COLUMN is_rand INTEGER NOT NULL DEFAULT 0;
UPDATE schema_version SET version = 29;
)sql";

inline constexpr const char* MIGRATION_V27_TO_V28 = R"sql(
ALTER TABLE symbols ADD COLUMN implements TEXT NOT NULL DEFAULT '';
UPDATE schema_version SET version = 28;
)sql";

// SQL applied when migrating an existing v25 database to v26: the names
// each unit's checks are about (plan.md §6.48 S3). Empty until each unit
// recompiles (a new svlsp build resets every file anyway).
inline constexpr const char* MIGRATION_V25_TO_V26 = R"sql(
CREATE TABLE IF NOT EXISTS unit_check_names (
    file_id INTEGER NOT NULL REFERENCES files(id) ON DELETE CASCADE,
    name    TEXT    NOT NULL,
    PRIMARY KEY (name, file_id)
);
CREATE INDEX IF NOT EXISTS idx_unit_check_names_file ON unit_check_names(file_id);
UPDATE schema_version SET version = 26;
)sql";

// SQL applied when migrating an existing v24 database to v25: class type
// parameters and specialization actuals (plan.md §6.44 S6).
inline constexpr const char* MIGRATION_V24_TO_V25 = R"sql(
ALTER TABLE symbols ADD COLUMN type_params TEXT NOT NULL DEFAULT '';
ALTER TABLE symbols ADD COLUMN type_args TEXT NOT NULL DEFAULT '';
UPDATE schema_version SET version = 25;
)sql";

// SQL applied when migrating an existing v23 database to v24: whether a
// class member is `static` (plan.md §6.44 S2). Existing rows read 0 until
// their file is recompiled (a new svlsp build resets every file anyway).
inline constexpr const char* MIGRATION_V23_TO_V24 = R"sql(
ALTER TABLE symbols ADD COLUMN is_static INTEGER NOT NULL DEFAULT 0;
UPDATE schema_version SET version = 24;
)sql";

// SQL applied when migrating an existing v22 database to v23: the units'
// macro reads (plan.md §6.43).
inline constexpr const char* MIGRATION_V22_TO_V23 = R"sql(
CREATE TABLE IF NOT EXISTS macro_reads (
    file_id INTEGER NOT NULL REFERENCES files(id) ON DELETE CASCADE,
    name    TEXT    NOT NULL,
    seen    TEXT    NOT NULL DEFAULT '',
    def_file TEXT   NOT NULL DEFAULT '',
    def_line INTEGER NOT NULL DEFAULT 0
);
CREATE INDEX IF NOT EXISTS idx_macro_reads_name ON macro_reads(name);
CREATE INDEX IF NOT EXISTS idx_macro_reads_file ON macro_reads(file_id);
UPDATE schema_version SET version = 23;
)sql";

// SQL applied when migrating an existing v20 database to v21: protected
// envelopes (plan.md §6.41).
inline constexpr const char* MIGRATION_V20_TO_V21 = R"sql(
-- Protected (encrypted) envelopes (plan.md §6.41, schema v21): the lines
-- `pragma protect begin_protected .. end_protected span in a file, and
-- the scope open at the first ('' = compilation unit). A name that doesn't
-- resolve may be declared in one the lookup reaches.
CREATE TABLE protected_regions (
    file_id  INTEGER NOT NULL REFERENCES files(id) ON DELETE CASCADE,
    line     INTEGER NOT NULL,
    end_line INTEGER NOT NULL,
    scope    TEXT    NOT NULL DEFAULT ''
);

CREATE INDEX idx_protected_regions_file ON protected_regions(file_id);
UPDATE schema_version SET version = 21;
)sql";

// SQL applied when migrating an existing v19 database to v20: whether an
// instantiation is inside an if/case generate branch (plan.md §6.39 S3).
inline constexpr const char* MIGRATION_V19_TO_V20 = R"sql(
ALTER TABLE instantiations ADD COLUMN conditional INTEGER NOT NULL DEFAULT 0;
UPDATE schema_version SET version = 20;
)sql";

// SQL applied when migrating an existing v18 database to v19: the
// diagnostics' end column (plan.md §6.35 P2).
inline constexpr const char* MIGRATION_V18_TO_V19 = R"sql(
ALTER TABLE diagnostics ADD COLUMN end_col INTEGER NOT NULL DEFAULT 0;
UPDATE schema_version SET version = 19;
)sql";

// SQL applied when migrating an existing v17 database to v18: projects,
// their units, and the units' stored check inputs (plan.md §6.34 S2).
inline constexpr const char* MIGRATION_V17_TO_V18 = R"sql(
CREATE TABLE IF NOT EXISTS project_info (
    config_path   TEXT PRIMARY KEY,
    config_fp     TEXT NOT NULL DEFAULT '',
    svlsp_version TEXT NOT NULL DEFAULT ''
);
CREATE TABLE IF NOT EXISTS project_units (
    config_path TEXT    NOT NULL,
    file_id     INTEGER NOT NULL REFERENCES files(id) ON DELETE CASCADE,
    origin      TEXT    NOT NULL,
    PRIMARY KEY (config_path, file_id)
);
CREATE TABLE IF NOT EXISTS unit_checks (
    file_id INTEGER NOT NULL REFERENCES files(id) ON DELETE CASCADE,
    kind    TEXT    NOT NULL,
    data    TEXT    NOT NULL,
    PRIMARY KEY (file_id, kind)
);
UPDATE schema_version SET version = 18;
)sql";

// SQL applied when migrating an existing v16 database to v17: the files'
// identity columns. Existing rows get none, so their next check re-reads
// them and their next compile misses the cache.
inline constexpr const char* MIGRATION_V16_TO_V17 = R"sql(
ALTER TABLE files ADD COLUMN size      INTEGER NOT NULL DEFAULT -1;
ALTER TABLE files ADD COLUMN mtime_ns  INTEGER NOT NULL DEFAULT 0;
ALTER TABLE files ADD COLUMN stat_ns   INTEGER NOT NULL DEFAULT 0;
ALTER TABLE files ADD COLUMN inputs_fp TEXT    NOT NULL DEFAULT '';
CREATE TABLE IF NOT EXISTS include_directives (
    primary_file_id INTEGER NOT NULL REFERENCES files(id) ON DELETE CASCADE,
    from_path       TEXT    NOT NULL,
    name            TEXT    NOT NULL,
    resolved        TEXT    NOT NULL
);
CREATE INDEX IF NOT EXISTS idx_include_directives_primary ON include_directives(primary_file_id);
UPDATE schema_version SET version = 17;
)sql";

// SQL applied when migrating an existing v15 database to v16 (with
// MIGRATION_V16_SEVERITY when diagnostics.severity is missing).
inline constexpr const char* MIGRATION_V15_TO_V16 = R"sql(
CREATE TABLE IF NOT EXISTS include_sites (
    primary_file_id  INTEGER NOT NULL REFERENCES files(id) ON DELETE CASCADE,
    included_file_id INTEGER NOT NULL REFERENCES files(id) ON DELETE CASCADE,
    includer_file_id INTEGER NOT NULL REFERENCES files(id) ON DELETE CASCADE,
    line             INTEGER NOT NULL,
    scope            TEXT    NOT NULL DEFAULT ''
);
CREATE INDEX IF NOT EXISTS idx_include_sites_primary  ON include_sites(primary_file_id);
CREATE INDEX IF NOT EXISTS idx_include_sites_included ON include_sites(included_file_id);
UPDATE schema_version SET version = 16;
)sql";

inline constexpr const char* MIGRATION_V16_SEVERITY = R"sql(
ALTER TABLE diagnostics ADD COLUMN severity INTEGER NOT NULL DEFAULT 1;
)sql";

// SQL applied when migrating an existing v14 database to v15.
inline constexpr const char* MIGRATION_V14_TO_V15 = R"sql(
ALTER TABLE symbols ADD COLUMN end_col INTEGER NOT NULL DEFAULT 0;
UPDATE schema_version SET version = 15;
)sql";

// SQL applied when migrating an existing v13 database to v14.
inline constexpr const char* MIGRATION_V13_TO_V14 = R"sql(
ALTER TABLE imports ADD COLUMN scope TEXT NOT NULL DEFAULT '';
UPDATE schema_version SET version = 14;
)sql";

// SQL applied when migrating an existing v12 database to v13.
inline constexpr const char* MIGRATION_V12_TO_V13 = R"sql(
ALTER TABLE symbols ADD COLUMN access TEXT NOT NULL DEFAULT '';
UPDATE schema_version SET version = 13;
)sql";

// SQL applied when migrating an existing v11 database to v12.
inline constexpr const char* MIGRATION_V11_TO_V12 = R"sql(
ALTER TABLE diagnostics ADD COLUMN source TEXT NOT NULL DEFAULT 'compile';
ALTER TABLE diagnostics ADD COLUMN subject TEXT NOT NULL DEFAULT '';
UPDATE schema_version SET version = 12;
)sql";

// SQL applied when migrating an existing v10 database to v11.
inline constexpr const char* MIGRATION_V10_TO_V11 = R"sql(
ALTER TABLE macros ADD COLUMN doc TEXT NOT NULL DEFAULT '';
CREATE TABLE IF NOT EXISTS symbol_docs (
    file_id INTEGER NOT NULL REFERENCES files(id) ON DELETE CASCADE,
    line    INTEGER NOT NULL,
    col     INTEGER NOT NULL,
    doc     TEXT    NOT NULL,
    PRIMARY KEY (file_id, line, col)
) WITHOUT ROWID;
UPDATE schema_version SET version = 11;
)sql";

// SQL applied when migrating an existing v9 database to v10.
inline constexpr const char* MIGRATION_V9_TO_V10 = R"sql(
ALTER TABLE macros ADD COLUMN body TEXT NOT NULL DEFAULT '';
UPDATE schema_version SET version = 10;
)sql";

// SQL applied when migrating an existing v8 database to v9.
inline constexpr const char* MIGRATION_V8_TO_V9 = R"sql(
-- `define macros (plan.md §6.29 part A). A table of their own, not symbols
-- rows: SV macro names are a separate namespace (`` `define WIDTH `` and
-- `localparam WIDTH` routinely coexist), so keeping them out of symbols
-- keeps every existing name lookup unaffected. One row per `define in an
-- active branch, attributed to the file it's written in. `params` holds
-- one entry per parameter, "NAME" or "NAME=default", separated by U+001F.
CREATE TABLE IF NOT EXISTS macros (
    id               INTEGER PRIMARY KEY AUTOINCREMENT,
    file_id          INTEGER NOT NULL REFERENCES files(id) ON DELETE CASCADE,
    name             TEXT    NOT NULL,
    line             INTEGER NOT NULL,
    col              INTEGER NOT NULL,
    is_function_like INTEGER NOT NULL DEFAULT 0,
    params           TEXT    NOT NULL DEFAULT ''
);

CREATE INDEX IF NOT EXISTS idx_macros_name    ON macros(name);
CREATE INDEX IF NOT EXISTS idx_macros_file_id ON macros(file_id);
UPDATE schema_version SET version = 9;
)sql";

// SQL applied when migrating an existing v7 database to v8.
inline constexpr const char* MIGRATION_V7_TO_V8 = R"sql(
CREATE TABLE IF NOT EXISTS file_includes (
    id                INTEGER PRIMARY KEY AUTOINCREMENT,
    includer_file_id  INTEGER NOT NULL REFERENCES files(id) ON DELETE CASCADE,
    included_file_id  INTEGER NOT NULL REFERENCES files(id) ON DELETE CASCADE
);
CREATE INDEX IF NOT EXISTS idx_file_includes_includer ON file_includes(includer_file_id);
CREATE INDEX IF NOT EXISTS idx_file_includes_included ON file_includes(included_file_id);
UPDATE schema_version SET version = 8;
)sql";

// SQL applied when migrating an existing v6 database to v7.
inline constexpr const char* MIGRATION_V6_TO_V7 = R"sql(
CREATE TABLE IF NOT EXISTS library_build_info (
    id            INTEGER PRIMARY KEY AUTOINCREMENT,
    svlsp_version TEXT    NOT NULL
);
UPDATE schema_version SET version = 7;
)sql";

// SQL applied when migrating an existing v5 database to v6.
inline constexpr const char* MIGRATION_V5_TO_V6 = R"sql(
CREATE TABLE IF NOT EXISTS library_include_dirs (
    id      INTEGER PRIMARY KEY AUTOINCREMENT,
    ordinal INTEGER NOT NULL,
    dir     TEXT    NOT NULL
);
CREATE INDEX IF NOT EXISTS idx_library_include_dirs_ordinal ON library_include_dirs(ordinal);
UPDATE schema_version SET version = 6;
)sql";

// SQL applied when migrating an existing v4 database to v5.
inline constexpr const char* MIGRATION_V4_TO_V5 = R"sql(
CREATE TABLE IF NOT EXISTS instantiations (
    id        INTEGER PRIMARY KEY AUTOINCREMENT,
    file_id   INTEGER NOT NULL REFERENCES files(id) ON DELETE CASCADE,
    type_name TEXT    NOT NULL,
    inst_name TEXT    NOT NULL DEFAULT '',
    line      INTEGER NOT NULL
);
CREATE INDEX IF NOT EXISTS idx_instantiations_file_id   ON instantiations(file_id);
CREATE INDEX IF NOT EXISTS idx_instantiations_type_name ON instantiations(type_name);
UPDATE schema_version SET version = 5;
)sql";

// SQL applied when migrating an existing v3 database to v4.
inline constexpr const char* MIGRATION_V3_TO_V4 = R"sql(
ALTER TABLE imports ADD COLUMN is_export INTEGER NOT NULL DEFAULT 0;
UPDATE schema_version SET version = 4;
)sql";

// SQL applied when migrating an existing v2 database to v3.
inline constexpr const char* MIGRATION_V2_TO_V3 = R"sql(
CREATE TABLE IF NOT EXISTS imports (
    id       INTEGER PRIMARY KEY AUTOINCREMENT,
    file_id  INTEGER NOT NULL REFERENCES files(id) ON DELETE CASCADE,
    pkg_name TEXT    NOT NULL,
    item     TEXT    NOT NULL
);
CREATE INDEX IF NOT EXISTS idx_imports_file_id ON imports(file_id);
UPDATE schema_version SET version = 3;
)sql";

// SQL applied when migrating an existing v1 database to v2.
inline constexpr const char* MIGRATION_V1_TO_V2 = R"sql(
ALTER TABLE symbols ADD COLUMN end_line INTEGER NOT NULL DEFAULT 0;
ALTER TABLE symbols ADD COLUMN scope    TEXT    NOT NULL DEFAULT '';
CREATE INDEX IF NOT EXISTS idx_symbols_scope      ON symbols(scope);
CREATE INDEX IF NOT EXISTS idx_symbols_scope_name ON symbols(scope, name);
CREATE INDEX IF NOT EXISTS idx_symbols_file_line  ON symbols(file_id, line, end_line);
UPDATE schema_version SET version = 2;
)sql";

} // namespace db
