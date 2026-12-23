# SystemVerilog Language Server — Project Plan

## Overview

This project implements a SystemVerilog Language Server Protocol (LSP) server in C++.
It provides IDE features (completions, go-to-definition, hover, diagnostics, etc.) for
SystemVerilog source files by combining an ANTLR4-based compiler front-end with an
SQLite-backed incremental compilation database, exposed over the LSP protocol.

Testing is automated end-to-end using Emacs running in daemon mode with lsp-mode.

---

## Guiding Principles

- Every function gets a unit test before it is merged.
- Every LSP feature must have both a **unit test** (isolated, no network, no Emacs) and
  a **functional test** in which the `svlsp` binary is running and Emacs transmits a real
  LSP JSON-RPC command over the wire and the response is verified. Neither test alone is
  sufficient.
- Every function or feature gets two consecutive commits:
  1. **Implementation commit** — code + unit test, commit message explains the function.
  2. **Documentation commit** — updates to `docs/` reflecting what was done, how to test
     it, and how to use it.
- All code is commented at a level sufficient for code review (the *why*, not just the
  *what*).
- No functional code is written until its unit test exists.
- Functional/Emacs tests follow unit tests and must also pass before merging.

---

## Phase 0 — Project Infrastructure

**Goal:** Establish the repository, build system, and documentation skeleton before any
feature code is written.

### 0.1 Git Repository
- Initialise a git repository in the project root.
- Add a `.gitignore` covering C++ build artefacts, CMake cache, SQLite WAL files, and
  Emacs lock files.
- Commit the initial skeleton (this plan, Makefile, CMakeLists stub).

### 0.2 Directory Layout

```
svlsp/
├── plan.md               # This document
├── Makefile              # Builds plan PDF/HTML; delegates C++ build to CMake
├── CMakeLists.txt        # Top-level CMake
├── docs/                 # Evolving documentation (generated from Markdown sources)
│   ├── index.md
│   └── decisions/        # Architecture decision records
├── src/
│   ├── lsp/              # LSP protocol layer
│   ├── compiler/         # SystemVerilog ANTLR4 compiler
│   ├── db/               # SQLite database layer
│   └── main.cpp          # Entry point
├── tests/
│   ├── unit/             # Catch2 unit tests, mirroring src/
│   └── integration/      # Emacs/lsp-mode end-to-end functional tests
├── grammar/              # Sv.g4 and any grammar patches
├── examples/             # SystemVerilog example files (one per language feature)
└── tools/                # Helper scripts (Emacs elisp test runner, etc.)
```

### 0.3 Build System (CMake)
- CMake ≥ 3.20, C++20.
- Targets: `svlsp` (server binary), `unit_tests` (test runner), ANTLR4 generated sources.
- Integrate ANTLR4 C++ runtime via CMake FetchContent or a vendored submodule.
- Integrate SQLite (amalgamation or system package).
- Integrate a C++ unit-test framework (Catch2 recommended; decide in Phase 2).
- Integrate lsp-framework (see Phase 2 evaluation).
- `cmake --preset debug` and `cmake --preset release` presets defined.

### 0.4 Documentation Toolchain
- `plan.md` (this file) and per-phase docs in `docs/` are the canonical documentation.
- `Makefile` targets:
  - `make docs-html` — converts all Markdown to HTML (via `pandoc`).
  - `make docs-pdf`  — converts all Markdown to PDF (via `pandoc` + LaTeX or `wkhtmltopdf`).
  - `make docs`      — builds both.
- A `docs/index.md` serves as the documentation entry point.

---

## Phase 1 — Emacs Daemon Test Infrastructure

**Goal:** Build the functional test harness before writing any LSP handler code, so that
the first working connection can be verified against a real Emacs client immediately.

### 1.1 Emacs Daemon Setup
- Document how to start Emacs in daemon mode: `emacs --daemon=svlsp-test`.
- Document how to connect: `emacsclient -s svlsp-test`.
- Provide a shell script `tools/emacs-test-daemon.sh` that:
  1. Starts the daemon with a minimal, reproducible init file.
  2. Loads `lsp-mode` and points it at the local `svlsp` binary.
  3. Opens a test SystemVerilog file.
  4. Queries LSP results via `emacsclient -e`.
  5. Compares results against expected output.
  6. Kills the daemon and reports pass/fail.

### 1.2 Emacs Test Init File (`tools/emacs-test-init.el`)
- Minimal `init.el` that installs/loads only `lsp-mode` and `lsp-ui` (no other packages).
- Registers `svlsp` as the LSP server for SystemVerilog files.
- Defines helper Elisp functions used by the test harness.

### 1.3 Test Runner Targets
- `make test-integration` — runs `tools/emacs-test-daemon.sh`.
- `make test-unit` — runs the C++ unit test binary.
- `make test` — runs unit tests first, then functional tests.

---

## Phase 2 — LSP Server Framework Evaluation and Setup

**Goal:** Select and integrate a C/C++ LSP server library; achieve a minimal server binary
that Emacs can connect to and exchange `initialize`/`shutdown` messages with.

### 2.1 Evaluate C++ LSP Frameworks
Investigate and document the following candidates:

| Candidate | Notes |
|-----------|-------|
| [lsp-framework](https://github.com/leon-bckl/lsp-framework) | Header-only, modern C++, primary candidate |
| clangd internal LSP lib | Tightly coupled to clangd; likely not reusable |
| Any other active C++ LSP libraries found during research | TBD |

Decision: if no superior alternative is found, adopt **lsp-framework**. Record rationale
in `docs/decisions/lsp-framework.md`.

### 2.2 Integrate Chosen Framework
- Add as a git submodule or via CMake FetchContent.
- Write a smoke-test target that compiles and links against the library.
- Unit-test any thin wrappers written around the framework's API.

### 2.3 Minimal LSP Server (`initialize` / `shutdown`)
- Implement only the LSP lifecycle methods: `initialize`, `initialized`, `shutdown`, `exit`.
- Transport: stdio (standard for LSP; simplest to test).
- Unit tests: message serialisation/deserialisation, handler dispatch.
- Functional test: Emacs connects, lsp-mode reports the server as running, Emacs sends
  `initialize` and receives a valid `InitializeResult` over the wire.
- The resulting binary should also be exercisable with a hand-crafted JSON-RPC request
  piped to stdin.

### 2.4 Exercise All lsp-framework Features
- Work through every public API in lsp-framework systematically.
- For each capability: write a unit test and a corresponding functional test using Emacs.
- Document gaps or bugs found in `docs/decisions/lsp-framework.md`.

---

## Phase 3 — LSP Feature Implementation (Protocol Layer)

**Goal:** Implement the full set of LSP features required for SystemVerilog development,
one at a time, each with a unit test and an Emacs functional test.

Each sub-phase follows the same pattern:
1. Unit test (C++, isolated).
2. Implementation.
3. Functional test (Emacs sends real LSP command, response verified).
4. Two commits: implementation + documentation.

### 3.1 Text Document Synchronisation
- `textDocument/didOpen`, `didChange`, `didClose`.
- In-memory document store (maps URI → text content + version).

### 3.2 Diagnostics (`textDocument/publishDiagnostics`)
- Push diagnostics when a document is opened or changed.
- Initially: parse errors from the ANTLR4 compiler (Phase 4).
- Functional test: open a file with a syntax error; verify Emacs shows the diagnostic.

### 3.3 Hover (`textDocument/hover`)
- Return symbol information at cursor position by querying the database (Phase 5).
- Functional test: position cursor on a known symbol; verify hover text in Emacs.

### 3.4 Go-to-Definition (`textDocument/definition`)
- Resolve the definition location of a symbol under the cursor.
- Functional test: trigger go-to-definition in Emacs; verify jump to correct file/line.

### 3.5 Find References (`textDocument/references`)
- List all references to a symbol across the project.
- Functional test: trigger find-references; verify the reference list in Emacs.
- **Implemented 2026-09-13** — see §6.22 for the full writeup.

### 3.6 Completion (`textDocument/completion`)
- Context-aware completions: keywords, module ports, signal names, macros.
- Functional test: trigger completion at a known context; verify candidate list in Emacs.
- **Not yet done:** `CompletionProvider::getCompletion` (`src/lsp/completion.cpp`) currently
  filters `db.findSymbolsVisibleAt(path, line1)` with a strict prefix match
  (`row.name.compare(0, prefix.size(), prefix) != 0`) — no typo tolerance, no
  subsequence/fuzzy matching. Add fuzzy matching over the same visible-scope
  candidate set (e.g. subsequence matching with a relevance score, VSCode-style),
  so completions still surface when the typed prefix has a typo or skips
  characters. Score-and-sort the filtered results instead of preserving DB
  order. Functional test: trigger completion with a misspelled/partial,
  non-prefix-matching input; verify the intended symbol still appears.

### 3.7 Document Symbols (`textDocument/documentSymbol`)
- Return the symbol outline for a file (modules, interfaces, functions, tasks, etc.).
- Functional test: request document symbols; verify outline matches example file.

### 3.8 Workspace Symbols (`workspace/symbol`)
- Search symbols across the whole project.
- Functional test: search for a known symbol name; verify result in Emacs.

### 3.9 Rename (`textDocument/rename`)
- Rename a symbol and all its references across the project.
- Functional test: rename a signal; verify all occurrences updated in Emacs buffers.
- **Implemented 2026-09-13** — see §6.22 for the full writeup.

### 3.10 Signature Help (`textDocument/signatureHelp`)
- Show port/parameter signatures when editing a module instantiation.
- Functional test: type a module instantiation; verify signature popup in Emacs.
- **Implemented 2026-09-13** — see §6.22 for the full writeup.

---

## Phase 4 — SystemVerilog ANTLR4 Compiler Front-End

**Goal:** Parse SystemVerilog source files into an AST using ANTLR4 and extract semantic
information into the database.

**This phase can proceed in parallel with Phase 3.**

### 4.1 Grammar Integration
- Copy `Sv.g4` from
  `https://github.com/miguel-guerrero/antlr4_system_verilog_parser/blob/master/Sv.g4`
  into `grammar/Sv.g4`.
- Generate C++ lexer and parser from the grammar as part of the CMake build.
- Unit test: parse a minimal SystemVerilog file and verify the parse tree root.

### 4.2 SystemVerilog Example Library (`examples/`)
One example `.sv` file per major language feature, used as test fixtures:

| Example File | Feature Covered |
|---|---|
| `module_basic.sv` | Module declaration, ports |
| `module_params.sv` | Parameters and localparams |
| `interfaces.sv` | Interface declaration and modport |
| `always_blocks.sv` | `always_ff`, `always_comb`, `always_latch` |
| `functions_tasks.sv` | Functions and tasks |
| `classes.sv` | OOP classes, inheritance |
| `packages.sv` | Package declaration and import |
| `structs_unions.sv` | Structs and unions |
| `enums.sv` | Enum types |
| `generate.sv` | Generate blocks (for/if) |
| `assertions.sv` | SVA — concurrent and immediate assertions |
| `clocking.sv` | Clocking blocks |
| `coverage.sv` | Covergroups and coverpoints |
| `constraints.sv` | Randomisation and constraints |
| `macros.sv` | Preprocessor macros `` `define``, `` `include`` |
| `timescale.sv` | `` `timescale`` and time literals |
| `bind.sv` | `bind` construct |
| `program.sv` | Program blocks |
| `checker.sv` | Checker blocks |
| `dpi.sv` | DPI-C imports/exports |

### 4.2a Directive Taxonomy and Scope

**Goal:** Classify every IEEE 1800 backtick directive into one of two processing passes
and define the LSP scope for each. Deliverable: taxonomy table committed as the opening
section of `docs/decisions/sv-preprocessor.md` (tool decision recorded in §4.2c).

IEEE 1800-2017 §22 calls all backtick directives "compiler directives", but from an
implementation standpoint they split into two fundamentally different kinds:

**Pass 1 — compiler directive strip:** directives that change compilation metadata/state
but do NOT transform the text stream. Handled by a simple line-oriented pass (§4.2b)
before any preprocessor runs. `__FILE__` and `__LINE__` are also resolved here, against
the original source file, so they expand to the real filename and the real source line
number — before `include insertions shift line counts and before any temp buffer is created.

| Directive | Description |
|---|---|
| `` `timescale <unit>/<prec> `` | Time unit and precision — strip, record value |
| `` `default_nettype <type> `` | Default net type for implicit wires — strip, record value |
| `` `celldefine `` / `` `endcelldefine `` | Mark/unmark module as a cell — strip |
| `` `unconnected_drive pull0\|pull1 `` / `` `nounconnected_drive `` | Unconnected port drive — strip |
| `` `resetall `` | Reset all compiler-directive state — strip |
| `` `begin_keywords "version" `` / `` `end_keywords `` | Keyword set selection — strip (assume SV-2017) |
| `` `pragma `` | Tool-specific hints — strip |
| `` `line N "file" level `` | Source location override — strip |
| `` `__FILE__ `` | Substitute with original source filename (not a temp buffer path) |
| `` `__LINE__ `` | Substitute with line number in original source (before include expansion) |

**Pass 2 — preprocessor:** directives that transform the token stream; the ANTLR4 parser
never sees them. Handled by the chosen preprocessor tool (§4.2c).

| Directive | Description |
|---|---|
| `` `define NAME[(args)] body `` | Macro definition |
| `` `undef NAME `` | Remove a named macro |
| `` `undefineall `` | Remove all macros |
| `` `ifdef `` / `` `ifndef `` / `` `elsif `` / `` `else `` / `` `endif `` | Conditional compilation |
| `` `include "file" `` | File inclusion — pastes content into token stream |
| `` `NAME `` (invocation) | Macro expansion |

### 4.2b Compiler Directive Strip Pass

**Goal:** Implement a simple, dependency-free C++ pass that removes compiler directives
and resolves `__FILE__`/`__LINE__` from SV source before it reaches the preprocessor or
parser.

Compiler directives do not nest and do not transform text — a line-oriented lexer is
sufficient. The pass records directives that carry semantic values (e.g. `default_nettype`)
so later phases can query them.

```
raw SV source  +  original file path
    └─(CompilerDirectiveStripper)
        ├─ cleaned source (`__FILE__/`__LINE__ substituted; metadata directives removed)
        └─ DirectiveRecord[] { kind, value, location }
```

Implementation: `src/compiler/compiler_directive_stripper.h/.cpp`

Unit tests (`tests/unit/compiler/test_compiler_directive_stripper.cpp`):
- `` `timescale 1ns/1ps `` removed from output; recorded in DirectiveRecord
- `` `default_nettype none `` removed and recorded
- `` `celldefine `` / `` `endcelldefine `` stripped
- `` `resetall `` stripped
- `` `begin_keywords "1800-2017" `` / `` `end_keywords `` stripped
- `` `__FILE__ `` replaced with the original file path string literal
- `` `__LINE__ `` replaced with the decimal line number from original source
- `__FILE__` value is the path passed in, not any temp-buffer path
- Non-directive lines pass through unchanged
- Multiline source with directives interspersed: output matches expected stripped form

### 4.2c Preprocessor Tool Selection and Integration

**Goal:** Select and integrate a tool to resolve pass-2 preprocessor directives (macro
expansion, conditional compilation, file inclusion) against the cleaned source from §4.2b.

Candidates:

| Candidate | Language | Licence | Notes |
|---|---|---|---|
| `slang` preprocessor | C++ | MIT | Full IEEE 1800-2017; `slang::parsing::Preprocessor` is embeddable |
| `verilator --preproc` | C++ | LGPL | Mature; spawnable as a filter subprocess |
| `sv-parser` | Rust | MIT | Full SV 2017 with preprocessing; requires C FFI wrapper |
| Minimal in-house | C++ | — | Handle `` `define/undef/undefineall/ifdef/include `` + macro invocation |

Evaluation criteria: C++ embeddability, licence compatibility, recursive macro support,
stringification (`` `" ``) and token-pasting (`` `​`` `​`` ``), `` `include `` path
resolution, function-like macros with arguments.

New files (exact names depend on chosen tool):
- `src/compiler/sv_preprocessor.h/.cpp` — wraps the chosen tool behind a common interface
- `tests/unit/compiler/test_sv_preprocessor.cpp`

Deliverable: tool decision appended to `docs/decisions/sv-preprocessor.md`.
Unit test: source string with `` `define WIDTH 8 `` + `` wire [`WIDTH-1:0] bus; ``; output
contains `wire [8-1:0] bus;` with no remaining backtick tokens.

### 4.3 AST Visitor / Listener
- Implement a C++ ANTLR4 listener that walks the parse tree and emits structured records.
- Unit test each listener callback against the corresponding example file.

### 4.4 Symbol Extraction
- Extract: module/interface/package names, port declarations, signal declarations,
  function/task signatures, class hierarchies, macro definitions.
- Unit test each extractor with targeted example snippets.

### 4.5 Error Recovery
- ANTLR4 error listener that converts parse errors to LSP `Diagnostic` objects.
- Unit test with intentionally malformed SystemVerilog snippets.

### 4.6 Incremental Parsing
- Re-parse only files that have changed since the last compilation.
- The database (Phase 5) tracks file modification hashes to drive this.

---

## Phase 5 — SQLite Database Layer

**Goal:** Persist compilation artefacts so the LSP server can answer queries without
re-parsing, and so only changed files need recompilation.

**This phase can proceed in parallel with Phases 3 and 4.**

### 5.1 Database Schema Design
Tables (initial design; may evolve):

| Table | Purpose |
|---|---|
| `files` | File path, last-modified hash, parse timestamp |
| `modules` | Module name, file, line, column |
| `ports` | Port name, direction, type, parent module |
| `signals` | Signal name, type, scope, file, line |
| `functions` | Function/task name, signature, file, line |
| `classes` | Class name, parent class, file, line |
| `packages` | Package name, file, line |
| `references` | Symbol name, use site (file, line, col) |
| `macros` | Macro name, definition, file, line |
| `diagnostics` | File, line, col, severity, message |

Schema migrations are versioned (a `schema_version` table).

### 5.2 Database Abstraction Layer (`src/db/`)
- A C++ class wrapping SQLite3 (RAII connection, prepared statements).
- Unit test: open, insert, query, close; schema migration; error handling.

### 5.3 Query API
- A `SymbolDatabase` class with typed query methods used by the LSP layer:
  - `findDefinition(uri, line, col) -> Location`
  - `findReferences(symbolName) -> vector<Location>`
  - `getHover(uri, line, col) -> string`
  - `getCompletions(uri, line, col) -> vector<CompletionItem>`
  - etc.
- Unit test each query method against a pre-populated in-memory SQLite database.

### 5.4 Incremental Compilation Controller
- On file open/change: hash the file content, compare against `files` table.
- If changed (or new): re-parse, update all affected tables, remove stale rows.
- If unchanged: skip parsing, serve data from database.
- Unit test: simulate file change detection and verify only affected tables are updated.

---

## Phase 6 — End-to-End Integration and Polishing

**Goal:** Wire all layers together, run the full Emacs functional test suite, and fix
any gaps discovered.

### 6.1 Full Functional Test Suite
- One Emacs functional test per LSP feature in Phase 3, using example files from Phase 4.
- Tests run headless via `make test-integration`.

### 6.2 Multi-File Project Support — Implemented (all 6 stages, 2026-07-15)

**Status:** all six stages implemented (Stage 1 `fe0f817`; completion
recorded 2026-07-15, `ea50184`): filelist parser, `.svlsp.json` manifest
parser, config threading + library resolver, server wiring/discovery and
the end-to-end integration test.

**Resolved (was Appendix C, open question 5):** support *both* a custom, extensible
`.svlsp.json` manifest *and* a VCS/Questa/Xcelium-style `.f` filelist (for interop with
existing EDA build flows), both producing one shared `ProjectConfig` struct. The
filelist parser implements full `-y`/`-v`/`+libext+` library resolution (not a stub),
and errors hard on any unsupported filelist switch. Unresolved instantiations emit a
diagnostic via the existing `ParseError` pipeline.

The full staged implementation plan (exact signatures, schema SQL, the
library-resolution fixpoint algorithm, file/test names, PR sequencing) was kept
outside the repo and no longer exists; the stage-by-stage record is in the git
history (`53fa434`, `83e86f7`, `d27b6df`, `d201656`, `ea50184`).

- Compile switches supported per-project and per-file:
  - `-D NAME[=VALUE]` / `+define+NAME[=VALUE]` — preprocessor defines (passed to the SV preprocessor from §4.2a)
  - `-I DIR` / `+incdir+DIR` — include search directories for `` `include `` resolution
  - `--top MODULE` / `-top MODULE` — root module for elaboration
  - `--sv` / `--v` / `-sv` / `-sverilog` — force SystemVerilog or Verilog 2005 mode
  - `-y DIR` / `-v FILE` / `+libext+.ext` — library-based module resolution (new scope, see plan file)
- Batch-compile all listed files at server startup; background re-compile on change.
- `CompilationController` (§5.4 — this is the actual class; `CompilationDriver` below was
  an earlier planning-doc name for the same thing) reads these switches from the project
  file and threads them through the preprocess → parse → extract pipeline.

### 6.3 Package Import Resolution

**Status:** implemented 2026-07-08 (`1184632`). Later changes: a wildcard
import of a package declared in the same file (§6.30 step 1, 2026-09-24),
and imports scoped to the unit they are written in (schema v14, §6.32,
2026-10-08).

**Why this is needed:** After `import pkg::MyClass` or `import pkg::*`, the identifier
`MyClass` must resolve to `pkg::MyClass` without the `pkg::` prefix. The current
`findSymbolsVisibleAt` only pulls `scope = ""` symbols from other files (i.e. the
packages themselves), not their contents. A class inside a package has
`scope = "pkg"` and is invisible at the caller's scope chain unless imports are tracked.

**What is missing:**
- `SvRecordListener` must hook `enterPackage_import_item` (grammar rule 696) and emit
  an `ImportRecord { pkgName, itemName /* or "*" */, line }`.
- A new DB table `imports (id, file_id → files, pkg_name, item TEXT)` where
  `item = "*"` means wildcard.
- `findSymbolsVisibleAt(path, line)` must consult `imports` for the current file:
  - `import pkg::ClassName` — add scope `"pkg"` to the search list, filtered to
    that single name (or add `pkg::ClassName` directly to a candidate set).
  - `import pkg::*` — add scope `"pkg"` to the search list unconditionally.

**Integration tests (once Phase 6 LSP providers are wired):**
- `test_15_import_single.sh`: open a file that does `import util_pkg::MyClass`, hover
  over `MyClass`, verify the definition points into `util_pkg.sv`.
- `test_16_import_star.sh`: `import util_pkg::*`, request completion inside the module,
  verify all package-level symbols appear in the list.

### 6.4 Cross-File Invalidation

**Status:** implemented 2026-09-12, scoped to `` `include `` edges only — see
the "Note" and "Implemented as" below for exactly why, and §6.21 for the
edge kind deliberately left out.

**Why this is needed:** `CompilationController` is single-file: it recompiles a file
when its own content hash changes, but does not detect that other files referencing its
symbols may now be broken. If `MyClass` in `a.sv` loses a field and `b.sv` uses that
field, editing `a.sv` must eventually flag `b.sv` as stale and re-check it.

**Original sketch (superseded by "Implemented as" below, kept for history):**
a `file_dependencies` table `(dependent_file_id → files, dependency_file_id →
files)` populated by a general "reference resolution" pass, walked after every
`compile()` call to recursively recompile every dependent. This predates
imports/instantiations tracking and assumed a resolution pass that doesn't
exist in this codebase — see the note directly below.

**Note, added 2026-09-12 (research pass ahead of implementation):** as things
stand today, only two edge kinds can actually leave a diagnostic stale:
`` `include `` edges (B's compiled unit literally embeds A's text) and
instantiation edges (`LibraryResolver`'s "unresolved instantiation" check).
**Import edges (`import pkg::X`) are deliberately out of scope for this
section, not because they're already handled, but because there is currently
no diagnostic at all that checks whether an imported or declared-type
reference actually resolves to a real declaration** — removing `X` from `pkg`
today produces silence (hover/completion just fail closed), not a stale
error, so there is nothing for cross-file invalidation to refresh. §6.21
proposes closing that gap; if it ships, its own reference-resolution edges
need exactly the invalidation treatment described below for `` `include ``
edges — same name-based-diff shape, different name set. **Instantiation
edges are also deliberately deferred out of this pass**, for a related but
distinct reason found in the same research: `SymbolDatabase::replaceDiagnostics`
does an unconditional `DELETE FROM diagnostics WHERE file_id=?` shared with
`LibraryResolver::appendDiagnostics`'s own rows, so a live edit already
silently wiped a file's "unresolved instantiation" diagnostic (fixed
2026-10-01, §6.21 "Prerequisite done") with no
mechanism to re-add it — building instantiation-edge invalidation on top of
that without fixing it first would just paper over a bug rather than close
it. §6.21's own writeup covers the shared `source`-column fix both need.

**Implemented as (`` `include `` edges only):**
- New table, schema v8: `file_includes(includer_file_id, included_file_id)`
  (`src/db/schema.h`). `CompilationController::compile` (`src/db/compilation_controller.cpp`)
  persists one row per file in its own already-computed, fully-transitive
  include set (the same `includedFiles` list the diagnostics-visibility fix
  builds) via `SymbolDatabase::replaceFileIncludes` — on every real recompile,
  never on a cache hit, and unconditionally (not gated on whether a caller
  asked for the `includedFiles` out-param). Because one compile of a
  top-level file already discovers its *entire* include tree, a reverse
  lookup (`SymbolDatabase::includersOf(path)`) needs no recursion to find
  every file that would need recompiling if `path` changes — it's a single
  flat query.
- `CompilationController::compile` gained a `bool forceRecompile = false`
  parameter: unconditionally skips the content-hash cache-hit check.
  Required because a dependent file's own text can be completely unchanged
  even though something it `` `include ``s just changed — the ordinary hash
  comparison alone would wrongly treat that as a cache hit and skip
  re-parsing it.
- `LanguageServer`'s `textDocument/didSave` handler (`src/lsp/server.cpp`),
  right after its existing §6.18 primary-file recompile, looks up
  `includersOf(savedPath)` and schedules each result on a **second**
  `ChangeDebouncer` instance, `m_dependencyRechecker` (reusing the same class
  §6.8 already built rather than inventing a new queue — its per-key
  coalescing is exactly right here too). Its own fire callback,
  `forceRecompileAndPublish(path)`, reads current text from `m_store` if
  `path` is open (attaching its real client-tracked version) or from disk if
  not (no version — never `didOpen`ed), force-recompiles, and publishes its
  diagnostics plus every one of *its* included files' own (reusing the
  diagnostics-visibility fix's `collectIncludedDiagnostics` helper, factored
  out of `compileAndPublish` for this reuse).
- **Deliberately gated to `didSave`, not `didChange`** — directly validating
  the concern that motivated writing this section in the first place: a
  widely-`` `include ``d file (a shared macros header) could have many
  includers, and recompiling all of them synchronously, or on every
  keystroke-pause, would either stall the server or flood it with cascading
  recompiles during active typing. Save is deliberate and infrequent, exactly
  the reasoning §6.18's own text already established for this same handler.
- **Never holds `m_dataMutex` across the whole cascade.** Each queued
  dependent is an independent `ChangeDebouncer`-fired call: acquire the lock,
  force-recompile *one* file, publish, release. An interactive request
  (hover/completion/...) waiting on the same lock only ever waits behind one
  file's compile time, never the whole fan-out — `ChangeDebouncer::run`'s own
  loop already unlocks its *own* internal mutex before firing each due
  callback in sequence, and `m_dataMutex` itself is only held per-call inside
  `forceRecompileAndPublish`, not across the loop.

**A non-obvious testing subtlety, worth remembering for anyone extending
this:** diagnostics are attributed to the file a problem actually occurs in,
not to every file that transitively includes it (the same per-file
attribution the diagnostics-visibility fix already established) — so
breaking `` `include ``d file A does **not** change includer B's own
diagnostic *count* (it stays 0, correctly). The observable proof B was
genuinely force-recompiled is that B's own recompile re-discovers A as one of
its own included files and republishes A's diagnostics a *second* time (a
version-less echo, distinct from A's own client-tracked publish) — this is
what the unit tests below actually assert, after an initial, wrong attempt
assumed B's own count would change.

**Unit tests (implemented):** `tests/unit/db/test_symbol_database.cpp`
(`replaceFileIncludes`/`includersOf` round-trip, multiple includers of the
same file, overwrite-on-recompile); `tests/unit/db/test_compilation_controller.cpp`
(a real compile persists the edge; persisted independent of whether
`includedFiles` is requested; untouched on a cache hit; `forceRecompile`
genuinely bypasses the cache — proven the same sentinel-symbol way §5.4's own
cache-hit test does, in reverse); `tests/unit/db/test_database.cpp` (schema
creates `file_includes`, schema version 8). New full-stack file
`tests/unit/lsp/test_server_cross_file_invalidation.cpp` (real pipe
transport, same harness shape as `test_server_debounce.cpp`): saving an
included file force-recompiles its one includer (proven via the echo
mechanism above); editing without saving produces no propagation at all
(`hasPendingMessage` proving *no* further message arrives, not just "none for
this URI"); a widely-included file force-recompiles every one of several
includers. Unit suite now at 2000 assertions / 603 test cases, no
regressions.

**Functional test (implemented):** `tests/integration/test_38_cross_file_invalidation.sh`
— against two scratch temp files (A, and B which `` `include ``s A) outside
`SVLSP_ROOT`: dynamically shadows lsp-mode's own `lsp-diagnostics-updated-hook`
with a counting function for the duration of an edit+save on A, and confirms
at least two diagnostics-updated events fire (A's own save-triggered
recompile, plus at least one more from B's asynchronous force-recompile) —
a plain single-file save with no dependents would only ever produce one. This
proxy (an event count, not exact wire-message inspection) was chosen because
`(lsp-diagnostics)` alone can't distinguish "B was recompiled and found
nothing new" from "B was never touched" the way the unit test's version-field
check can; the precise mechanism is already proven directly at the unit
level, so the functional test's job is confirming the wiring reaches a real
client, not re-deriving that proof.

### 6.5 Performance Baseline
- Measure and document: time to parse a large SystemVerilog file, time to answer a
  `definition` query, memory footprint.
- Set minimum acceptable thresholds; add a `make benchmark` target.
- **Open question:** today `svlsp` is stdio-only (`src/main.cpp` — spawned by the
  client, reads/writes stdin/stdout, no CLI args), so the full project compile
  (e.g. ~7-8 min for the full UVM corpus per the handoff's session-3 finding)
  only starts once the editor spawns the process and sends `initialize`/
  `didOpen`. Would a standalone-process-plus-port model (start `svlsp` ahead of
  time as a long-running daemon listening on a TCP/Unix-domain socket, editor
  connects to it rather than spawning it) let the initial project compile begin
  in parallel with editor/session startup instead of serialized after it, and is
  that win worth the added complexity (daemon lifecycle management, port/socket
  discovery, multi-client handling if more than one editor window connects)?
  Revisit once a real large-project compile-time baseline exists here to
  quantify the actual win.
- **Open question:** taking the standalone-daemon idea above further — instead
  of just starting the daemon slightly ahead of the editor within one session,
  would running `svlsp` as a **long-lived, pre-warmed background instance**
  (started once, e.g. every morning before work begins, or kept running
  continuously — independent of any particular editor session's lifetime)
  help with both this section's compile-latency concerns *and* §6.8's
  debounce/async-compile problem, for large real codebases (UVM-scale)?
  Potential wins to weigh: (a) the full-project compile (~7-8 min for the full
  UVM corpus) happens once, off the clock, before anyone opens an editor, so
  no session ever pays it; (b) multiple editor windows/instances working on
  the same codebase could share one already-warm compiled DB instead of each
  independently recompiling the whole project on its own `initialize` (only
  possible once the DB is file-backed/shared — see the very next open
  question below); (c) a persistent process could keep §6.8's debounce
  scheduler "hot" and absorb a burst of edits/recompiles without ever paying
  cold-start cost, and could even keep compiling/refreshing diagnostics for
  files not currently open in any editor. Costs to weigh: daemon lifecycle
  management (who starts/stops/restarts it — a cron job, a systemd user
  service, a manual habit — and what happens to open editors if it crashes or
  is restarted mid-day), staleness if files change on disk outside any
  connected editor's `didChange` notifications (would need filesystem
  watching, which nothing in this codebase does today), and whether
  multi-client/multi-workspace support is even worth building versus just
  making a single editor session's own cold-start faster (the DB-persistence
  open question directly below is a strict subset of this idea and may
  capture most of the win at far lower complexity). Revisit alongside the
  daemon-plus-port question above once a real compile-time baseline exists to
  quantify how much this would actually save versus its added operational
  complexity.
  **Prior art confirmed (investigated 2026-08-28):** this is the standard
  shape for large-codebase build/dev tooling, not a novel idea — Bazel and
  Buck2 both run a persistent background daemon per workspace precisely to
  keep an in-memory dependency graph and caches warm across many separate
  command invocations, rather than re-deriving them from scratch each time;
  Buck2 daemons are shared across client processes keyed by workspace
  ("isolation directory") identity, directly analogous to "multiple editor
  windows on the same codebase share one warm `svlsp`" above. The lifecycle
  question this plan flags (start/stop/restart ownership, staleness on
  external file changes) is exactly what those tools' own daemon-management
  layers solve — worth reading how Bazel/Buck2 handle daemon restart and
  cache invalidation as a model rather than reinventing it, if this is ever
  pursued.
- **Open question:** the `Database`/`SymbolDatabase` layer already supports
  opening against a real file path (`Database` constructor,
  `src/db/database.cpp:11`), but the actual server today always opens
  `":memory:"` (`src/lsp/server.h:35` — "in-memory for now; file path in Phase
  6"), so every restart re-runs the full compile from scratch (again, ~7-8 min
  for the full UVM corpus). If that startup cost proves too slow in practice,
  is it worth switching to an on-disk DB file that persists across server
  restarts — reusing cached symbols/diagnostics for files whose content hash
  (`CompilationController::hashContent`) hasn't changed, only re-parsing what's
  actually stale — instead of (or alongside) the standalone-daemon idea above?
  Tradeoffs to weigh: disk-cache invalidation correctness (stale entries for
  files the DB never revisits), disk space/location conventions, and whether it
  meaningfully compounds with the daemon-plus-port question above versus being
  a simpler independent win. **See also §6.20** — external programs reading the
  live project's structural data (for analysis, dashboards, custom tooling)
  needs this same file-backed switch as its own prerequisite, independent of
  the restart-persistence motivation above.
- **Open question, needs investigation — pre-built/shared DBs for rarely-changing
  library code (UVM, verification IP).** **See §6.19 for a concrete design
  (drafted 2026-09-04), choosing the attach-and-query shape below over a true
  merge, per this bullet's own "Recommended default" conclusion.** A large
  fraction of a real verification
  project's total file count (per `handoff.md`'s UVM-corpus work, ~140 files) is
  third-party or internal library code that changes rarely — new UVM/VIP
  releases, not every edit — but gets fully recompiled from scratch by every
  project that includes it, and again on every server restart while the DB stays
  `:memory:` (see the open question directly above). Since the same library is
  typically reused unmodified across many projects, could `svlsp` ship or build
  **one pre-compiled DB for a given library version once**, and have individual
  projects reuse it instead of each recompiling all ~140 UVM files themselves?
  Two shapes worth investigating, not yet designed:
  - **Attach-and-query, no merge:** point `SymbolDatabase` at the project's own
    DB plus a separate read-only library DB via SQLite's `ATTACH DATABASE`, and
    extend queries (`findSymbolsByName`, `findSymbolsVisibleAt`, etc., §5.3) to
    `UNION` across both. Avoids the id-collision problem below entirely, since
    each attached DB's rows stay namespaced by schema name — but needs checking
    whether every existing query pattern (especially the hand-sorted-in-C++
    `UNION ALL` in `findSymbolsVisibleAt`, and the `file_id`-keyed foreign keys
    in `symbols`/`diagnostics`/`imports`/`instantiations`, `src/db/schema.h`)
    still works cleanly across two attached databases, and how project-side
    edits to a library file (should be rare/unsupported, but must not corrupt
    a shared, reused-by-other-projects DB) are handled.
  - **True merge into one DB:** copy the library DB's rows into the project's
    own DB. Harder, because every table's primary key (`files.id`, `symbols.id`,
    etc.) is a plain autoincrementing surrogate key with no cross-database
    uniqueness guarantee — a naive merge would collide ids and corrupt foreign
    keys; would need an id-remapping INSERT pass (or a schema change to a
    stable, content-derived key such as a path+hash, sidestepping remapping
    entirely — worth comparing against just keeping keys as-is and merging via
    `ATTACH` + `INSERT ... SELECT` with explicit id offsetting).
  - Either shape needs a **library-versioning/invalidation story**: how a
    project pins which pre-built library DB version it wants (a config field
    in `.svlsp.json`/`.svlsp.f`, §6.2?), how staleness is detected if the
    library's source changes without a corresponding rebuilt DB, and where
    pre-built DBs live/are distributed (built by whom, shipped how — this is
    genuinely unexplored, not just an implementation detail).
  - **Prior art confirmed (investigated 2026-08-28) — this is a solved problem
    in the language-tooling space, not something to design from scratch:**
    - **clangd's background index** validates the attach-and-query shape
      almost exactly: it persists one index shard per translation unit to an
      on-disk cache (`.cache/clangd/index`, with common-header shards like the
      STL cached under `$HOME/.cache/clangd/index` — i.e. already
      library/version-scoped, separate from any one project), and stitches
      multiple `SymbolIndex` instances together at query time via a
      `MergedIndex` that layers one index over another so every LSP feature
      sees one combined view — no physical merge, no shared key space, exactly
      the "keep them separate, `UNION` at query time" shape sketched above.
      Reference design doc: clangd.llvm.org/design/indexing.
    - **LSIF (Language Server Index Format) / its successor SCIP** validate
      both the "pre-built-once, reused-by-many-projects" premise *and* solve
      the id-collision problem the true-merge shape runs into here — LSIF
      v0.4.0 added support for dumping large systems project-by-project (in
      reverse dependency order) and combining the separate dumps into one
      database by **linking on stable "monikers"** (content/identity-derived
      cross-index symbol identifiers) rather than any per-dump surrogate key.
      This directly confirms the plan's own aside above: a stable,
      content-derived key (path+hash, or a moniker-style scheme) sidesteps the
      `files.id`/`symbols.id` autoincrement-collision problem entirely, rather
      than needing an id-remapping INSERT pass. (LSIF itself is now considered
      superseded by SCIP for new work, per Sourcegraph.)
    - Practical SQLite-level constraint worth remembering if the attach-based
      shape is pursued: `ATTACH DATABASE`'s default `SQLITE_MAX_ATTACHED` is
      10 databases per connection — fine for one project DB plus a handful of
      library DBs, but would need explicit handling (batching, or a higher
      compile-time limit) if a project ever wanted many separately-versioned
      library DBs attached at once.
    - **Conclusion for whoever picks this up:** don't invent the merge
      mechanism — model the design on clangd's per-shard `MergedIndex` (query
      time, no merge) as the default, and borrow LSIF/SCIP's moniker-style
      stable-key idea only if a true physical merge ever turns out to be
      necessary (e.g. for a single-file-DB distribution format). The
      still-open part is entirely this codebase's own integration surface:
      whether `SymbolDatabase`'s existing queries (`§5.3`) can be reshaped to
      query across an attached library DB cleanly, and the
      versioning/pinning/staleness story above, which has no external prior
      art to borrow — it's project-config design work specific to `svlsp`.
- **Not yet done:** grammar session 6's Fix 4 (`grammar/Sv.g4`, `class_property`'s
  `const` initializer, `constant_expression` → `expression`) is suspected (not
  profiled) to be why the full UVM corpus compile grew from session 5's
  ~14min/~1.3GB to ~16m47s/~6.7GB — the working theory per the handoff is that
  widening every `const` class property's initializer to the much larger,
  recursive `expression` rule triggers ANTLR's expensive full-context prediction
  fallback far more often corpus-wide, compounding with the pre-existing
  `data_type`/`variable_decl_assignment` ambiguity. Before narrowing Fix 4's
  scope (e.g. to a `constant_expression`-plus-`class_new` alternative instead of
  full `expression`), investigate what narrowing would actually give up: which
  real, non-`new(...)` UVM constructs (if any) rely on the full `expression`
  grammar for a `const` property initializer and would regress back to a parse
  error if narrowed. Confirm the performance theory with profiling (e.g. the
  SLL-only-mode technique from Phase 6.5's own session-2 finding) before
  deciding whether the narrowing is worth the risk.

### 6.6 Packaging
- A `make install` CMake target that places the `svlsp` binary and a sample `lsp-mode`
  Emacs snippet in a known location.
- A brief user guide in `docs/usage.md`.

### 6.7 Semantic Diagnostics / Lint Rules — user-extensible pattern rules

**Status:** superseded 2026-12-05 by **§6.50**, which replans it against
today's code: severities, sources, file watching and stored checks all
exist now. The outline below is kept as written in 2026-08.

**Why this is needed:** today `publishDiagnostics` only ever carries ANTLR parse
errors, hardcoded to `DiagnosticSeverity::Error` (`src/lsp/diagnostics.cpp:39`) —
there is no way to flag semantically-valid-but-undesirable code (naming
conventions, deprecated API usage, project-specific gotchas) without writing new
C++/grammar code and rebuilding the server. Note also that the real `diagnostics`
table (schema v5, `src/db/schema.h`) has no `severity` column at all, despite
§5.1's original table sketch listing one — every diagnostic today is implicitly
Error. Teams applying svlsp to a real codebase (see `handoff.md`'s UVM-corpus
work) routinely want lightweight, project-specific checks (e.g. "flag any
`disable fork` without a preceding guard", "warn on direct use of an internal
UVM class outside `base/`") that they can add and iterate on themselves, as they
notice the need, without touching the grammar or recompiling `svlsp`.

**What is missing:**
- Schema migration `MIGRATION_V5_TO_V6`: add `severity TEXT NOT NULL DEFAULT
  'error'` and `source TEXT NOT NULL DEFAULT 'parser'` to `diagnostics`
  (`source = 'parser'` for existing ANTLR diagnostics, `'lint'` for rule-engine
  ones — lets the lint pass clear/refresh its own rows via `appendDiagnostics`
  without wiping a file's parser diagnostics, mirroring the existing
  `appendDiagnostics`/`replaceDiagnostics` split already used for the
  library-resolver's diagnostics, §5.3).
- `src/lsp/diagnostics.cpp`'s hardcoded `DiagnosticSeverity::Error` becomes a
  per-row lookup through a small `severityFor(string) -> lsp::DiagnosticSeverity`
  helper (`"error"→Error`, `"warning"→Warning`, `"info"→Information`,
  `"hint"→Hint`; an unrecognized value defaults to `Warning`, not `Error` — a
  malformed rule's severity typo shouldn't silently become build-breaking).
- New rule data model (`src/lint/lint_rule.h` — lives alongside the engine
  below, not `src/compiler/`, for the same "needs `lsp::json`, unavailable to
  `svlsp_compiler`" reason already documented in §6.2 Stage 3's "Key facts"):
  ```cpp
  struct LintRule {
      std::string id;             // stable identifier, e.g. "no-disable-fork"
      enum class Target { Text, Symbol } target;
      std::string pattern;        // regex — matched against a source line (Text)
                                   // or a SymbolRow field (Symbol)
      std::string symbolField;    // Symbol only: "name" | "detail" | "kind" | "scope"
      std::string symbolKind;     // Symbol only, optional: restrict to one
                                   // ParseRecordKind (e.g. "Class"); "" = any kind
      std::string severity;       // "error" | "warning" | "info" | "hint"
      std::string message;        // may reference regex capture groups: $1, $2, ...
  };
  ```
- **The actual user-facing "update warnings/errors by pattern" mechanism:** a
  plain JSON rules file, `.svlsp-lint.json`, discovered by `ProjectRegistry`
  using the same upward-search precedence list as `.svlsp.json`/`.svlsp.f`
  (§6.2 Stage 5) — a user edits and saves this file, no server rebuild and no
  grammar change required. Example:
  ```json
  {
    "rules": [
      {
        "id": "no-disable-fork",
        "target": "text",
        "pattern": "\\bdisable\\s+fork\\b",
        "severity": "warning",
        "message": "disable fork kills all descendant processes; prefer a named guard"
      },
      {
        "id": "class-naming-convention",
        "target": "symbol",
        "symbolKind": "Class",
        "symbolField": "name",
        "pattern": "^(?!uvm_)[a-z][a-z0-9_]*$",
        "severity": "info",
        "message": "class '$1' does not follow the project naming convention"
      }
    ]
  }
  ```
- `src/lint/lint_engine.h/.cpp`: `LintEngine::loadRules(path) -> vector<LintRule>`
  (JSON parse via `lsp::json`, same dependency `ProjectManifestParser` already
  uses). `LintEngine::evaluate(text, walkResult, rules) -> vector<LintDiagnostic>`
  (a small struct mirroring `ParseError{line, column, message}` plus the new
  `severity`/`ruleId` fields):
  - `Target::Text` rules: run the regex line-by-line over the original
    (pre-macro-expansion) source, translated through the existing preprocessor
    source map (§4.2a) — the same translation path `SvTreeWalker` already uses
    for parse errors, so a hit on a macro-expanded line still reports at the
    user's real file/line.
  - `Target::Symbol` rules: run the regex against each `ParseRecord`/`SymbolRow`
    field named by `symbolField`, filtered by `symbolKind` when set — reuses
    records `SvTreeWalker` already produces (§4.3/§4.4); no new parsing pass.
- `CompilationController::compile` (§5.4) gains a lint pass after the existing
  parse/extract step: load rules via `ProjectRegistry` (cached per discovered
  root the same way `ProjectConfig` is, §6.2 Stage 5 — re-parsing
  `.svlsp-lint.json` on every keystroke would be wasteful), run
  `LintEngine::evaluate`, and persist results via `appendDiagnostics` tagged
  `source = 'lint'` — parser diagnostics keep using `replaceDiagnostics` exactly
  as today, unaffected by this addition.
- A malformed rule (bad regex, unknown `target`/`symbolField`/`severity` value)
  must not crash the server or block compilation: `loadRules` skips just the
  offending rule, records one synthetic diagnostic on the rules file itself
  (`source = 'lint-engine'`, severity `error`) naming the bad rule's `id` and
  the problem, and continues evaluating the remaining valid rules.

**Integration tests (once the schema migration and engine exist):**
- A `.svlsp-lint.json` with one `Text` rule; a fixture containing the pattern
  gets a `Warning` diagnostic at the correct line, a fixture without it gets none.
- A `Symbol`/`Class`/`name` rule against a fixture with one conforming and one
  non-conforming class name; only the non-conforming one is flagged, at its
  declaration line.
- Three rules, one per non-error severity (`warning`/`info`/`hint`); verify
  lsp-mode reports each at its correct LSP severity, not all coerced to `Error`.
- A rules file with one valid rule and one rule with an invalid regex: the
  valid rule still fires, the invalid one produces exactly one engine-level
  diagnostic on the rules file, and the server neither crashes nor hangs.
- Edit `.svlsp-lint.json` on disk between two `didOpen`/`didChange` calls on the
  same SV file and verify (or explicitly decide and document, if not yet
  implemented for v1) whether the new pattern takes effect without a server
  restart — this exercises whatever cache-invalidation the
  `ProjectRegistry`-cached rule set needs, since `ProjectConfig` today
  (§6.2 Stage 5) is cached indefinitely once found with no invalidation on an
  external edit to the config file itself.

**Unit tests:** rule loading (valid, malformed, unknown `target`/`severity`);
`Text`-target matching against preprocessed source plus source-map translation;
`Symbol`-target matching against a `WalkResult`; severity string → enum mapping.

**Open question, deliberately unresolved:** whether `.svlsp-lint.json` rules
should be scoped one-file-per-project-root (as sketched above, matching every
other project-config file this codebase already has) or layerable (a repo-root
file plus optional per-subdirectory override/append files). Start with the
single-file model; revisit only if a real multi-team monorepo use case asks for
finer granularity.

### 6.8 Debounced / Asynchronous Compilation on `didChange` — Implemented (commit `d17855a`, 2026-08-28)

**Status:** implemented as designed below, with one deliberate deviation. Built:
`src/lsp/change_debouncer.h/.cpp` (`ChangeDebouncer` — the recommended one-thread,
`{key → deadline}` scheduler shape below, coalescing rapid `schedule()` calls per
key into one fire after a 300ms quiet period; `cancel()` for `didClose`); `didChange`
now updates `DocumentStore` immediately and calls `m_debouncer.schedule(uri)`
instead of compiling inline; a coarse `std::mutex m_dataMutex` in `LanguageServer`
guards `DocumentStore`/`Database`/`SymbolDatabase`/`CompilationController`/
`ProjectRegistry` across every handler, exactly the "minimum fix" described below.
**Deviation:** the framework's `lsp::AsyncNotificationResult`/`ThreadPool` support
described below turned out to be unnecessary — `didChange`'s handler already
returns immediately after `schedule()`, so `ChangeDebouncer`'s own worker thread
alone is sufficient to get the actual compile off the message-read thread; that
extra layer would have added complexity with no behavioral benefit here. All four
integration-test scenarios below are covered by
`tests/unit/lsp/test_server_debounce.cpp` (a full-stack test driving a real
`LanguageServer` over a real `Content-Length`-framed pipe transport, asserting
actual diagnostic *content* changes correctly across a debounced edit, not just
timing); the unit-test list below is covered by `tests/unit/lsp/
test_change_debouncer.cpp`. **Still open, unchanged:** the "Open question" at the
end of this section (fixed vs. configurable debounce interval) — not revisited,
per its own stated criterion ("only if real usage shows one value doesn't suit
both small and very large files").

**Why this is needed:** today `didChange` triggers a full, synchronous
`CompilationController::compile()` on the *same thread* that reads the LSP
transport (`src/lsp/server.cpp:72-79`, `MessageHandler::processIncomingMessages`
reads and processes exactly one message per call, `messagehandler.cpp:23-64`).
Since `textDocumentSync = Full`, every keystroke resends the whole document and
re-runs a full compile before the server reads its next message — including a
concurrent `hover`/`completion` request or the *next* `didChange`. Given the
documented per-file ANTLR parse cost (`handoff.md` — multi-second on large real
class bodies), fast typing can back the server up arbitrarily far behind the
editor, with no debouncing or coalescing today: each queued `didChange` is
compiled in full, one at a time, in arrival order.

**What is missing:**
- A debounce layer: on `didChange`, don't compile immediately — store the
  latest text/version for that URI and (re)start a short timer (~250-500ms,
  exact value TBD by feel-testing in Emacs). Only compile when the timer fires
  with no newer edit having arrived for that URI in the meantime. Standard
  pattern used by vscode/rust-analyzer/clangd; this codebase has no timer or
  event-loop facility today, so this needs a small purpose-built scheduler —
  not a per-keystroke thread. Recommended shape: one dedicated background
  thread owning a `{uri → {pendingText, pendingVersion, deadline}}` map,
  woken by a `std::condition_variable` either on a new `didChange` (reset the
  deadline) or when the nearest deadline elapses (compile, then remove the
  entry); `didClose` erases any pending entry for that URI.
- Getting the compile itself off the message-read thread. The framework
  already has the primitive for this: a notification handler may return
  `lsp::AsyncNotificationResult` (`= std::future<void>`), and when the
  incoming message isn't part of a batch (the normal case), the framework
  offloads waiting on that future to its own `ThreadPool` instead of blocking
  `processIncomingMessages()` (`third_party/lsp-framework/lsp/
  messagehandler.inl:113-142`). This alone is *necessary but not sufficient*:
  without the debounce layer above, it just moves per-keystroke compiles onto
  background threads without coalescing them, wasting work and still
  producing out-of-order diagnostic publishes.
- **Thread-safety, the real cost of this change.** Every shared piece of state
  is touched only from the single message-loop thread today and has zero
  locking: `DocumentStore` (`src/lsp/document_store.h`) is a bare `std::map`
  with no mutex; `m_symbolDb`/`m_db` are read by every position-based provider
  (hover/definition/completion) with no synchronization against a concurrent
  compile's writes. Moving compiles to a background thread makes
  `m_store.update()` (from the debounce worker) race against `m_store.get()`
  (from a hover/completion request on the main thread) — undefined behavior
  as the code is written today. Minimum fix: a mutex guarding `DocumentStore`
  access and one guarding `SymbolDatabase`/`Database` access, held across each
  full read or write (SQLite's own internal locking protects its process-wide
  state but not this codebase's higher-level assumption that a read observes
  a fully-compiled, self-consistent set of files).
- **Version correctness on publish.** After a debounced compile finishes,
  `publishDiagnostics` must carry the version that was actually compiled. With
  a "latest-edit-wins, older pending edit is simply replaced" debounce design
  this falls out naturally (there is only ever one pending version per URI),
  but it's worth an explicit test since a race here would silently show stale
  diagnostics as current.
- **What this does *not* fix:** debouncing reduces compile *frequency*, not
  per-compile *cost* — a multi-second compile on a large real file will still
  stall that file's diagnostics after the user pauses typing. That's the
  separate, already-tracked ANTLR parse-performance gap in §6.5; the two are
  complementary, not redundant.

**Integration tests:**
- Rapid-fire `didChange` (e.g. 10 changes within 100ms) on one document
  results in exactly one compile/`publishDiagnostics` for that document, not
  ten, and it reflects the *final* text.
- A `hover`/`completion` request sent while a debounced compile is pending (or
  running) for the same document still gets answered promptly from the
  previously-compiled DB state, rather than blocking behind the pending
  compile.
- `didClose` sent before a debounce timer fires results in no compile and no
  `publishDiagnostics` for that URI.
- Two different open documents each get their own independent debounce timer
  (editing one does not delay or coalesce with edits to the other).

**Unit tests:** debounce scheduler in isolation (reset-on-new-edit behavior,
fires once after the quiet period, per-URI independence, cancellation on
close) — should be testable without spinning up the real LSP transport, using
a fake clock or a short real interval plus generous test timeouts.

**Open question, deliberately unresolved:** whether the debounce interval
should be a fixed constant or configurable via `initializationOptions`
(mirroring how `explicitProjectConfigPath` is already threaded through, §6.2
Stage 5) — start with a fixed constant; revisit only if real usage shows one
value doesn't suit both small and very large files.

---

### 6.9 Keyword Completion

**Status:** implemented 2026-09-02, extended beyond this section's original
sketch: the user explicitly asked for **context-legality**, not just a flat
merged keyword list — illegal completions (their example: `module` offered
while already inside a module; SV design units cannot nest) must be
suppressed, not just ranked lower.

Implementation grounds legality in the one piece of position infrastructure
this codebase has: `SymbolDatabase::scopeAtPosition` (which
`findSymbolsVisibleAt` already relies on) reports the innermost enclosing
**declaration scope** at a cursor — `Module`/`Interface`/`Program`/`Package`/
`Class`/`Function`/`Task`, or `""` (top level). A new sibling,
`SymbolDatabase::scopeKindAtPosition` (`src/db/symbol_database.h/.cpp`), same
query shape, returns that scope's `kind` string instead of its name path.
`src/lsp/sv_keywords.h` holds the full ~254-entry keyword table (script-
extracted from every identifier-syntax literal in `grammar/Sv.g4` — see that
header's own comment for the exact extraction pattern), each tagged with a
`KeywordContext` bitmask over those 8 scope kinds. `CompletionProvider::
getCompletion` (`src/lsp/completion.cpp`) merges legal-for-this-scope keyword
candidates in with `findSymbolsVisibleAt`'s DB rows *before* the
`candidates.empty()` check (fixing this section's own flagged early-return
gap: an empty-DB file now still offers top-level keywords) and fuzzy-scores
both through one unified `Candidate{name, kind, detail}` pipeline. The
dot-completion branch (§6.10) is untouched — no keywords merge after an
explicit `.`, since there's no such thing as `foo.if`.

**Disclosed scope limit, deliberate:** this is *declaration-scope*
granularity, not statement/block granularity — nothing in this codebase
tracks "inside an `always_ff` block" vs "directly in the module body" (both
report scope kind `Module`, since `always`/`initial`/`begin`/`if` aren't
`ParseRecordKind`s). Legality is enforced at exactly the grain the user's own
example needs, not finer. A subtlety worth remembering for anyone extending
`sv_keywords.h`: an "end*" keyword (`endmodule`, `endclass`, `endfunction`,
`endtask`, `endinterface`, `endpackage`) is typed while the cursor is *still
inside* the body it closes, so it must be scoped to that body's own kind
(`KwModule`, `KwClass`, ...) — **not** to wherever the matching opener
(`module`, `class`, ...) is itself legal to type. Getting this backwards was
the exact bug caught by this feature's own unit tests during implementation
(`endmodule`/`endclass`/`endfunction`/`endtask` all needed fixing after an
initial pass bucketed openers and closers identically). Per-keyword context
assignment is grounded in `Sv.g4`'s own rule structure plus SV domain
knowledge, not a verified line-by-line LRM audit — same disclosed-uncertainty
posture as §6.13's built-in method lists — with a few genuinely uncertain
cases (`checker`/`endchecker` nesting) called out in the header's own
comments rather than asserted with false confidence. Where real legality
spans an unmodeled sub-context (e.g. `coverpoint`/`bins` are only legal
*inside* a covergroup body, which isn't its own tracked scope kind), the
keyword is bucketed with its nearest enclosing trackable context rather than
dropped — false positives are the accepted failure mode, never false
negatives.

Tests: `tests/unit/lsp/test_sv_keywords.cpp` (table sanity + representative
context-bucket spot-checks), new `CompletionProvider` cases in
`tests/unit/lsp/test_completion.cpp` covering top-level/Module/Class/Function
scope legality (including the "can't nest modules" case) plus a
`scopeKindAtPosition` unit in `tests/unit/db/test_symbol_database.cpp`;
functional coverage in `tests/integration/test_28_keyword_completion.sh` +
fixture `tests/integration/fixtures/keyword_completion.sv`.

Original sketch (superseded by the above, kept for history):

**Why this is needed:** `CompletionProvider::getCompletion`
(`src/lsp/completion.cpp`) only ever ranks rows from
`db.findSymbolsVisibleAt(path, line1)` — declared symbols (modules, classes,
signals, etc.). SystemVerilog reserved words (`always_ff`, `logic`, `endmodule`,
`interface`, `foreach`, ...) never appear as completion candidates today, even
where one is the only thing that can syntactically go next (e.g. right after a
newline inside a module body, or after `always_`). §3.6's original scope
("keywords, module ports, signal names, macros") already named this; it was
never implemented and dropped off the visible gap list once fuzzy-matching
symbols shipped.

**What is missing:**
- **A keyword list.** The grammar (`grammar/Sv.g4`) has no centralized lexer
  token for keywords — they're inline string literals scattered across parser
  rules (e.g. `'module'` at `Sv.g4:69`, `'always'` at `Sv.g4:2053`), so there is
  no single rule to enumerate. Two options: (a) hand-maintain a list from the
  LRM (IEEE 1800-2017 Annex B, "Keywords"), or (b) script-extract every quoted
  literal from `grammar/Sv.g4` matching identifier syntax (`'[a-z_][a-z0-9_]*'`)
  and dedupe — cheaper to keep in sync as the grammar evolves, but would need a
  one-time pass to hand-filter any accidental non-keyword matches. Store as a
  `static const` list (e.g. `src/lsp/sv_keywords.h`), not derived at runtime.
- **Context-blind vs. context-aware surfacing.** Simplest correct starting
  point: always include the keyword list as additional candidates in
  `getCompletion`, fuzzy-scored against the prefix exactly like symbol rows
  today (same `fuzzyScore` call, same sort) — a keyword is a candidate
  wherever an identifier-like token is being typed, same as any symbol.
  **Not pursuing real syntactic position-awareness** (e.g. suppressing
  `endmodule` inside an expression) in the first cut — that needs parser
  state at the cursor, which nothing in `SvTreeWalker`/`ParseRecord` provides
  today; matches this codebase's existing "text/fuzzy, not semantic" posture
  for completion.
- **The `rows.empty()` early return.** `getCompletion` currently does
  `if (rows.empty()) return nullptr;` before any scoring — a file with zero
  visible DB symbols (e.g. an empty new buffer) returns no completions at
  all today. Once keywords are a candidate source independent of
  `findSymbolsVisibleAt`, this early return must move past the point where
  keyword rows are merged in, or keyword completions will wrongly disappear
  exactly when a mostly-empty file needs them most.
- **Completion item kind.** LSP has `CompletionItemKind.Keyword` (14) —
  `completionKindFor` (`src/lsp/symbol_utils.cpp`) maps DB kind strings to
  `CompletionItemKind` today; keyword rows aren't DB rows, so they need their
  own direct `item.kind = lsp::CompletionItemKind::Keyword` assignment rather
  than going through that DB-kind mapping function.

**Functional test:** trigger completion at a position where only a keyword
plausibly makes sense (e.g. start of a line inside a module body, or a
partial like `alw` triggering `always`/`always_comb`/`always_ff`/`always_latch`);
verify the keyword appears in the Emacs completion list alongside any
symbol matches.

**Unit tests:** keyword list is present in results with no typed prefix
(merged with symbol rows, not replacing them); a keyword-matching prefix
(`alw`) ranks and returns the right keyword candidates via the existing
fuzzy scorer; a file with zero DB symbols still returns keyword completions
(regression test for the `rows.empty()` early-return fix above).

**Open question, deliberately unresolved:** whether to ship the full LRM
Annex B keyword set as-is, or trim to commonly-typed ones (there are a few
hundred, including many rarely-used verification/assertion keywords) — start
with the full set from whichever source (Annex B or grammar-extracted) is
chosen above; only trim if real usage shows the completion list feels noisy.

---

### 6.10 Dot / Member-Access Completion (`foo.bar`)

**Status:** implemented 2026-09-01. Single-segment case only, as recommended
below. Two scoped deviations from this section's original sketch, both
documented in code:
- `detail`-population only covers `Signal` and `Parameter`, not `Port` —
  `Port`'s `detail` was already in use for port direction (see
  `ParseRecord::detail`'s doc comment and `enterAnsi_port_declaration`), and
  overloading it with type text too would have silently broken existing
  Port-hover behavior (`test_sv_listener.cpp`/`test_document_symbols.cpp`
  hardcode `"input"` as a Port's `detail`). Dot-completion on a class/
  interface-typed port isn't supported by this first cut.
- `enterNet_declaration` also needed the same `userTypeName()` treatment,
  not just `enterData_declaration` as originally sketched: a bare
  `MyClass foo;` turned out to be grammatically ambiguous between
  `data_declaration` (MyClass classified as a `data_type`'s
  `type_identifier`) and `net_declaration`'s own alt 2 (MyClass classified
  as a `net_type_identifier` — a user-defined nettype) — this codebase's
  grammar resolves that case via the latter, not the former, so
  `enterData_declaration` alone never saw it. A second, distinct
  manifestation of the same "identifier classification needs a symbol
  table" problem already documented for `data_type`'s own alternatives
  (grammar quirks table, `handoff.md`) — not previously noticed because
  nothing depended on which alt fired until now.

**Why this is needed:** `CompletionProvider::getCompletion` always scores
candidates from `db.findSymbolsVisibleAt(path, line1)` — every symbol visible
by lexical scope at that line, regardless of what was typed before the
cursor. When completion is triggered right after a `.` (e.g. typing `foo.` or
`foo.ba`), the only sensible candidates are `foo`'s own members (its class's
methods/properties, an interface's signals, a struct's fields) — not every
symbol visible in the enclosing scope. Today a `.` gets no special handling
at all: `wordAtPosition` (`src/lsp/symbol_utils.cpp`) treats `.` as a
non-identifier boundary and simply stops there, so the object being
dereferenced is silently dropped and the candidate set stays scope-wide
instead of narrowing to the object's type.

**What is missing:**
- **Detecting a dot-completion context.** `wordAtPosition` walks left from
  the cursor only over identifier characters (`isId`: alnum/`_`/`$`); it
  needs a sibling helper (or an extension returning both the typed prefix
  *and* whatever identifier chain precedes an immediately-preceding `.`) that
  additionally walks left across `.` to recover the object expression, e.g.
  for `foo.b|` (cursor at `|`) yield `{object: "foo", prefix: "b"}`, and for
  `foo.|` yield `{object: "foo", prefix: ""}`. Only the single-segment case
  (`foo.bar`) is in scope for a first cut; chained access (`foo.bar.baz`) is
  explicitly deferred (see open question below).
- **Resolving the object's declared type.** This is the real gap, not the
  parsing above: nothing in the schema captures a variable's declared type
  today. `enterData_declaration` (`src/compiler/sv_tree_walker.cpp:241-250`)
  emits a `Signal` `ParseRecord` with an empty `detail` — the `MyClass` in
  `MyClass foo;` is parsed but never recorded anywhere. `detail` is
  otherwise used for exactly this kind of kind-specific payload (port
  direction, class parent, return type — see `ParseRecord::detail` in
  `src/compiler/parse_record.h`), so the natural fix is populating it with
  the declared type text for `Signal`/`Port`/`Parameter` records whose
  declaration is a named user type (class/interface/struct/typedef), leaving
  it empty for built-in types (`logic`, `int`, ...) where there's no member
  scope to resolve into. Schema/`SymbolRow` need no changes — `detail`
  already round-trips through `symbols.detail`.
- **Looking up the type's member scope.** Once the object's declared type
  name is known, `SymbolDatabase::findSymbolsInScope(scope)`
  (`src/db/symbol_database.cpp:336`) already does exact-scope member lookup
  — this is exactly what backs today's non-dot completion's local-scope arm,
  so no new query is needed, only a new call site: resolve `foo`'s `detail`
  by looking `foo` itself up (`findSymbolsByName`/`findSymbolsVisibleAt`
  scoped search for the identifier before the dot), then
  `findSymbolsInScope(thatDetailValue)` instead of
  `findSymbolsVisibleAt(path, line1)` for the member list.
- **`CompletionProvider::getCompletion` branch.** Add the dot-context check
  before building the candidate set: if `wordAtPosition`'s extended helper
  reports an object expression, resolve it to member rows as above and
  fuzzy-score only those against `prefix`; otherwise fall through to
  today's `findSymbolsVisibleAt` behavior unchanged. An object that fails to
  resolve (undeclared variable, built-in type, unresolved cross-file type)
  should return `nullptr`/empty rather than silently falling back to
  scope-wide completion — offering unrelated symbols after an explicit `.`
  would be a worse result than offering nothing.

**Functional test:** declare `MyClass foo;` with `MyClass` having a known
method/property; trigger completion at `foo.` and at `foo.<partial-prefix>`;
verify only `MyClass` members appear (Emacs). Negative case: completion after
`.` on a built-in-typed variable (e.g. `int x; x.`) returns no completions,
not the whole visible scope.

**Unit tests:** the dot-detection helper on `foo.|`, `foo.b|`, and (for
contrast) `foo|` / bare `.` with no preceding identifier; `detail`
population for a class-typed `Signal`/`Port` declaration; end-to-end
`getCompletion` returning exactly the target class's member rows for a
`foo.` request, scored/sorted the same way as the existing prefix path.

**Open question, deliberately unresolved:** whether to support chained
member access (`foo.bar.baz`, where `bar`'s own type must itself be resolved
to reach `baz`'s scope) in this pass or defer it — start with the
single-segment case (`foo.bar`) as recommended above, since it already
requires the new `detail`-population work end to end; extend to chains only
if real usage shows single-segment dot completion isn't enough. Also
unresolved: whether array/queue-typed objects (`foo[0].bar`) and `this.`/
`super.` inside a class body are treated specially or naturally fall out of
the same object-identifier resolution (`this`/`super` aren't ordinary
declared variables, so `findSymbolsByName` won't find them as-is) —
worth a quick scoped follow-up once the base case above lands, not blocking
it.

---

### 6.11 Configurable Fuzzy-Matching Toggle

**Status:** implemented 2026-09-04, following this section's own original
sketch essentially as designed (the parameter-threading option was taken
over the non-static-class alternative, exactly as recommended below).

**As implemented:** `ServerState` (`src/lsp/server_state.h/.cpp`) gained
`fuzzyCompletionEnabled()`, mirroring `explicitProjectConfigPath()` exactly:
a private `extractFuzzyCompletionEnabled(params)` static helper reads
`initializationOptions.svlsp.fuzzyCompletion`, defaulting to `true` (fuzzy
matching stays on, today's behavior unchanged) whenever
`initializationOptions` is absent, isn't an object, the nested `svlsp` key is
missing/not an object, or `fuzzyCompletion` is missing/not a JSON boolean —
resolved once in `handleInitialize` and fixed for the server's lifetime, the
same "no live reconfiguration" posture `explicitProjectConfigPath` already
has. `CompletionProvider::getCompletion` (`src/lsp/completion.h/.cpp`) gained
a `bool fuzzyEnabled = true` parameter (default preserves every pre-existing
call site and unit test unchanged); the server's own
`textDocument/completion` handler (`src/lsp/server.cpp`) passes
`m_state.fuzzyCompletionEnabled()` through explicitly.

The disabled path lives entirely inside the shared `buildCompletionItems`
helper (`src/lsp/completion.cpp`) — both the dot-completion branch and the
plain-scope branch call through the same function, so neither needed its own
copy of this logic. With `fuzzyEnabled=false` and a non-empty prefix, a
candidate is kept only via a strict, case-sensitive
`compare(0, prefix.size(), prefix) != 0` prefix rejection (matching §3.6's
own documented description of the pre-fuzzy state) instead of `fuzzyScore`;
the `std::sort` re-rank is skipped entirely (candidate/DB order preserved,
not re-derived); no `sortText` is assigned. An empty prefix is unaffected
either way (every candidate stays in, unranked, matching current behavior
regardless of the flag) — this was already true before this section and
needed no change.

**A subtlety the original sketch didn't anticipate, found while writing the
disabled-mode unit tests:** for any candidate set that actually *survives* a
strict-prefix filter, fuzzy-enabled ranking degenerates to the exact same
relative order strict/disabled mode already preserves. A full literal-prefix
match scores identically for every surviving candidate (same word-boundary
and contiguous-run bonuses, since the matched span is identical), so
`buildCompletionItems`'s own score-tie tie-break (candidate name, ascending)
is the only thing distinguishing them when fuzzy is on — and that happens to
coincide with plain alphabetical order for candidates sharing the same scope
depth. Proving disabled mode truly preserves *DB* order (not just "an order
indistinguishable from fuzzy's tie-break") therefore needed a candidate pair
at two different scope depths, since `findSymbolsVisibleAt`'s own SQL-side
sort (deepest scope first, name second) and fuzzy's flat
score-then-name-only sort genuinely disagree once scope depth is allowed to
differ — see `tests/unit/lsp/test_completion.cpp`'s
"fuzzyEnabled=false preserves DB order, not fuzzy tie-break order" test for
the worked example.

**Verification:** unit tests extend both `tests/unit/lsp/test_server_state.cpp`
(the same present/absent/wrong-type/non-object matrix `explicitProjectConfigPath`
already has, for `true`/`false`/default) and `tests/unit/lsp/test_completion.cpp`
(a typo'd/skip-tolerant prefix that fuzzy-matches WIDTH is rejected outright
when disabled; a strict-prefix match still succeeds with no `sortText`
attached; the DB-vs-tie-break order distinction above; and that omitting the
parameter is byte-for-byte identical to passing `true` explicitly).
Functional test `tests/integration/test_35_fuzzy_completion_toggle.sh`
reuses the `fuzzy_completion.sv` fixture test_25 already established, proving
the flag reaches `CompletionProvider` through a real `initialize` handshake,
not just at the unit level — the one real complication: every fixture in
this repo shares one lsp-mode workspace/server process (see test_21's own
header comment on this), so observing the flag's effect requires actually
tearing that shared workspace down and reconnecting with new
`initializationOptions`. `lsp-workspace-restart` was tried first and found
unreliable here (its respawn is driven asynchronously off the *dying*
workspace's own buffer list via the process sentinel, and a
`textDocument/completion` request sent immediately after intermittently
raced a not-yet-fully-reattached buffer, timing out); the test instead does
an explicit `lsp-workspace-shutdown` (`lsp-restart` is set to `ignore` in
`emacs-test-init.el`, so nothing auto-respawns it), polls for the killed
process to actually die before proceeding (`lsp-workspace-shutdown` only
kills the process — the session's `folder->servers` table isn't cleaned up
until the process sentinel fires asynchronously on process death, so
skipping this wait let a fresh buffer open race that cleanup and reattach to
the dying workspace instead of spawning a new one), then opens a *fresh*
buffer of the same fixture — the same "no workspace yet for this root"
connect path every other test in this suite already relies on. The test
file's own last step unconditionally resets the option to absent and
reconnects again, restoring the shared workspace to its default (fuzzy-on)
state for every test that runs after it, regardless of whether the earlier
assertions in the same file passed.

**Original sketch, kept below for history:**

**Why this is needed:** `CompletionProvider::getCompletion`
(`src/lsp/completion.cpp`) unconditionally fuzzy-scores every candidate via
`fuzzyScore` when a prefix is typed (§3.6). This is a good default, but it's
a real behavior change from strict-prefix matching (skip-tolerant, reordered
matches never match but non-contiguous ones do) that not every user/editor
setup wants — e.g. someone relying on the exact-prefix ordering for muscle
memory, or wanting deterministic results for scripted/automated completion
requests. There's no way to turn it off today short of editing source.
This should apply uniformly to whatever candidate set completion is scoring
against, including keyword rows (§6.9) and dot/member rows (§6.10) once
those land, since both are proposed to reuse the same `fuzzyScore`/sort call.

**What is missing:**
- **A new `initializationOptions.svlsp.fuzzyCompletion` boolean**, following
  the exact pattern `ServerState::extractProjectConfigPath`
  (`src/lsp/server_state.cpp:60-70`) already establishes for
  `svlsp.projectConfig`: absent/non-object/wrong-type all mean "use the
  default" (fuzzy **on**, preserving today's behavior unchanged) — no client
  needs to opt in to get current behavior. `ServerState` gains a
  `fuzzyCompletionEnabled()` accessor mirroring
  `explicitProjectConfigPath()` (`src/lsp/server_state.h:46-50`), set once
  in `handleInitialize`, fixed for the server's lifetime — same "resolved at
  `initialize`, not live-reconfigurable" posture as the project-config path,
  for the same reason (no `workspace/didChangeConfiguration` handling exists
  in this codebase today).
- **Threading the flag into `CompletionProvider::getCompletion`.**
  `getCompletion` is currently a stateless `static` method
  (`src/lsp/completion.h`) taking `(params, db, docText)` with no server
  reference; it needs either a new `bool fuzzyEnabled` parameter (simplest,
  keeps it stateless — `LanguageServer` reads
  `m_state.fuzzyCompletionEnabled()` at the `textDocument/completion`
  handler call site and passes it through) or the class becomes
  non-static/constructed with the flag. Prefer the parameter — matches this
  codebase's existing "pass config in, don't stash server-wide flags on
  providers" style (`CompilationController::compile`'s `config` parameter is
  the closest precedent).
- **Disabled behavior.** With the flag off, restore exactly the
  pre-fuzzy-matching semantics §3.6 describes as the prior state: strict
  prefix filter (`row.name.compare(0, prefix.size(), prefix) != 0` to
  reject), DB order preserved, no `sortText` assigned, no ranking — i.e.
  skip the `fuzzyScore` call and the `std::sort` entirely rather than
  special-casing fuzzy score `0` as "off" (a real fuzzy match can legitimately
  score low; that's not the same thing as strict-prefix-only).

**Functional test:** two Emacs runs (or two requests against the same
running server via two different `initialize` calls) with
`fuzzyCompletion: true` vs `false`/absent — a misspelled/non-contiguous
prefix that fuzzy-matches a symbol should be present in the `true` case and
absent in the `false` case.

**Unit tests:** `ServerState::extractFuzzyCompletionEnabled`-equivalent
parsing (present-true, present-false, absent, non-object, wrong-type — all
mirroring the existing `extractProjectConfigPath` test matrix); `getCompletion`
with the flag off returns strict-prefix-only, DB-ordered, un-ranked results
for a non-contiguous prefix that would otherwise fuzzy-match; with the flag
on (or omitted), behavior is byte-for-byte unchanged from today's tests.

**Open question, deliberately unresolved:** whether this ever needs to be
per-request rather than server-wide/fixed-at-`initialize` (e.g. a client
exposing its own "fuzzy matching" editor setting that can flip mid-session)
— start with the fixed-at-`initialize` model above, consistent with how
`explicitProjectConfigPath` already works and how §6.8's debounce interval
is deliberately *not* made configurable yet (§6.12 proposes changing that);
revisit only if a real editor integration needs it to change without
restarting the server.

---

### 6.12 Configurable Debounce Interval

**Status:** done 2026-12-05 as §6.48 S4 (`initializationOptions.svlsp.debounceMs`). Resolves the open question §6.8 deliberately left
unresolved ("start with a fixed constant; revisit only if real usage shows
one value doesn't suit both small and very large files") and item #10/§6.8's
"Remaining open point" in `handoff.md`.

**Why this is needed:** `ChangeDebouncer`'s 300ms quiet-period is currently a
hardcoded default (`std::chrono::milliseconds delay =
std::chrono::milliseconds{300}` at `src/lsp/change_debouncer.h:26-27`), and
`LanguageServer` never passes an explicit value, so every project gets the
same interval regardless of file size or machine speed. §6.5's documented
per-file ANTLR parse cost (multi-second on large real class bodies) means
300ms may fire a debounced compile that's still nowhere near done before the
*next* keystroke's compile is queued behind it on very large files, while a
tiny file might tolerate (and a fast typist might prefer) a shorter delay.
This should be a value users/editors can tune per-project rather than a
constant baked into the binary.

**What is missing:**
- **A new `initializationOptions.svlsp.debounceMs` integer**, same
  extraction pattern as `svlsp.projectConfig`
  (`ServerState::extractProjectConfigPath`, `src/lsp/server_state.cpp:60-70`)
  and the proposed `svlsp.fuzzyCompletion` in §6.11: absent/non-object/
  wrong-type/non-positive all mean "use the existing 300ms default." Add a
  `ServerState::debounceInterval()` accessor (or similar) returning
  `std::chrono::milliseconds`, mirroring `explicitProjectConfigPath()`.
- **The construction-order wrinkle, the real blocker here.** Unlike §6.11's
  flag (only ever read at the moment a `textDocument/completion` request is
  handled, well after `initialize`), `m_debouncer` is a `LanguageServer`
  member constructed **in the constructor's member-initializer list**
  (`src/lsp/server.cpp:15-17`), which runs at process startup — before the
  client has sent `initialize` and before `initializationOptions` exist at
  all. `ChangeDebouncer`'s constructor can't be handed a value that doesn't
  exist yet. Two ways through:
  (a) give `ChangeDebouncer` a `setDelay(std::chrono::milliseconds)` mutator
      called from the `initialize` handler once `m_state.debounceInterval()`
      is available, applied to future `schedule()` deadlines only (not
      retroactively to whatever's already pending); requires guarding
      `m_delay` with the existing `m_mutex` (`src/lsp/change_debouncer.h:44,
      46`) since it's currently read unsynchronized in the worker's `run()`
      loop, safe only because it's never mutated post-construction today; or
  (b) keep `ChangeDebouncer` immutable but stop constructing it in
      `LanguageServer`'s member-initializer list — switch it to a
      `std::optional<ChangeDebouncer>` or heap-owned member, constructed
      lazily inside `handleInitialize`'s call path once the interval is
      known. Larger structural change (every use site would need a
      null/not-yet-constructed check for the brief window between process
      start and `initialize`, though in practice `didChange` can't arrive
      before `initialize` per the LSP spec's own ordering guarantee, so that
      window is inert).
  Prefer (a): smaller diff, keeps `ChangeDebouncer` unconditionally
  constructed (matching every other `LanguageServer` member today), and the
  mutex it already has makes a synchronized setter cheap.
- **Validation.** A client-supplied `debounceMs` of `0` or negative is
  nonsensical (0 would mean "never coalesce," defeating §6.8 entirely) —
  clamp to the existing 300ms default rather than accepting it literally, and
  note this in whatever docs eventually cover `initializationOptions.svlsp.*`
  (none exist yet as of this writing — first configurable option was
  `projectConfig`, this would be the third alongside §6.11's flag).

**Functional test:** start the server with `debounceMs: 50` and with the
default (absent); type a burst of edits into an Emacs buffer in both cases
and confirm the shorter interval visibly reduces time-to-diagnostics-update
without breaking the existing single-publish-per-burst guarantee from
§6.8's integration tests.

**Unit tests:** `ServerState` extraction matrix for `debounceMs` (present
valid, present zero/negative, absent, non-object, wrong-type); `ChangeDebouncer::setDelay`
changes the interval used for *subsequently scheduled* keys without
disturbing an already-pending deadline for a key scheduled before the call
(extends `tests/unit/lsp/test_change_debouncer.cpp`); a `LanguageServer`-level
test (extending `tests/unit/lsp/test_server_debounce.cpp`) confirming a
custom `initializationOptions.svlsp.debounceMs` actually changes observed
fire timing end-to-end.

**Open question, deliberately unresolved:** what the effective interval
should default to, or whether it should scale automatically with file size
instead of being a single flat value — out of scope here; this section only
makes the *existing* fixed 300ms into a configurable-but-still-flat value,
per §6.8's own stated resolution criterion.

---

### 6.13 Built-in Container & Randomization Method Completion (queues, associative arrays, mailboxes, `randomize`)

**Status:** implemented 2026-09-02, expanded well beyond this section's
original scope after the user rejected a first-pass plan as
under-researched (naming `process` as a concrete miss). The shipped set,
closed by that re-research: queues, associative arrays, dynamic arrays,
fixed-size unpacked arrays, `mailbox`, `semaphore`, `process`, `string`,
`event` (`.triggered`), and the randomize-family methods every class
implicitly gains.

Every claim below was verified empirically by piping real LSP requests
into `build/debug/svlsp` (the smoke-test pattern earlier in this doc), not
just inferred from the grammar — reading the grammar alone was previously
shown unreliable for this exact question (see the `data_type`/
`net_declaration` ambiguity in "Sv.g4 grammar quirks" in `handoff.md`).
Findings that changed the plan: (1) `int arr[];` (a dynamic array) is
**already** recorded as a `Signal` today — the grammar's alternate
`dynamic_array_variable_identifier` production that looked like it should
fire does not; ANTLR resolves it via the ordinary
`variable_identifier variable_dimension*` alternative instead, so no
tree-walker bug existed, only a missing tag; (2) `process` and `semaphore`
already get a correct `detail` via `userTypeName()`'s existing `class_type`
path today (neither is a grammar keyword), so — like `mailbox` — they
needed zero tree-walker changes, only a lookup-table entry keyed by literal
type name; (3) `string`/`event` are bare literal `data_type` alternatives
with no `type_identifier()`/`class_type()` accessor, so a **separate**
detection helper (`builtinBareTypeTag`, checking `data_type()->getText()`)
was needed rather than extending `userTypeName()`; (4) fixed-size unpacked
arrays (`int arr[8]`) get the LRM §7.12 locator/ordering/reduction methods
too, via the exact same per-declarator dimension scan already needed for
queues/associative arrays — in scope now, left out of the original sketch
only by oversight, not a deliberate cut.

**Deliberately still out of scope:** covergroup built-in methods
(`cg.sample()`, `cg.get_coverage()`, ...) — researched and confirmed that
covergroups aren't tracked as any `ParseRecordKind` today at all (no
`enterCovergroup_declaration` exists), so supporting this would need a new
`ParseRecordKind` and tree-walker listener, disproportionate to a
"dot-completion on built-ins" pass. Left as a follow-up.

See `src/lsp/sv_builtin_methods.h` for the full method tables (`QUEUE_METHODS`,
`ASSOC_ARRAY_METHODS`, `DYNAMIC_ARRAY_METHODS`, `FIXED_ARRAY_METHODS`,
`MAILBOX_METHODS`, `SEMAPHORE_METHODS`, `PROCESS_METHODS`, `STRING_METHODS`,
`EVENT_MEMBERS`, `RANDOMIZE_METHODS`) and `builtinMethodsFor()`'s single
dispatch point; `src/compiler/parse_record.h` for the five `$`-prefixed
detail-tag constants (`CONTAINER_QUEUE`/`CONTAINER_ASSOC`/
`CONTAINER_DYNAMIC_ARRAY`/`CONTAINER_FIXED_ARRAY`/`CONTAINER_STRING`/
`CONTAINER_EVENT`); `src/compiler/sv_tree_walker.cpp`'s
`enterData_declaration` for the per-declarator tagging (container dimension
wins over the bare-type tag, which wins over the ordinary class/interface
type name — e.g. `string s[$]` is tagged as a queue, not a string, since
the container's own methods are what matter for a queue-of-strings).
`randomize`-family methods are unioned onto a resolved object only when a
`Class`-kind DB row actually exists for its type name (gated separately
from the container/literal-name dispatch, in `completion.cpp`) — an
unresolved/bogus type keeps failing closed rather than surfacing
`randomize()` for a made-up name, and a class overriding `randomize` itself
keeps the real DB entry rather than duplicating it.

**Disclosed uncertainty, unchanged:** every method name/signature in the
tables above is reconstructed from training-time familiarity with IEEE
1800-2017, not verified against an LRM copy (this server has no access to
one) — same posture as this section's original text and §6.9's
`checker`-nesting caveat.

Tests: `tests/unit/compiler/test_sv_listener.cpp` (one tagging case per
built-in kind, plus the shared-declarator independence case `int a[$], b;`);
`tests/unit/lsp/test_sv_builtin_methods.cpp` (table sanity); new
`CompletionProvider` cases in `tests/unit/lsp/test_completion.cpp` (one
dot-completion case per kind, the randomize-union case, the
own-`randomize`-wins collision case, an unresolved-type fail-closed
regression); functional coverage in
`tests/integration/test_29_builtin_method_completion.sh` + fixture
`tests/integration/fixtures/builtin_method_completion.sv` (a representative
subset: queue, associative array, mailbox, process, plain class).

Original sketch (superseded by the above, kept for history):

**Status (original):** not started. Extends §6.10 (dot/member-access completion,
implemented 2026-09-01) — depends on it, doesn't replace any of it.

**Why this is needed:** §6.10's dot-completion only ever resolves an object
to a DB-declared `Class`/`Interface` scope via `findSymbolsInScope`. Two
whole categories of real-world dot-completion targets are still
unsupported: (1) SystemVerilog's built-in container types — queues
(`T q[$]`), associative arrays (`T aa[K]`), and the built-in
`mailbox`/`mailbox #(T)` class — none of which have a `Class`-kind
`ParseRecord` in the DB (queues/associative arrays aren't classes at all;
`mailbox`'s own member functions are specified by the LRM, never parsed
from any source file this server sees), so `foo.` on any of these returns
nothing today; and (2) every user-declared class implicitly gains a set of
built-in randomization methods (`randomize`, `pre_randomize`, ...) the LRM
grants automatically, which never appear as a `ParseRecord` since nothing
in user source declares them — `foo.` on an ordinary class instance today
only ever shows what the user explicitly wrote in the class body.

**Native method lists — researched from recollection of IEEE 1800-2017;
cross-check exact names/signatures/section numbers against an actual LRM
copy before shipping user-facing completion text, this server has no
access to the (copyrighted) spec to verify against directly:**

- **Queue methods** — §7.10.2 (queue-specific) plus §7.12 (array locator/
  ordering/reduction methods, which a queue also supports as a
  variable-size ordered collection):
  - `size()`
  - `insert(index, item)`
  - `delete([index])` — `delete()` with no argument empties the whole queue
  - `pop_front()`, `pop_back()`
  - `push_front(item)`, `push_back(item)`
  - Locator methods (§7.12.1, each also accepts an optional `with (expr)`
    clause): `find()`, `find_index()`, `find_first()`, `find_first_index()`,
    `find_last()`, `find_last_index()`, `min()`, `max()`, `unique()`,
    `unique_index()`
  - Ordering methods (§7.12.2): `reverse()`, `sort()`, `rsort()`,
    `shuffle()`
  - Reduction methods (§7.12.3): `sum()`, `product()`, `and()`, `or()`,
    `xor()`
- **Associative array methods** — §7.8.3, plus the §7.12.3 reduction
  methods only (**not** the locator/ordering ones — an associative array's
  index isn't linearly ordered unless the index type itself is, so
  `sort`/`min`/`max`/etc. don't carry over the way they do for queues; do
  not reuse the queue list wholesale):
  - `num()`
  - `delete([index])` — `delete()` with no argument empties the whole array
  - `exists(index)`
  - `first(ref index)`, `last(ref index)`, `next(ref index)`,
    `prev(ref index)`
  - `sum()`, `product()`, `and()`, `or()`, `xor()`
- **`mailbox`/`mailbox #(T)` methods** — §15.4 (`mailbox` is itself
  specified as a built-in parameterized class):
  - `new([bound])`
  - `put(message)` *(task)*, `try_put(message)` *(function, returns `int`)*
  - `get(ref message)` *(task)*, `try_get(ref message)` *(function, returns
    `int`)*
  - `peek(ref message)` *(task)*, `try_peek(ref message)` *(function,
    returns `int`)*
  - `num()`
- **Randomization-family methods, implicitly present on every class** —
  §18.6–§18.8:
  - `randomize()` — also usable as `randomize() with { constraints }`, a
    distinct grammar construct from a plain method call; this section only
    covers plain-call completion of the method name itself, not
    `with`-clause-aware completion (see open questions)
  - `pre_randomize()`, `post_randomize()` — user-overridable hooks, called
    automatically by `randomize()`
  - `srandom(seed)`
  - `get_randstate()`, `set_randstate(state)`
  - `rand_mode(on_off)`, `constraint_mode(on_off)`

**What is missing — detection & wiring:**
- **Recognizing a queue/associative-array-typed declaration.** Unlike
  §6.10's `userTypeName()` (which reads the *base* `data_type`), a
  queue/associative array is signaled by the *dimension* suffix on the
  specific declarator, not the base type — `int q[$]` is `data_type=int`,
  and the `[$]` lives on `variable_decl_assignment`'s own
  `variable_dimension()` list (`grammar/Sv.g4:1055-1064`;
  `Variable_dimensionContext` exposes `queue_dimension()`/
  `associative_dimension()`/`unsized_dimension()`/`unpacked_dimension()` as
  direct, individually-checkable accessors). So `int a[$], b;` must record
  `a` as a queue and `b` as a plain `int` even though they share one
  `data_type` — detection has to happen per-`vda` inside
  `enterData_declaration`'s existing loop (`src/compiler/sv_tree_walker.cpp`),
  not on the shared `data_type_or_implicit`.
- **Recognizing `mailbox`/`mailbox #(T)`.** No new grammar traversal
  needed — `userTypeName()` already extracts `"mailbox"` as plain text via
  its existing `class_type` alt (mailbox is parsed as an ordinary
  parameterized class-type reference); detection is just a literal-name
  check (`typeName == "mailbox"`) after the fact. `T` itself (the queued
  message type) isn't needed for method-name completion, only for
  hovering/typing the arguments, which is out of scope here.
- **A `ParseRecord::detail` tagging convention distinct from a real type
  name.** `findSymbolsInScope(scope)` only ever answers "what's declared
  with `scope == this class name" — there is no DB scope named "queue" or
  "mailbox" to look up. Proposed: reserve a `detail` value starting with
  `$` (e.g. `"$queue"`, `"$assoc_array"`, `"$mailbox"`) for these —
  SystemVerilog identifiers can never start with `$` (the LRM reserves
  that lexical class for system tasks/functions), so this can never
  collide with a real user type name extracted by `userTypeName()`. Plain
  `int`/`logic`/other built-in scalar types keep the existing
  empty-`detail` convention (no container, no member scope at all).
- **A static built-in-method table, entirely independent of
  `SymbolDatabase`.** `CompletionProvider`'s dot-completion branch
  (`src/lsp/completion.cpp`, added by §6.10) needs a new pre-check before
  calling `findSymbolsInScope`: if the resolved object's `detail` is one of
  the `$`-tagged container markers, build the candidate list from a new
  hand-maintained static table (e.g. `src/lsp/sv_builtin_methods.h`,
  listing the method-name/kind/detail triples above per container kind)
  instead of querying the DB at all, then fuzzy-score/sort exactly like any
  other candidate set (reuse `buildCompletionItems`).
  `CompletionItemKind::Method` (or `Function`) is the natural
  `completionKindFor`-equivalent mapping for these; `item.detail` can carry
  a short signature string (e.g. `"push_back(item)"`) since there's no real
  `ParseRecord` to source it from.
- **Randomize-family methods on ordinary classes.** Once the dot-completion
  branch resolves an object to a real DB `Class` scope (the existing §6.10
  path, unchanged), *always* union in the randomize-family method list
  above as synthetic candidates before scoring — every class gets them
  regardless of what it explicitly declares, so this is a flat addition at
  the call site, not per-class detection. Note the possible name collision
  this creates: nothing stops a user class from declaring its own method
  literally named `randomize` (the LRM allows overriding it) — if
  `findSymbolsInScope` already returned a real, DB-backed `randomize` for
  that class, prefer the real one and skip adding the synthetic candidate
  for that specific name (a simple name-collision check by candidate name,
  not full override semantics).

**Functional test:** declare a queue-typed (`int q[$];`), an
associative-array-typed (`int aa[string];`), and a `mailbox`-typed
(`mailbox #(int) mbx;`) variable, plus an ordinary class instance with no
explicitly-declared `randomize`; trigger completion at `q.`, `aa.`, `mbx.`,
and `obj.` (Emacs); verify each returns exactly its own built-in method set
(e.g. `push_back`/`pop_front` for the queue, `exists`/`num` for the
associative array, `put`/`get` for the mailbox, `randomize`/
`pre_randomize`/... for the class instance, alongside whatever it
explicitly declares) and nothing from an unrelated container kind.

**Unit tests:** `sv_tree_walker` detail-tagging for a queue-typed, an
associative-array-typed, and a plain (non-container) declarator sharing one
`data_type_or_implicit` (the `int a[$], b;` case above); `mailbox`/
`mailbox #(T)` still resolves via `userTypeName()`'s existing `class_type`
path; `CompletionProvider` end-to-end for each of the four `$`-tagged/class
cases above, including the `randomize`-vs-user-declared-`randomize`
collision case.

**Open questions, deliberately unresolved:**
- Whether to also cover dynamic arrays (`int a[]`, detected via
  `unsized_dimension()`) — the LRM gives them `size()`/`delete()`/`new[]`/
  the same §7.12 locator/ordering/reduction methods as queues, minus
  `push_front`/`push_back`/`pop_front`/`pop_back`/`insert`. Not explicitly
  requested; natural to add alongside queues in the same pass given the
  detection mechanism is identical, but left out of the method-list
  research above — enumerate before implementing if pursued.
- `randomize() with { constraints }` is a distinct grammar construct
  (`randomize_call`, not a plain method-call/argument-list) — this section
  only completes the bare `randomize()` method name; completion *inside* a
  `with` block's constraint braces is a different, harder problem (would
  need to resolve back to the class's own `rand`/`randc` member names) and
  is out of scope here.
- Whether `semaphore` (LRM §15.3, another built-in parameterized-class-like
  type: `new`/`put`/`get`/`try_get`) belongs in the same pass as `mailbox`
  — same detection mechanism (`userTypeName()` returning the literal name),
  not researched here, left for whoever picks this up.

---

### 6.14 Function-Call Return-Type Chained Dot-Completion (`func_ret_class().member`, multi-level)

**Status:** implemented 2026-09-02. Extends §6.10/§6.13 (both shipped
2026-09-02) and subsumes §6.10's own deliberately-deferred "chained access
(`foo.bar.baz`)" open question, generalized to include function/method
calls as a segment kind, exactly as originally sketched below.

`dotCompletionContext` (`src/lsp/symbol_utils.h/.cpp`) was generalized in
place — `DotCompletion{object, prefix}` became `DotCompletion{segments,
prefix}` where `segments` is a `vector<ChainSegment>` (`{name, isCall}`) —
rather than adding a parallel mechanism: a 1-segment chain reproduces
today's exact single-hop behavior, so this is a strict superset, not a
second code path. The paren-balance/string-literal-aware call-segment
walk was verified by hand-tracing both of this section's own test
examples (nested `a(b(c)).d` and quoted `foo("a.b").c`) during planning,
the same "don't trust reading the grammar/parser alone, verify by trace or
probe" discipline §6.13 established for the ANTLR grammar, applied here to
a hand-rolled parser instead.

Segment resolution (`src/lsp/completion.cpp`, `resolveFirstSegment`/
`resolveMemberSegment`/`resolveChain`) matches this section's original
design: segment 0 resolves against what's visible at the cursor (`this`/
`super` special-cased via a new `SymbolDatabase::enclosingClassNameAt`,
a call via `Function`-kind lookup, a bare identifier via `Signal`/
`Parameter` lookup — all reusing `findSymbolsVisibleAt`'s existing
precedence); every later segment resolves as a member of the previous
segment's resolved class via `findSymbolsInScope`. `super` reads the
enclosing class's own parent-class `detail` (via `findSymbolsByName` +
`pickBestSymbol`, the same cross-file disambiguation hover/definition
already use), not the class itself — proven by a dedicated test where the
child class overrides the very method being chained through.

**A simplification found while implementing, replacing this section's own
recommended approach:** the hand-maintained built-in-type-keyword list
below (option 1) turned out to be unnecessary. SV reserved words can never
be valid identifiers, so a `Function`'s raw, unfiltered return-type text
(`"void"`, `"int unsigned"`, ...) can *structurally never* collide with a
real class/scope name anywhere in the DB — every lookup on that raw text
already comes back empty on its own, with no false-positive risk, so
every hop just feeds whatever it resolved to straight into the next
lookup uniformly, whether it came from a `userTypeName()`-filtered
Signal/Parameter `detail` or a Function's raw `getText()` return type. No
keyword list, no separate single-identifier-token pre-check, no schema
change — removing an entire piece of this section's original design (and
a file that would otherwise need hand-maintaining and cross-checking
against the LRM, on top of §6.13's own already-disclosed uncertainty)
for free. This did surface one real landmine the keyword-list approach
would have sidestepped by accident: `""` is not "unknown type" in this
schema, it is the literal *top-level scope* value every top-level symbol
is stored under, so `findSymbolsInScope("")` returns the whole project's
top-level symbols rather than nothing — every hop (not just the first, as
§6.10 alone required) must explicitly guard against an empty resolved
type, now centralized in one place (`candidatesForResolvedType`).

The §6.13 candidate-building logic (`builtinMethodsFor` dispatch, else
`findSymbolsInScope` + the `Class`-gated `RANDOMIZE_METHODS` union) was
extracted into that one shared `candidatesForResolvedType(db, detail)`
function, called once after chain resolution regardless of chain length —
there is no longer a separate "single-hop" branch in `getCompletion`.
This is a behavior-preserving refactor: every pre-existing §6.10/§6.13
test passed unchanged after it.

Tests: `tests/unit/lsp/test_symbol_utils.cpp` (chain-parsing cases,
including the nested-call and string-literal-argument cases traced by
hand above); `tests/unit/db/test_symbol_database.cpp`
(`enclosingClassNameAt`, including nested-inside-a-method); new
`CompletionProvider` cases in `tests/unit/lsp/test_completion.cpp`
(2-level identifier chain, 3-level call chain, a broken link failing
closed, `this`/`super` including the override-vs-parent distinguishing
case, and a chain ending on a §6.13 built-in container member to prove
`candidatesForResolvedType` is genuinely shared); functional coverage in
`tests/integration/test_30_chained_dot_completion.sh` + fixture
`tests/integration/fixtures/chained_dot_completion.sv`.

Original sketch (superseded by the above except where noted, kept for history):

**Status (original):** not started. Extends §6.10 (dot/member-access completion) and,
once landed, subsumes §6.10's own deliberately-deferred "chained access
(`foo.bar.baz`)" open question — this section is where that gets resolved,
generalized to include function/method calls as a segment kind.

**Why this is needed:** §6.10 only resolves a single bare-identifier object
immediately before the last `.` (`foo.bar`); `foo.bar.baz` was explicitly
deferred, and a call result was never in scope at all
(`func_ret_class().member`, or a method call mid-chain,
`obj.get_child().greet`). Real verification code chains through factory
methods, builders, and accessor methods constantly — a completion feature
that only ever works one hop off a plain variable misses a large share of
where `foo.` completion is actually typed in practice.

**LRM vs. real-world simulator support (struct scoping note):** the LRM
allows selecting a member directly off a function call's result for
*structs* as well as classes (a function returning a `struct` type, then
`.field` chained straight off the call). Per direct experience, this isn't
actually implemented by the major commercial simulators — struct-returning
function calls don't support chained member access there even though the
LRM permits it. This section's design should keep that door open (the
segment-resolution mechanism below is generic over "does this type have a
member scope," not class-specific in principle) but the **scope of
implementation here is classes only**, matching real-world simulator
behavior rather than the letter of the LRM; add struct support later only
if that ever changes or a concrete need shows up, not preemptively.

**What is missing — chain parsing:**
- **Recovering a multi-segment chain, not just one identifier.** `foo.bar.baz`,
  `func_ret_class().member`, and `obj.get_child().greet` all need the text
  left of the cursor walked as a sequence of segments split on top-level
  `.`, where each segment is either a bare identifier or
  `identifier '(' ... ')'` — and the `(...)` itself must be walked with
  paren-balance tracking (an argument can itself contain nested calls,
  strings, or literal `.`s, e.g. `foo(bar.baz, "a.b").member`). This is a
  materially harder parse than §6.10's `dotCompletionContext` (a single
  identifier-chars-only left-walk); the closest prior art in this codebase
  is the preprocessor's existing paren/brace/bracket-balance-aware
  macro-argument splitting (`src/compiler/sv_preprocessor.cpp` — reuse the
  *technique*, not the code, since that operates on preprocessor tokens,
  not a raw document-text left-walk from a cursor position). Comments and
  string literals earlier on the same line need to be respected the same
  way `wordAtPosition`/`dotCompletionContext` already ignore them implicitly
  (they only ever look at the literal characters, no lexing) — worth an
  explicit test since a `)` or `.` inside a string argument must not
  confuse the paren-balance walk.
- **Segment-by-segment scope resolution, iterating left to right.** Segment
  0 resolves like today (§6.10's variable lookup) if it's a bare
  identifier, or via a **new** lookup if it's a call: find a `Function`
  visible at this position by name (`findSymbolsVisibleAt`, same
  scope-chain precedence already used for variable resolution) and resolve
  *its* return type instead of a variable's declared type. Each later
  segment resolves as a **member** of the previous segment's resolved class
  scope (`findSymbolsInScope(prevClass)`): a bare identifier segment looks
  up a `Signal`/`Parameter` member and reads *its* declared-type `detail`
  (already populated by §6.10); a called segment (`identifier(...)`) looks
  up a `Function` member and reads *its* return type. The final segment
  (whatever's after the last `.`, being typed right now) is the fuzzy-match
  prefix against the last resolved class scope's members — unchanged from
  §6.10 from that point on. A resolution failure at *any* segment (unknown
  name, non-class return type, wrong kind) aborts the whole chain and
  returns no completions, same "fail closed" posture as §6.10.
- **The `detail`-as-return-type ambiguity this surfaces.** Function's
  `detail` today stores the **raw** return-type text verbatim
  (`enterFunction_body_declaration`, `retType = fdt->getText()`) —
  deliberately unfiltered, unlike Signal/Parameter's §6.10 `userTypeName()`
  convention, because hover displays it as-is and a raw `"void"`/`"int
  unsigned"`/`"logic [7:0]"` is exactly the useful information a user wants
  to see there. Chain resolution instead needs to know "is this return type
  a class I can look members up in," which raw text alone doesn't answer
  cleanly (`"void"` and `"int"` are non-empty but not classes; a genuine
  bare class name looks textually identical to a genuine bare `typedef`
  name). Three ways through, in recommended order:
  1. **(Recommended)** At the resolution call site, re-check the already-
     stored raw `detail` against a small hand-maintained list of SV
     built-in data-type keywords (`void`, `logic`, `int`, `byte`, `bit`,
     `shortint`, `integer`, `longint`, `time`, `real`, `shortreal`,
     `realtime`, `string`, `chandle`, `event`, `signed`, `unsigned`, ...) —
     a bare single-token `detail` not in that list is treated as a
     candidate class name (verified for real by whether
     `findSymbolsInScope` actually returns anything); anything
     multi-token/bracketed (`"int unsigned"`, `"logic [7:0]"`) fails a
     single-identifier-token check trivially and is correctly never
     treated as a class. Small, stable, no schema change, and the list is
     a strict subset of whatever §6.9's full keyword list ends up being
     (share it from there if §6.9 lands first).
  2. Give `SvTreeWalker` a second, `userTypeName()`-style *filtered*
     extraction for function return types, stored in a **new**
     `ParseRecord`/schema field dedicated to "resolvable type scope,"
     decoupled from `detail`'s existing raw-text/display role. Cleaner
     separation of concerns, but a real schema/migration cost
     (`src/db/schema.h`, `SCHEMA_VERSION` bump, `SymbolRow`, every query
     that selects `detail` today) for a problem option 1 solves without one.
  3. Reuse `userTypeName()`'s filtered extraction *in place of* the current
     raw `getText()` for `detail` itself — rejected: would regress hover's
     current, useful display of a function's exact return type (including
     `void`/dimensions/qualifiers) for every function, not just
     class-returning ones. The same mistake §6.10 deliberately avoided for
     `Port`'s `detail`; don't repeat it here for `Function`.
- **`CompletionProvider` integration.** Generalize §6.10's dot-branch from
  "resolve one object, then look up its scope" into "resolve a chain of
  segments, threading the resolved class scope through each hop," reusing
  `findSymbolsInScope` and `buildCompletionItems` unchanged at the end.
- **`this`/`super` as segment 0.** In scope for this section (not deferred):
  `this.method().field` and `super.method().field` inside a class body need
  their own special case, since `this`/`super` aren't ordinary declared
  variables and the normal segment-0 identifier/call lookup won't find
  them. When segment 0's text is literally `this`, resolve directly to the
  enclosing class scope via `scopeAtPosition` (the same call §6.10's own
  `findSymbolsVisibleAt` already makes internally) instead of a
  `findSymbolsVisibleAt`/`Function`-return-type lookup — no DB query needed
  beyond that. `super` resolves the same way but one level up: look up the
  enclosing class's own `Class` `ParseRecord` and read *its* `detail`
  (already populated with the parent-class name — see `ParseRecord::detail`'s
  doc comment, "class parent" — by whatever emits `Class` records today),
  then use *that* as the starting scope instead of the enclosing class
  itself. Both are then just a normal segment-0 resolution result feeding
  into the same iterative member-resolution loop as any other chain — `this`/
  `super` only special-cases *how* segment 0's scope is found, nothing
  downstream of it.

**Functional test:** three-level chain, e.g.
`class Greeter; function void greet(); endfunction endclass`,
`class Factory; function Greeter get_child(); endfunction endclass`, a
free function `function Factory make_factory();`, then trigger completion
at `make_factory().get_child().gr` (Emacs) and verify `greet` is the only
candidate; also verify a broken link (e.g. a function returning `int`
mid-chain) yields no completions rather than falling back to scope-wide
completion. Also cover `this`/`super`: inside a method body, trigger
completion at `this.get_child().gr` and verify it resolves the same as the
free-function chain above; with `Factory` extending a `BaseFactory` that
itself declares `get_child`, trigger completion at `super.get_child().gr`
from inside a `Factory` method and verify it resolves through the parent
class, not `Factory`'s own (potentially overriding) `get_child`.

**Unit tests:** chain-parsing helper on 2-level (`foo.bar.b|`) and 3-level
(`a().b().c|`) inputs, including a call argument containing a literal `.`
or `)` inside a string (`foo("a.b").c|`) to prove the paren-balance walk
isn't confused by it; segment resolution for {bare identifier, call} ×
{first segment, later segment} — four combinations; `this`/`super` as
segment 0 resolving to the enclosing class / its parent class
respectively; the built-in-type-keyword-list check rejecting `void`/`int`-
returning intermediate calls; `CompletionProvider` end-to-end for the
3-level functional-test chain above, the `this`/`super` functional-test
cases, plus a broken-link negative case.

**Open questions, deliberately unresolved:**
- Struct support (see LRM-vs-simulator note above) — deliberately out of
  scope; the segment-resolution design isn't class-specific in principle
  (a struct's fields could in theory be looked up the same way if this
  codebase ever gains struct-member `ParseRecord`s of its own, which it
  doesn't today), so revisit only if that changes.
- Static/class-scoped calls (`Factory::make()`, using `::` rather than a
  preceding `.`) as segment 0 — a different call syntax than an ordinary
  function call or instance method call; not addressed here, left as a
  follow-up if it turns out to be common enough to matter.
- How deep a chain to support in practice — no hard limit is proposed;
  the design above is naturally recursive/iterative per segment, so depth
  isn't expected to need a cap, but this hasn't been stress-tested against
  a pathological input (e.g. a very long chain) for parse-time cost.

---

### 6.15 Queue/Associative-Array Element Access Completion (`list[a].member`, including multi-dimensional)

**Status:** implemented 2026-09-03, following the design below essentially
as sketched (option 1 — layered `detail` string, no schema change).
Extends §6.13 (built-in container method completion) and §6.14 (chained
dot-completion), both shipped 2026-09-02. Multi-dimensional access
(`arr[i][j].member`) was in scope from the start and is covered, including
the partial-indexing case (`arr[i].` on a fixed-array-of-queues correctly
lands on the queue's own methods).

**As implemented:** `containerDimensionTag()` (singular) became
`containerDimensionTags()` (plural, `src/compiler/sv_tree_walker.cpp`),
walking every `variable_dimension()` entry instead of stopping at the
first; `enterData_declaration` joins those tags with the element
type/tag (`userTypeName()`/`builtinBareTypeTag()`, whichever is non-empty)
into one `:`-delimited `ParseRecord::detail` string, outermost layer
first — exactly the `"$fixed_array:$queue:MyClass"` shape the design
sketched. `ChainSegment` (`src/lsp/symbol_utils.h`) gained an `indexDepth`
field (default 0); `dotCompletionContext` (`src/lsp/symbol_utils.cpp`)
detects a segment ending in `]` by bracket-balance-matching left with a
new `matchingOpenDelim` helper (a generalization of §6.14's
`matchingOpenParen` to an arbitrary open/close delimiter pair, now shared
by both), repeating for each further consecutive `]` to accumulate the
depth — `arr[i][j]` is one segment with `indexDepth=2`, not two segments,
matching the design. Resolution (`src/lsp/completion.cpp`) adds
`peelDimensionLayers(detail, depth)`: splits `detail` on `:`, counts the
*leading run* of recognized container-dimension tags (`isContainerDimensionTag`),
fails closed (`""`) if `depth` exceeds that count (over-indexing, or
indexing a non-container detail at all), otherwise returns the remaining
layers rejoined. `resolveFirstSegment`/`resolveMemberSegment` both pipe
their resolved row's `detail` through this before returning it —
`indexDepth=0` (every pre-§6.15 segment) is a no-op, so this is a strict
superset of §6.14's resolution exactly as intended.

**One addition beyond the original sketch, found while implementing:**
`candidatesForResolvedType`'s builtin-method dispatch (`builtinMethodsFor`)
now keys off a new `firstLayer(detail)` helper (the substring before the
first `:`) rather than the full `detail` string. This was required to keep
*unindexed* container access working at all once `detail` could carry
extra element-type layers — `"q."` on `MyClass q[$]` now has
`detail="$queue:MyClass"` (previously just `"$queue"`), so exact-string
dispatch would have silently broken every existing §6.13 test without
this. A useful side effect, not separately requested: this also makes
partial-indexing "land on a container, not yet the element" (e.g.
`arr[i].` on a fixed-array-of-queues) correctly offer that container's own
methods via the same mechanism, and (untested but falls out for free from
the same general mechanism) a queue of `string`/`event`/`mailbox`-family
elements now also offers *those* types' own methods one level of
indexing in, not just class elements.

**Confirmed via both layers of testing**, per this project's working
rule: `tests/unit/compiler/test_sv_listener.cpp` (layered-detail
construction, multi-dim and single-dim, class/string/int elements),
`tests/unit/lsp/test_symbol_utils.cpp` (indexed-segment parsing incl. a
`.` inside a string-literal index key, mixed indexed/non-indexed chains,
unmatched-bracket/no-identifier-before-bracket fail-closed cases), and
`tests/unit/lsp/test_completion.cpp` (full resolution incl. partial vs.
full multi-dimensional indexing, over-indexing, indexed access deep in a
longer chain) at the unit level; `tests/integration/test_31_queue_element_completion.sh`
+ `fixtures/queue_element_completion.sv` at the real JSON-RPC/Emacs level.
Unit suite: 1414 assertions / 500 cases, all green (debug). Emacs
integration suite: 186/186, no regressions.

**Why this is needed:** §6.13 gave queues/associative/dynamic/fixed-size
arrays their own container-level method completion (`list.` →
`push_back`/`exists`/...), but indexing into one to reach a specific
*element* and completing on that element doesn't work — `MyClass q[$];`
declares a queue of class-typed objects, but `q[0].` offers nothing today,
because `containerDimensionTag()` (`src/compiler/sv_tree_walker.cpp`)
looks at a declarator's dimensions only far enough to find the *first*
one and returns a single tag — it discards both the element type `T` and
any further nested dimensions (`int arr[4][$]` — an array of queues —
records only `$fixed_array`, silently losing the `[$]` entirely).

**What is missing:**
- **Tracking the *full, ordered* dimension list plus the base type, not
  just one tag.** `ParseRecord::detail` currently holds exactly one
  payload per kind (§6.10's `userTypeName()` class name, §6.13's `$`-tag,
  or a Function's raw return type) — a multi-dimensional declarator like
  `MyClass arr[4][$]` needs *all three* facts at once: outermost shape is
  a fixed array, of queues, of `MyClass`. Two ways through, same tradeoff
  §6.14 already worked through for its own not-taken schema-change option:
  1. **(Likely simplest)** Encode the whole layered shape in `detail` as
     an ordered, delimited list, outermost first, ending in the base
     type/tag — e.g. `"$fixed_array:$queue:MyClass"` for the example
     above, or just `"$queue:MyClass"` for a plain `MyClass q[$]`. No
     schema change; `":"` is a safe delimiter since every layer is either
     a fixed `$`-tag or a bare identifier (`userTypeName()` already never
     produces a qualified/`::`-containing name — the same
     already-accepted simplification, not a new one).
  2. A dedicated new `ParseRecord`/schema field for the layered shape,
     decoupled from `detail`'s tag role — cleaner separation, real
     schema/migration cost (`SCHEMA_VERSION` bump, `SymbolRow`, every
     query selecting `detail`).
  `containerDimensionTag()` becomes `containerDimensionTags()` (plural):
  walk *every* entry in `vda->variable_dimension()`, not just the first,
  building the ordered list.
- **A third chain-segment kind, with a depth.** `dotCompletionContext`'s
  `ChainSegment{name, isCall}` (`src/lsp/symbol_utils.h`) only
  distinguishes a bare identifier from a call (`identifier(...)`);
  indexed access needs a third shape carrying *how many* consecutive
  bracket groups followed the identifier (`arr[i][j]` → depth 2, not two
  separate segments — there's no `.` between the brackets). Parsing walks
  right to left same as today: after finding `]`, bracket-balance-match
  back to `[` (extending §6.14's `matchingOpenParen` technique to `[`/`]`
  instead of `(`/`)`), then check whether the character immediately before
  *that* `[` is another `]` — if so, repeat and increment the depth,
  until hitting the identifier itself. Each index expression (`i`, `j`,
  ...) is never resolved or type-checked, only its presence and count
  matter — same "arguments are opaque" posture §6.14 already established
  for call segments.
- **Resolution: peel N layers, don't require a full resolve.** When a
  segment carries an index depth, resolve the identifier/member exactly
  as before to get its full layered `detail` string, then strip exactly
  `depth` layers off the *front* of it (splitting on `:`). This naturally,
  elegantly handles under-indexing a multi-dimensional container without
  any special-casing: `arr[i].` on `MyClass arr[4][$]` (fixed array of
  queues) peels only the outer `$fixed_array` layer, landing on `$queue`
  — correctly offering the *queue's own methods* (`push_back`, ...),
  since `arr[i]` really is a queue, not yet a `MyClass`. `arr[i][j].`
  peels both layers, landing on `MyClass`, offering its real members.
  Fails closed exactly as every other §6.14 hop does if `depth` exceeds
  the number of layers available, or the layer landed on is a built-in
  type with nothing to offer (e.g. `int q[$]; q[0].` still correctly
  yields nothing). This slots into §6.14's existing
  `resolveFirstSegment`/`resolveMemberSegment` iteration as a third case,
  not a new mechanism — `candidatesForResolvedType` already handles both
  a landed-on container tag and a landed-on class uniformly, so no change
  needed there.
- **Covers fixed-size and dynamic arrays too**, for the same reason §6.13
  covered them alongside queues/associative arrays — same underlying
  per-declarator dimension detection, same element-type-tracking gap.

**Explicitly still out of scope:** associative-array key-type validation
(any index expression is accepted, never checked against the array's
declared index type); indexing directly off a *call's* result
(`get_matrix()[i][j].member`) — a natural further generalization (the
depth-carrying segment kind would need to attach to a call segment too,
not just a bare identifier) but a distinct extension from "multi-
dimensional array/queue," not requested here, left for a follow-up;
struct-typed elements (same **classes only** restriction §6.14 already
established, for the same real-world-simulator-behavior reason).

**Functional/unit tests (sketch):** a queue and an associative array of a
class type, each with a known member, exercising single-dimension
`q[0].`/`aa[k].`; a genuinely multi-dimensional declarator (`MyClass
arr[4][$]` or similar) exercising both *partial* indexing (`arr[i].` →
queue methods) and *full* indexing (`arr[i][j].` → the class's members) —
this partial-vs-full distinction is the crux of the design and needs
direct coverage, not just the fully-indexed case; a built-in-typed
element (`int q[$]; q[0].`) still yields no completions (regression
guard, same fail-closed posture); a plain container method access
(`q.`, no index at all) is unaffected by this section's own changes.

---

### 6.16 Function/Task Prototype Recording (pure virtual, extern, interface-class methods, DPI import)

**Status:** implemented 2026-09-03, following a real user bug report.

**Why this was needed:** a user reported that `all_queue[i].get_policy`
offered no completions, where `all_queue` was a queue of `policy_base` and
`get_policy` was declared `pure virtual function policy_base
get_policy(uvm_object par);`. Investigation (direct JSON-RPC probes
against the real binary, both on the user's real files and on minimal
from-scratch repros — this project's own established "verify empirically,
don't just read the grammar" discipline, see §6.13) found that
`src/compiler/sv_tree_walker.cpp` never recorded a symbol for *any*
function/task declaration without a body. Only
`enterFunction_body_declaration`/`enterTask_body_declaration` existed,
both requiring `function_data_type_or_implicit ... 'endfunction'`/`...
'endtask'` — the grammar's separate `function_prototype`/`task_prototype`
rules (no body, terminated by `;`) had no listener at all. This silently
broke hover/definition/completion/references for any `pure virtual`
method, `extern`-declared method, or interface-class method (interface
classes are *always* prototype-only) — a common pattern in UVM-style
verification code (17 files in a real UVM checkout use `pure virtual
function`/`task`).

A second, related bug was found while narrowing the repro:
`interface_class_declaration` (`grammar/Sv.g4`, `// ROOT node` comment)
was defined but never referenced from any reachable parent rule —
completely dead grammar. Confirmed against the user's own real project
file (`interface class policy_api; ... endclass;` inside a package):
produced spurious "extraneous input 'interface'..." parse errors. ANTLR's
error recovery discarded the unexpected `interface` token and happened to
reparse the remainder as an ordinary `class_declaration`, which is why it
silently "mostly worked" (misclassified, alongside false-positive
diagnostics) rather than failing loudly.

**What was implemented:**
- `grammar/Sv.g4`: added `| interface_class_declaration` to
  `package_or_generate_item_declaration` — the reported failure shape (an
  interface class declared inside a `package`, matching LRM Annex A.2.1.3
  and the user's own file). Deliberately not wired into
  `module_or_generate_item`/`anonymous_program_item`/top-level
  `description` — not the reported failure shape, and expanding reach
  without a concrete failing case risks unintended ambiguity for no
  demonstrated benefit.
- `src/compiler/sv_tree_walker.cpp`: one new listener pair,
  `enterFunction_prototype`/`exitFunction_prototype` and
  `enterTask_prototype`/`exitTask_prototype`, modeled directly on the
  existing body-form listeners. **Covers pure-virtual, `extern`,
  interface-class-method, and DPI-import shapes uniformly, with no
  per-context dispatch** — ANTLR generates one listener callback per
  *grammar rule*, firing regardless of which parent alternative reached
  it, and all four shapes reduce to the same `function_prototype`/
  `task_prototype` rules (confirmed via the generated `SvParser.h`'s exact
  accessor shapes — `function_identifier()`/`data_type_or_void()`/
  `tf_port_list()` — before writing any listener code, not assumed).
  Mirrors §6.14's own found simplification: reuse what the grammar's
  structure already gives you rather than dispatching per parent context.
  A DPI-imported function picking up a symbol too is a harmless,
  arguably-correct bonus, not scope creep.
- `src/compiler/sv_tree_walker.cpp`: `enterInterface_class_declaration`/
  `exitInterface_class_declaration`, modeled directly on
  `enterClass_declaration`/`exitClass_declaration`, reusing
  `ParseRecordKind::Class` — no new enum value, no schema change, no
  dispatch changes anywhere else (`symbol_utils.cpp`'s
  `symbolKindFor`/`completionKindFor`, `pickBestSymbol`'s
  `isDeclarationLikeKind`, and every dot-completion resolution path
  already treat `Class` uniformly). An interface class can `extends`
  multiple other interface classes; only the *first* listed parent is
  recorded in `detail` (and thus reachable via `super.`), matching the
  single-inheritance assumption `super.` resolution already makes for
  ordinary classes project-wide — a disclosed, tested limitation, not an
  oversight.

**The one non-obvious pitfall, found by reading `pushId()` closely (not by
inspection alone):** `pushId` unconditionally pushes a new scope frame for
`ParseRecordKind::Function`/`Task`, on the premise a body will eventually
pop it via the existing body-form exit listeners. A prototype has no body
— without a matching `exitFunction_prototype`/`exitTask_prototype` popping
that frame immediately, every scope pushed for a pure-virtual/extern/
interface-class method would leak forever, silently corrupting scope
attribution for every symbol declared afterward in the file (structurally
the *same* corruption symptom the user's own unrelated `` `import ``-typo
bug independently demonstrated is possible here). No `backpatchEndLine`
call is needed in the new exit listeners (unlike the body-form exits): a
leaf/no-body record correctly keeps `endLine == 0`, already
`ParseRecord::endLine`'s convention for Port/Signal/Parameter/Macro. A
dedicated regression test (a pure-virtual method followed by an ordinary
declaration, asserting the second one's `scope`/`parent` didn't leak)
guards this specifically — it would have caught the leak before shipping.

**No LSP-layer code changed at all:** because both new record kinds reuse
existing `ParseRecordKind::Function`/`Task`/`Class`, every consumer
(`hover.cpp`, `definition.cpp`, `document_symbols.cpp`, `completion.cpp`
including every §6.10–§6.15 dot-completion path) needed zero changes —
purely additive in the compiler front-end.

**Verification:** unit tests (`tests/unit/compiler/test_sv_listener.cpp`)
cover pure-virtual function/task recording, `extern` prototypes, the
scope-leak regression, a full interface-class declaration (zero
diagnostics), multiple interface inheritance's first-parent-only
`detail`, a class extending an unresolved external base (`uvm_object`,
modeling the real bug shape), and DPI import; one confirmatory test in
`tests/unit/lsp/test_completion.cpp` proves the completion pipeline needs
no changes for an `endLine == 0` `Function` row. Functional test
`tests/integration/test_33_prototype_methods.sh` +
`fixtures/prototype_methods.sv` cover the same shapes end-to-end (zero
diagnostics, indexed dot-completion onto a pure-virtual method, hover on a
prototype's own declaration). Also re-verified directly against the
user's real, motivating project files: both previously-invisible methods
(`get_policy`, `check_parent_type` on `policy_base`; all three methods on
the real `policy_api` interface class) now show up correctly, with zero
diagnostics.

**Explicitly still out of scope:** `class_constructor_prototype` (`extern
function new(...)`, a distinct grammar rule from `function_prototype`) —
constructors aren't recorded as symbols at all today, a separate,
pre-existing gap unrelated to this fix, not attempted here. A **real,
separate bug found in the same investigation, deliberately not fixed
here** — dot-completion can never resolve into a class declared inside a
package at all (`findSymbolsInScope`'s exact-match `scope` lookup can
never match `userTypeName()`'s deliberately-unqualified `detail`) — see
§6.17 below.

### 6.17 Dot-Completion Into a Package-Nested Class's Members

**Status:** implemented 2026-09-03, same day it was found while building
§6.16's functional test. Chose option (b) from this section's own
original sketch (a qualified-lookup fallback at the completion-resolution
call sites) over (a) (making `detail` itself carry a qualified name
everywhere) — narrower, and doesn't touch what every other `detail`
consumer (hover formatting included) already assumes it means.

**Why this was needed:** `findSymbolsInScope(scope)`
(`src/db/symbol_database.cpp`) does an exact `s.scope = ?` match against
the fully-qualified scope chain (e.g. `"policy_pkg::PolicyImpl"` for a
class declared inside a package). But a class-typed `Signal`/`Parameter`'s
own `detail` — what dot-completion resolution feeds into
`findSymbolsInScope` — comes from `userTypeName()`
(`src/compiler/sv_tree_walker.cpp`), which by design "already never
produces a qualified/`::`-containing name" (a simplification going back to
§6.10, previously harmless). For any class declared inside a `package`,
that bare, unqualified `detail` could therefore never match the member
rows' fully-qualified `scope`, so resolution always fell through to
"not a real class" — a class's real members were silently invisible to
`.` completion, offering only the synthetic `randomize`-family methods at
best. Confirmed directly on a real project file before fixing: a class
extending `uvm_object`, declared inside a package, with its own
pure-virtual method, offered only `get_randstate` via dot-completion,
never the real method. Every dot-completion fixture in this repo happened
to declare its classes at top level (bare name and scope chain trivially
coincide there), which is why this went uncaught despite essentially
every real UVM/verification class living inside a package.

**As implemented:** one new helper, `qualifiedClassScope(db, className,
curPath)` (`src/lsp/completion.cpp`), resolves a bare class name to the
fully-qualified scope chain its members are actually stored under: finds
the class's own DB row by name (`findSymbolsByName`, filtered to
`kind == "Class"`), disambiguates with `pickBestSymbol` — the exact same
same-file-then-first-row logic hover/definition/`super.` resolution
already use — then returns `row.scope.empty() ? row.name : row.scope +
"::" + row.name`. For a top-level class this reproduces the bare name
unchanged (`scope` is `""`), so every pre-existing test kept passing with
zero fixture changes. Called at both places that previously fed an
unqualified `detail`/`prevClass` straight into `findSymbolsInScope`:
`candidatesForResolvedType` (the terminal hop of a chain) and
`resolveMemberSegment` (every *intermediate* hop) — both needed the fix
independently, since a package-nested class can be reached either way
(`obj.child.greet` hits `resolveMemberSegment` for `child` before ever
reaching the terminal `greet` lookup). `resolveChain`/`getCompletion` were
updated only to thread the current file path (`curPath`) through to both
call sites — no behavioral change of their own. `resolveFirstSegment`'s
`this`/`super` branches needed no change at all: they already return a
bare class name (`enclosingClassNameAt`'s own query is `SELECT s.name`,
never qualified), so whatever they hand back flows into one of the two
now-fixed call sites like any other segment, fixing `this.`/`super.` on a
package-nested class for free.

**A real simplification fell out of the fix, not just the fix itself:**
`candidatesForResolvedType` used to run a *second*, independent
`findSymbolsByName(detail)` scan purely to gate whether `detail` named a
real `Class` (for the randomize-family union). `qualifiedClassScope`
returning non-empty already proves exactly that, so that separate scan
was deleted — the randomize union now runs unconditionally once past the
`qualified.empty()` guard.

Container/type tags (`$queue`, `$queue:MyClass`, mailbox/semaphore/
process/string/event literal names, ...) and a Function's raw built-in
return-type text (`"void"`, ...) are unaffected at both fixed call sites:
`qualifiedClassScope` calls `findSymbolsByName` on the literal text, which
can never match a real symbol name for any of these (SV identifiers can't
start with `$` or contain `:`; reserved words can never be identifiers —
the same non-collision reasoning §6.14 already established), so it
correctly returns `""` and preserves the exact same fail-closed behavior
they already had — confirmed by every existing §6.13/§6.15 test
continuing to pass unmodified, not just by reasoning about it.

**Verification:** 5 new unit tests
(`tests/unit/lsp/test_completion.cpp`) — the core single-hop regression,
an intermediate-hop regression (`obj.child.greet` with `child`'s class
package-nested, proving `resolveMemberSegment`'s own fix independently of
`candidatesForResolvedType`'s), `this.` through a package-nested enclosing
class, a top-level-class backward-compatibility guard, and an
intermediate hop resolving to a genuinely bogus type still failing closed
(exercising `resolveMemberSegment`'s new guard specifically, which the
pre-existing single-hop-only fail-closed test never touched). Functional
test `tests/integration/test_34_package_scoped_dot_completion.sh` +
`fixtures/package_scoped_dot_completion.sv` re-creates the real
motivating shape end-to-end. Also re-verified directly against the user's
real, original bug report (`all_queue[i].get_policy`,
`/home/martin/src/policy/policy_mixin.sv`): now completes to `get_policy`
correctly — combined with §6.16, this fixes the user's *exact* original
repro completely, even before they've fixed the unrelated `` `import ``
typo still present in that file (its parse-error cascade turned out not
to disrupt `all_queue`'s own scope tracking after all).

---

### 6.18 Recompile on Save (`textDocument/didSave`)

**Status:** implemented 2026-09-12, following this section's own sketch exactly.

**Why this is needed:** `registerHandlers()` (`src/lsp/server.cpp:62-...`) wires
`didOpen`/`didChange`/`didClose` but has no `TextDocument_DidSave` handler at
all -- the server advertises `save = true` in its `textDocumentSync`
capability (`src/lsp/server_state.cpp`, part of the `handleInitialize`
response) but silently drops every `didSave` notification a client sends as a
result, since no handler is registered for it. Today, freshness relies
entirely on §6.8's debounced `didChange` compile (a 300ms quiet period after
the last edit). In the common case this already leaves the file compiled
*before* the user saves, so this is not fixing a correctness bug — but two
real gaps exist: (1) a save that follows closely on the heels of an edit (e.g.
paste-then-immediately-save, or an editor/keybinding that saves on every
buffer-focus-loss) can land inside the still-pending 300ms window, so the
diagnostics visible immediately after save briefly reflect the *pre*-edit
state; (2) `didSave` is the natural, infrequent trigger point for eventually
recompiling *dependent* files once §6.4 (Cross-File Invalidation) lands —
propagating on every debounced keystroke would be wasteful and fights §6.8's
own "wait for typing to pause" intent, whereas "recompile dependents when the
file is actually saved" matches how every mainstream language server (clangd,
rust-analyzer) scopes that propagation.

**Implemented as:**
- A new `lsp::notifications::TextDocument_DidSave` handler in
  `registerHandlers()` (`src/lsp/server.cpp`), placed just ahead of the
  existing `didClose` handler: cancels any pending debounce entry for that
  URI (`m_debouncer.cancel(uri.toString())`, the same call `didClose` already
  makes) so a stale, already-superseded timer can't fire a redundant publish
  right after, then calls `compileAndPublish(uri)` synchronously/immediately
  — giving an unconditional fresh compile at the moment of save regardless of
  where in the debounce window it lands. Exactly as sketched: no
  `CompilationController`/DB changes needed, since this only changes *when*
  `compileAndPublish` runs, not what it does. `DidSaveTextDocumentParams`'s
  optional `text` field is unused — the server never requested
  `includeText` (`server_state.cpp`'s `save = true` is the plain-boolean
  form), and `compileAndPublish` already reads the current text from
  `m_store` (kept fresh by the preceding `didChange`), matching every other
  call site.

**Unit tests (implemented):** extended `tests/unit/lsp/test_server_debounce.cpp`
with a new case and a `TestClient::didSave`/`hasPendingMessage` helper pair:
schedules a `didChange` (debounced, not yet fired) introducing an error,
sends `didSave` immediately, asserts the diagnostics publish reflects the
latest (post-edit) text and arrives in well under the ~300ms debounce delay
(`elapsed < 250ms`), then polls (via `poll()` on the pipe fd, non-blocking)
past the *original* debounce deadline and asserts no second, stale publish
follows — proving `didSave` actually cancelled the timer, not just raced it.

**Functional test (implemented):** `tests/integration/test_36_recompile_on_save.sh`
— two cases against a scratch temp file (not a tracked fixture, since this
test actually calls `save-buffer`; the temp file also sits outside
`SVLSP_ROOT`, so it gets its own isolated single-file workspace rather than
sharing the rest of the suite's `SVLSP_ROOT`-rooted one): (1) insert a bad
token and save-buffer immediately, poll diagnostics for up to 250ms
(strictly under the 300ms debounce) and confirm they appear; (2) the
reverse — fix the error and save again, confirming diagnostics clear
promptly too.

**A client-side timing subtlety found writing this test:** `lsp-idle-delay`
(the suite's init file leaves it at lsp-mode's own default, 0.5s) governs
how long lsp-mode itself waits for typing to pause before it even *sends*
a buffered `didChange` — longer than the server's own 300ms debounce, so
"insert then save immediately" against the default never got `didChange`
onto the wire before the 250ms poll window closed, regardless of whether
the server-side fix worked. Lowering it (`(setq lsp-idle-delay 0.01)`)
*before* `svlsp-test/open-file` establishes the buffer's connection is
required — lsp-mode captures the delay when it creates its idle timer at
connect time, so setting it afterward on an already-connected buffer is a
no-op. Confirmed real end-to-end latency for the fixed didSave path is
~200-220ms once this is corrected. Restored unconditionally after each case
since it's a global defcustom, not buffer-local.

**Open question, deliberately unresolved:** whether `didSave` should also
force a *bypass* of the file's own hash-cache check in
`CompilationController::compile` (today, saving with no net text change since
the last compile is already a hash-cache no-op, which is correct and should
stay that way) — no known reason to change this, noted only so a future
implementer doesn't "fix" it into an unconditional recompile by accident.
Recompiling *dependent* files on save (gap #2 above) is intentionally left to
§6.4's own design once that section is planned in file-level detail; this
section only adds the `didSave` hook and the file's own immediate recompile.

---

### 6.19 Pre-Built Library Database (attach-and-query, no physical merge)

**Status:** design drafted 2026-09-04, per explicit user direction. Fleshes
out §6.5's own "pre-built/shared DBs for rarely-changing library code" open
question into a concrete design, choosing the **attach-and-query** shape
(§6.5's own "Recommended default," modeled on clangd's per-shard
`MergedIndex`) over a true physical merge with moniker-style keys
(LSIF/SCIP) — the true-merge shape is explicitly out of scope for this pass.
**All three pieces implemented 2026-09-04**: the standalone `--build-db`
CLI mode; referencing an already-built library DB directly (`libraryDbs`);
and lazy build-and-cache from a library's own source config
(`libraryDbSources`). This section's own true-merge alternative remains
explicitly out of scope throughout.

**Why this is needed:** unchanged from §6.5's own rationale — a large
fraction of a real verification project's files (per `handoff.md`'s
UVM-corpus work, ~140 files) is third-party/internal library code (UVM,
VIP) that changes rarely but gets fully recompiled from scratch by every
project that includes it, and again on every server restart, since the live
project DB is `:memory:` (§6.5's DB-persistence open question, directly
above this one, is about that same file staying warm across restarts for
*one* project — this section is about *sharing* one already-compiled result
across many projects/restarts).

**Three new pieces, in dependency order:**

1. **A standalone "build a library DB" mode on the `svlsp` binary — implemented
   2026-09-04, essentially as designed.** `svlsp --build-db <config-path>
   --output <db-path>` produces a library DB ahead of time, independent of
   any editor session. `<config-path>` is either a `.svlsp.json` manifest or
   a `.f`/`.svlsp.f` filelist, dispatched by extension
   (`configPath.ends_with(".json")` — the same rule `ProjectRegistry`
   already uses, just inlined via C++20's `std::string::ends_with` rather
   than duplicating `ProjectRegistry`'s own private `endsWith` helper).

   The actual compile logic was factored into a new
   `LibraryDbBuilder::build(configPath, outputPath, progressLog)`
   (`src/lsp/library_db_builder.h/.cpp`) rather than living in `main.cpp`
   directly — `main.cpp` isn't part of any linkable library, so keeping the
   logic there would leave it unit-untestable, violating this project's own
   "every function has a unit test" working rule. `LibraryDbBuilder` opens a
   `Database` against `outputPath` (a real file — the constructor already
   supported this, `src/db/database.cpp:11`; nothing new at the `Database`
   layer), calls the existing `ProjectCompiler::loadProject(config,
   controller, sdb)`, and returns a `Result{ok, fileCount,
   diagnosticCount, error}` — `diagnosticCount` via one ad hoc `SELECT
   COUNT(*) FROM diagnostics` through `Database::prepare` (already public;
   no new `SymbolDatabase` query method needed for a single CLI-only
   summary count). `main.cpp`'s `buildDb()` is now a thin wrapper: call
   `LibraryDbBuilder::build`, print the one-line summary or error to
   stderr, and exit — never entering the `initialize`/stdio message loop.
   Mutually exclusive with normal server mode on the same invocation
   (`--build-db` requires `--output`; `--output` alone is silently ignored
   and the server starts normally). No `LanguageServer`/`ServerState`
   changes needed. Verified directly against the real
   `multifile_project` integration fixture (`-y`-resolved library file
   included in the compiled count) and a throwaway `.svlsp.json` manifest,
   in addition to the unit tests below.

   Note this deliberately doesn't yet build a *whole* CI-friendly wrapper
   (progress bars, `--force`, `--check-stale`, etc.) — those belong to the
   open question at the end of this section, once pieces 2/3 below give
   them something to act on.

2. **Referencing an already-built library DB directly — implemented
   2026-09-04, essentially as designed** — the "the DB already exists, just
   use it" case, in both project-config formats:
   - `ProjectConfig` (`src/compiler/project_config.h`) gained
     `std::vector<std::string> libraryDbs;` alongside the existing
     `libraryDirs`/`libraryFiles`.
   - `.svlsp.json`: a new `"libraryDbs": ["/path/to/uvm-1.2.db", ...]` array
     key (`ProjectManifestParser`), resolved against the manifest's own
     directory the same way `includeDirs`/`libraryDirs` already are.
   - `.f`: a new switch, `-svlsp_library_db <path>` (chainable, one path per
     occurrence, mirroring `-v`) — **deliberately not spelled `+libdb+`**
     despite matching `+libext+`'s naming convention, since `.f` is
     nominally a real VCS/Questa/Xcelium-portable format and an unprefixed
     `+switch+` risks silently colliding with a real vendor switch of the
     same spelling introduced later. `FilelistParser` already hard-errors on
     any switch it doesn't recognize, so this was purely additive.
   - `SymbolDatabase::attachLibraryDbs(paths)` (`src/db/symbol_database.h/.cpp`)
     does the actual `ATTACH DATABASE ? AS lib<N>` (bound parameter for the
     path — the alias itself can't be parameterized, but it's
     `svlsp`-generated from an array index, never user input, so that's not
     a concern) for each not-already-attached path (a path already attached
     — e.g. a second discovered project sharing the same library — is
     silently skipped, not re-attached under a second alias, which would
     otherwise double-count its rows in every query below). Called from
     `ProjectCompiler::loadProject` (once per project load, before compiling
     any files), so both the live server (via `ProjectRegistry`) and
     `--build-db` (piece 1, which can itself depend on other prebuilt DBs
     while building a new one) get this for free.
   - Four `SymbolDatabase` queries (§5.3) were extended to `UNION ALL`
     across every attached schema — this was exactly the integration work
     §6.5's own prior-art note flagged as "the still-open, no-prior-art
     part": `findSymbolsByName`, `findSymbolsByNamePrefix`, and
     `findSymbolsInScope` now share one new private helper,
     `queryAcrossAttachedDbs(cond, bindValue)`, that runs the same
     single-`?`-placeholder `WHERE` clause against the main schema plus
     `lib0`, `lib1`, ... (schema-qualified `FROM lib0.symbols s JOIN
     lib0.files f ...`), with each caller re-sorting the combined result in
     C++ afterward to reproduce its original `ORDER BY` exactly —
     `findSymbolsVisibleAt`'s existing "SQLite doesn't allow expressions in
     `ORDER BY` after `UNION ALL`; sort in C++" precedent generalized to
     every query here, not just that one. `findSymbolsVisibleAt` itself
     needed its own change (not the shared helper, since its shape has
     multiple *different* `WHERE` clauses per part): its Part 2 (cross-file
     top-level + wildcard-imported-package scopes) and Part 3 (specific
     imports) arms are now generated once per schema (main first, then each
     attached library), while Part 1 (the local scope chain at the cursor's
     own position) stays main-schema-only — a cursor is always inside a
     project's own edited file, never a read-only attached library file, so
     extending Part 1 would add SQL with no possible matches.
     `SQLITE_MAX_ATTACHED`'s default 10-per-connection limit (already noted
     in §6.5) bounds how many distinct `libraryDbs` paths can be attached
     across the whole server session (not just one project — see the
     disclosed limitation below on this being session-wide).

   **Disclosed limitations, not oversights (documented on
   `attachLibraryDbs` itself):** `scopeAtPosition`/`scopeKindAtPosition`/
   `enclosingClassNameAt` (all keyed on a specific `(path, line)`) were
   deliberately left main-schema-only, for the same "cursor is never inside
   a read-only library file" reason as `findSymbolsVisibleAt`'s Part 1.
   `unresolvedInstantiatedTypeNames`/`instantiationsOfType` (drives
   `LibraryResolver`'s `-y`/`-v` module/interface instantiation resolution)
   were **not** extended to search attached DBs — library content reused
   this way is expected to be `import`'d (packages/classes), not
   *instantiated* (design-unit modules/interfaces), matching the plan's own
   motivating UVM/verification-IP use case; a module defined only in an
   attached DB would still be reported unresolved today. `export pkg::*`
   re-export-chain traversal (`collectExportedImports`/`fileIdForPackage`,
   used inside `findSymbolsVisibleAt`) also only ever looks in the main
   schema, so a package declared *inside* an attached DB re-exporting
   another package's contents isn't followed (the attached package's own
   direct top-level/wildcard-imported contents are still fully visible —
   only the *re-export chain starting from inside the attached DB itself*
   isn't). `symbolsForFile`/`diagnosticsForFile` (keyed by exact file path,
   backing `documentSymbol`/diagnostics) are also main-schema-only, so
   opening a library file directly (e.g. by following a definition link
   into one) won't show its own outline/diagnostics — a materially
   different, larger piece of work than the four completion/hover-facing
   queries this pass targeted, deferred.

   **A pre-existing architectural characteristic this inherits, not a new
   one this introduces:** `SymbolDatabase`/`Database` is one connection
   shared across the server's *entire* session (already true before this
   section — e.g. `findSymbolsByName` already searches every compiled
   file's symbols regardless of which discovered project loaded it, and the
   Emacs test harness's own documented caveat about one shared, growing DB
   across every test file already describes exactly this). Attached library
   DBs are visible the same way: once any project in the session attaches
   one, its symbols are visible to every file/project in that same session,
   not scoped to the specific project that requested it. Consistent with
   the existing architecture, not a regression.

   **Verification:** `tests/unit/compiler/test_filelist_parser.cpp` and
   `tests/unit/lsp/test_project_manifest_parser.cpp` cover the new
   config-parsing surface (both formats, including relative-path resolution
   and a missing-argument error for the `.f` switch);
   `tests/unit/db/test_symbol_database_library_attach.cpp` covers the
   attach-and-query behavior directly — each of the four extended queries
   seeing a symbol that exists *only* in a real, file-backed attached DB
   (built via a separate `Database`/`SymbolDatabase` instance, proving this
   isn't just an in-process cache hit), the wildcard-import case reaching
   into an attached package, the dedup guard (attaching the same path twice
   doesn't double-count), two distinct attached DBs both being visible at
   once, and an end-to-end `ProjectCompiler::loadProject` test proving the
   config field actually reaches the attach call. Full unit
   (1520 assertions/538 cases) and Emacs integration (197/197) suites both
   green with no regressions — no new integration test was added
   specifically for this (matching piece 1's own reasoning: nothing here
   changes the LSP-protocol surface a client observes beyond symbols simply
   being present, which the existing hover/definition/completion functional
   tests already exercise structurally).

3. **Lazy build-and-cache, given a library's own *source* config instead of
   a prebuilt DB — implemented 2026-09-04, essentially as designed** — the
   "build me one on demand and remember it" case, distinct from (2):
   - `ProjectConfig` gained a second, parallel list:
     `std::vector<LibraryDbSource> libraryDbSources;` (`src/compiler/project_config.h`)
     where `struct LibraryDbSource { std::string configPath; std::string cachePath; };`
     — `configPath` is another `.svlsp.json`/`.f` describing the library's
     own files (exactly what `--build-db`/`LibraryDbBuilder::build` in (1)
     consumes); `cachePath` is where the resulting DB should be looked for
     / written.
   - `.svlsp.json`: `"libraryDbSources": [{"config": "/vip/uvm/uvm.f",
     "cache": "/var/cache/svlsp/uvm-1.2.db"}]` — a new `readLibraryDbSources`
     helper in `ProjectManifestParser` (an array of `{config, cache}`
     objects, unlike every other field here which is a plain string array),
     resolving both paths against the manifest's own directory.
   - `.f`: `-svlsp_library_db_source <config-path> <cache-path>` — two
     arguments (`FilelistParser`'s existing single-arg `needArg` lambda
     called twice in a row), both resolved against `baseDir`, same
     `svlsp_`-prefixed reasoning as (2).
   - `LibraryDbBuilder` (`src/lsp/library_db_builder.h/.cpp`, already home
     to piece 1's `build()`) gained `resolveLibraryDbSources(config,
     progressLog)`: for each `libraryDbSources` entry, **if `cachePath`
     already exists on disk, leave it alone** (skip recompiling the library
     entirely — the whole point); **if it doesn't, call `build(configPath,
     cachePath, progressLog)` to produce it first** — then, either way,
     append `cachePath` to `config.libraryDbs`, so the ordinary
     attach-and-query machinery from (2) (`SymbolDatabase::attachLibraryDbs`,
     wired in via `ProjectCompiler::loadProject`) picks it up with zero
     changes of its own — literally subsuming (2) exactly as this
     section's own original text predicted, not just conceptually.
   - Called from two places: inside `build()` itself, right after parsing
     `configPath`'s own config and before compiling it (so a library being
     built can itself transitively depend on further lazily-cached
     libraries — mutual recursion between `build()` and
     `resolveLibraryDbSources`, each calling the other, terminates as long
     as the dependency graph has no cycle); and from
     `ProjectRegistry::loadAndCache` (`src/lsp/project_registry.cpp`), right
     after parsing a live project's own config and before
     `ProjectCompiler::loadProject` — the one place that actually serves
     the live server.
   - **Deliberately not fixed, disclosed on `resolveLibraryDbSources`
     itself:** no cycle detection between `libraryDbSources` chains (config
     A's source building config B, whose own source points back at A) —
     would recurse until the stack overflows. A real gap, but a
     contrived one to hit by accident (needs two or more separately
     authored configs coordinated into a cycle), unlike `FilelistParser`'s
     existing `-f`/`-F` cycle guard (trivial to hit by accident with a
     single self-referencing file) which earned its own explicit
     active-recursion-stack check for exactly that reason.

   **Verification:** `tests/unit/compiler/test_filelist_parser.cpp` and
   `tests/unit/lsp/test_project_manifest_parser.cpp` cover the new
   two-argument switch / object-array config-parsing surface (including
   malformed-shape errors: one argument short, not an object, missing
   `config`/`cache`); `tests/unit/lsp/test_library_db_builder.cpp` covers
   `resolveLibraryDbSources` directly — building a missing cache and
   appending it to `libraryDbs`, **reusing an already-existing cache
   without rebuilding it** (proven by pre-populating the cache with a
   *different* symbol than what an actual rebuild would produce, then
   confirming it's untouched — the sharpest test of "skip the rebuild,
   don't silently overwrite"), a failing nested build propagating as a
   thrown `std::runtime_error`, and `build()`'s own transitive resolution
   (a "top" library's config depends on a lazily-cached "nested" library,
   proving the nested cache gets built as a side effect of building top —
   checked via nested-cache.db's own fresh connection, *not* by querying
   top.db for the nested symbol, since `ATTACH` is a live, per-connection
   relationship that never persists into the output file itself; an
   earlier draft of this test asserted the opposite and correctly failed,
   catching its own wrong expectation before it shipped). A new
   `tests/unit/lsp/test_project_registry.cpp` case exercises the real
   live-server entry point end to end: `configFor` on a project whose
   manifest has a `libraryDbSources` entry with no cache yet lazily builds
   it, and the library's symbols are visible afterward via the registry's
   own `SymbolDatabase`. No Emacs functional test, same reasoning as pieces
   1/2.

   **A real bug found only by live-testing against an actual running
   server** (this project's own "empirical verification, not
   grammar/code-reading" discipline, per §6.13 — every unit test above
   passed throughout): `sqlite3_open` (inside `Database`'s constructor)
   does not create missing parent directories, and `build()`'s try/catch
   originally wrapped only config parsing, not the `Database db(outputPath)`
   call right after. Every unit test's `cachePath` happened to sit in a
   directory already created by writing some other fixture file there
   first, so this never surfaced in dozens of passing test cases — it only
   showed up hand-driving a real server session against a `cachePath` whose
   own directory (deliberately modeled on `docs/usage.md`'s own
   `"/var/cache/svlsp/uvm-1.2.db"` example) didn't exist yet. Worse than a
   normal crash: `resolveLibraryDbSources` is reached from
   `ProjectRegistry::loadAndCache`, itself reached from a plain
   `textDocument/didOpen` — a *notification*, not a request — and
   lsp-framework's own dispatcher (`messagehandler.cpp`) silently drops any
   exception escaping a notification handler (there's no response to
   attach an error to), so the failure produced no error, no log line, no
   crash — just a file that silently never got its diagnostics/symbols
   published, and (per the same missing try/catch) would have made
   `--build-db` itself `std::terminate()` the whole process outright for
   the same not-yet-existing-directory case, since `main.cpp`'s own
   `buildDb()` wrapper has no try/catch of its own either and assumes
   `build()` never throws. Fixed by widening `build()`'s try/catch to its
   entire body (restoring its documented "never throws" contract for every
   failure mode, not just config parsing) and calling
   `std::filesystem::create_directories` on `outputPath`'s parent directory
   first (guarded against an empty parent path — a bare `"out.db"` with no
   directory component at all — which `create_directories` throws on
   rather than treating as a no-op). Two new regression tests added:
   `outputPath` in a not-yet-existing directory succeeds, and a
   *different* still-failing case (a directory sitting where the output
   file needs to go) still fails closed via `Result{ok=false}` rather than
   an escaping exception, proving the widened try/catch actually works and
   isn't just testing the one specific bug found.

**Deliberately out of scope for this design**, per explicit direction to
start with attach-and-query rather than the real merge: any id-remapping or
moniker-key merge machinery. This is entirely the "keep DBs separate,
`UNION` at query time" shape, modeled on clangd's `MergedIndex` — not LSIF/
SCIP's moniker-linked physical merge.

**Open question, resolved 2026-11-07 by §6.34 S7** (stale caches svlsp owns are rebuilt, archives are warned about, `--build-db --check` for CI) -- originally planned 2026-11-07 in §6.34 S7 (per-file fingerprints; rebuild owned caches, warn on archived ones): how —
or whether — to detect that a prebuilt/cached library DB has gone stale
relative to its own source files (the library upgraded in place without
rebuilding the DB; a `cachePath` populated once and never revisited even
though `configPath`'s file list changed underneath it). Candidate shapes,
none chosen:
- Per-file content-hash comparison (reusing
  `CompilationController::hashContent`, already used for per-file
  incremental recompilation) between the attached DB's own recorded file
  hashes and the library's current on-disk files — accurate, but requires
  re-resolving and re-reading every library file just to *check*
  staleness, partly defeating the point of skipping the compile.
- A single fingerprint stored as metadata in the DB itself at build time
  (e.g. a hash of the resolved file list plus each file's mtime, or of
  `configPath`'s own content) — cheaper to check, but coarser (a
  metadata-only staleness check, not per-symbol).
- Trust an explicit version/pin the user manages themselves (e.g.
  `cachePath` already encodes a library version in its filename, as in the
  examples above — `uvm-1.2.db`) and never auto-detect staleness at all —
  simplest, matches how most vendored-dependency/lockfile workflows
  already work, but silently serves stale data if someone overwrites a
  library in place without renaming it.
- Some combination — e.g. trust by default, but offer an explicit
  `svlsp --build-db ... --force` (or a separate `--check-stale` mode) for
  whoever owns the cache to run deliberately, rather than `svlsp` ever
  doing this automatically on the hot path.

**Functional/unit tests for piece 1 (implemented):**
`tests/unit/lsp/test_library_db_builder.cpp` — builds from a real `.f`
filelist and reopens the resulting DB file with a *fresh* `Database`/
`SymbolDatabase` connection (not the same in-process objects that built it)
to prove it's a genuinely persistent, independently-readable file, not just
an in-memory result; the same from a `.svlsp.json` manifest; a project with
a real unresolved-instantiation diagnostic to prove `diagnosticCount` counts
project-wide, not just per-file; and a bad config path failing closed
without creating the output DB file at all. No Emacs functional test — this
is a CLI-only mode with no LSP-protocol surface, so it doesn't fit this
project's usual "unit + Emacs" pairing (matching how `FilelistParser` itself
is unit-tested only); instead verified directly by hand against the real
`multifile_project` integration fixture (see piece 1's own writeup above).

**Functional/unit tests for piece 2 (implemented):** see the "Verification"
paragraph under piece 2's own writeup above — config-parsing coverage in
`test_filelist_parser.cpp`/`test_project_manifest_parser.cpp`, and
attach-and-query coverage (all four extended queries, wildcard-import
reach-through, dedup, multiple attached DBs, and an end-to-end
`ProjectCompiler::loadProject` test) in the new
`tests/unit/db/test_symbol_database_library_attach.cpp`.

**Functional/unit tests for piece 3 (implemented):** see the
"Verification" paragraph under piece 3's own writeup above.

---

### 6.20 External Read-Only Database Access (structural analysis by non-editor tools)

**Status:** done 2026-11-29 (schema v22: the `v_*` views; docs/db-schema.md;
`tools/svlsp_graph.py` as the first reader). See "Outcome" at the end of
this section. Added to the plan 2026-09-11, per explicit user direction.

**Why this is needed:** every query surface this project has built so far
(hover, definition, completion, document/workspace symbols, §6.19's own
attach-and-query library DBs) is reached *through* the LSP protocol, i.e.
through `svlsp` itself acting as the query engine on behalf of one editor
session. There is no way today for an unrelated external program — a
dependency-graph visualizer, a custom lint/metrics script, a dashboard, an
ad hoc `SELECT` for "who calls this function" — to get at the already-compiled
structural data (`symbols`, `instantiations`, `imports`, `diagnostics`; schema
v7, `src/db/schema.h`, documented in `handoff.md`'s "Schema v7" section) without
reimplementing SystemVerilog parsing itself. `svlsp` already does the one
expensive part (parse + resolve); this section is about letting other tools
read the result, not about building any new analysis feature inside `svlsp`
itself.

**A version of this already exists, but only for library DBs, not live
projects:** `svlsp --build-db` (§6.19 piece 1) already produces a real,
standalone, file-backed SQLite database — and because it's a plain file on
disk, it is *already* externally queryable today with any SQLite client
(`sqlite3` CLI, Python's `sqlite3`/`pandas.read_sql`, DB Browser for SQLite,
...) with zero new `svlsp` code. The schema is exactly what `src/db/schema.h`
and `handoff.md`'s "Schema v7" section already document. So: for
rarely-changing library code compiled once via `--build-db`, "secondary
access for external programs" is a solved problem already — this section
should say so explicitly rather than reinvent it, and any docs written for
this feature should lead with "you can already do this for a `--build-db`
output today."

**The actual gap is the live, per-project DB.** `CompilationController`/
`LanguageServer` open their `SymbolDatabase` against `":memory:"`
(`src/lsp/server.h:35`, already flagged as a known gap and as one of §6.5's
own open questions — "in-memory for now; file path in Phase 6"), so the
database backing an actively-edited project literally does not exist as a
file an external process could open. This section is the "make the live
project's DB itself externally readable" half of that same open question,
not a separate mechanism.

**What is missing:**
1. **Make the live DB file-backed.** Subsumes §6.5's own file-backed-DB open
   question (this section doesn't re-litigate that one's own
   restart-persistence motivation — see §6.5 for the cache-invalidation
   tradeoffs of reusing it across restarts; here the file just needs to
   *exist* while the server runs, restart-persistence is a nice-but-separate
   side effect). Needs a real path, not `":memory:"` — candidate default: a
   `.svlsp/<hash-or-name>.db` next to the discovered project config
   (`ProjectRegistry`'s own discovery root), overridable via a new
   `initializationOptions.svlsp.dbPath`, same absent-means-default pattern
   `explicitProjectConfigPath`/§6.11's `fuzzyCompletion`/§6.12's `debounceMs`
   already establish.
2. **Open the file in SQLite WAL journal mode** (`PRAGMA journal_mode=WAL`,
   set once via `Database`'s constructor or an `initSchema()`-time pragma).
   WAL is exactly the mode this use case needs: it lets one writer (`svlsp`
   itself, compiling in the background per §6.8) and arbitrarily many readers
   (external tools) operate on the same file concurrently without blocking
   each other — the default rollback-journal mode does not give this, and
   without it a reader opening the file mid-write could see `SQLITE_BUSY` or
   block `svlsp`'s own writes. An external tool should open its own
   connection **read-only** (SQLite's URI-filename `?mode=ro`, or the
   language binding's own read-only flag) so it can never accidentally
   corrupt `svlsp`'s live DB or race its own writes — `svlsp` itself remains
   the only writer, always.
3. **Treat the schema itself as the public contract**, versioned exactly the
   way it already is internally: `db::SCHEMA_VERSION` (currently 7,
   `src/db/schema.h`) plus the existing migration chain already give external
   consumers a way to check "do I understand this file's shape" before
   querying it, the same way `LibraryDbBuilder`'s own version check (the
   `library_build_info` feature, `handoff.md` 2026-09-08) already does this
   *within* `svlsp` for a different purpose (detecting a stale per-file
   cache). No new versioning mechanism needed — just documenting that this
   existing one is now also an external-facing promise, not purely an
   internal implementation detail.
4. **Document the schema for external consumers** (a new `docs/db-schema.md`
   or an extended `docs/usage.md` section) — table-by-table, in the same
   shape `handoff.md`'s "Schema v7" section already has internally, plus a
   handful of worked example queries (e.g. "every unresolved instantiation,"
   "every class and its parent," "everything a given file imports") so a
   consumer doesn't have to reverse-engineer the schema from `src/db/schema.h`
   and the query methods in `src/db/symbol_database.h/.cpp`.

**Deliberately not proposed here:** a bespoke query API, HTTP/RPC server, or
JSON export layer. SQLite itself is already a mature, widely-supported,
zero-install-cost query interface (every mainstream language has a driver),
and this project's own working style favors reusing an existing, boring
mechanism over building a new bespoke one (§6.19's own "don't invent the
merge mechanism, model on clangd" precedent) — a new API surface would also
need its own versioning/compatibility story that plain "open this file with
SQLite" already gets for free. Revisit only if a concrete use case shows the
raw schema genuinely isn't sufficient (e.g. a consumer needing to be notified
of *changes* rather than polling, which this design doesn't address at all —
external tools would re-query on their own schedule, no push mechanism from
`svlsp` is in scope here).

**No new exposure of anything not already visible:** the DB only contains
structural facts (symbol names/kinds/locations, import/instantiation edges,
diagnostics) derivable from the project's own source tree, which anyone with
read access to the DB file already has filesystem read access to by
construction (it has to sit somewhere the `svlsp` process itself can write,
readable by the same user). Not a new trust boundary, just a new, more
convenient way to read data that was already on disk in source form.

**Open question, deliberately unresolved:** whether raw table access is
enough long-term, or whether a thin layer of read-only SQL views
(`v_symbols`, `v_dependencies`, ...) should sit in front of the raw
`files`/`symbols`/`diagnostics`/`imports`/`instantiations` tables specifically
to decouple external consumers from internal schema churn — the raw tables
already change shape across schema versions for `svlsp`'s own internal
reasons (v5→v6 added `library_include_dirs`, v6→v7 added
`library_build_info`, neither remotely related to external consumption), and
a view layer could stay stable across some of those changes the way a public
API stays stable while its implementation changes underneath. Not designed
here — start with documenting the raw schema (item 4 above) and revisit once
a real external consumer exists to learn what it actually needs.

**Depends on:** §6.5's file-backed-DB open question being resolved in the
"yes, make it file-backed" direction (items 1-2 above are that same piece of
work, done once and shared by both motivations) — if that's ever decided
against for restart-persistence reasons, this section's item 1 still needs to
happen independently for external access to be possible at all.

**Outcome (2026-11-29).** Items 1-2 were done meanwhile by §6.34 S3/S5:
a project's DB is a file by default
(`$XDG_CACHE_HOME/svlsp/<16 hex of SHA-256(canonical config path)>.db`,
or the config's `database`), in WAL mode. This section added the rest:
- **The views (schema v22)** answer the "open question" above in favour
  of a view layer, now that a real consumer exists. There are seven:
  `v_design_units`, `v_instances` (`parent` = the design unit, `scope`
  with generate blocks, `is_array`, `conditional`), `v_ports` (direction
  split off, function arguments and defaults left out), `v_classes`
  (`qualified_name`, `base` as written), `v_class_members` (own members,
  `type` in the `symbols.detail` encoding), `v_imports`, `v_diagnostics`.
  Their names and columns are the promise: a later schema may add, never
  rename or remove. `initSchema` creates them on a new DB, and on every
  migration drops them first and re-creates them last (`VIEWS_DROP` /
  `VIEWS_DDL`). SQLite's `ALTER TABLE DROP COLUMN` refuses a column a
  view reads, so the test reshapes that drop columns drop the views first.
  A view in an attached library DB reads that DB's tables (checked), so
  `lib0.v_classes` works.
- **`Statement::columnCount()`** (for the view test helper).
- **docs/db-schema.md**: where the DB is (with the default path's
  formula), opening read-only (`?mode=ro`, WAL: read while svlsp
  writes), the version check, each view's columns, example queries
  (a recursive hierarchy CTE, who instantiates X, tops, class -> base,
  virtual interface holders). docs/usage.md links it.
- **tools/svlsp_graph.py** (Python 3.6+, stdlib only), the worked
  example and test case: a DB or a project config in, one self-contained
  HTML page out. Its tabs are Design (RTL) hierarchy, Testbench, UVM
  structure and Class hierarchy; `--json` writes the model. It attaches
  the config's library DBs, reading pre-v22 ones through raw `symbols`.
  - Testbench vs RTL, each with its reason shown. **Testbench:** imports
    `uvm_pkg` or a testbench package; a program; an interface some class
    uses as a virtual interface; a top with no ports; an interface a
    testbench module creates. **RTL:** what a testbench module
    instantiates (the DUT) and everything below it. **Neither:** a
    directory hint (`dv/`, `tb/`, ...) relative to the project's common
    root, else RTL.
  - UVM role: the nearest UVM base class in the `extends` chain (through
    the library DB; a sequence is a sequence, not an item). Classes in
    `uvm_pkg` count as library even when UVM is compiled with the project.
  - UVM structure comes from class properties, own and inherited. A
    component held by a sequence or object is a "handle", not a part.
    Library-typed properties (TLM ports, events) are listed only in the
    detail panel.
  - On ibex (113 files): DUT `ibex_top_tracing` under `core_ibex_tb_top`;
    16 testbench units (tb_top, fcov bind, 14 interfaces), 70 RTL (19
    unused prim cells listed apart). `core_ibex_base_test` -> env -> 4
    agents -> driver / sequencer / monitor -> virtual interfaces. 125 UVM
    classes, 35 tests.
- **Not in the DB, so not on the page:** which signal connects to which
  port (instances record no port connections), bind targets as edges,
  and parameter values (each `if` generate branch is shown, tagged).
  The page shows instantiation, not netlist connectivity.

**Verified:** unit `[db-views]` (views on a new DB, created by the v21 ->
v22 migration, a migration past a view-read column, each view's rows for
a compiled unit, the default DB path formula); `make test-tools` 10/10
(tests/tools/test_svlsp_graph.py on fixtures/graph_project, built with
`--build-db`: RTL/testbench split and reasons, roots, generate scope,
UVM roles, structure, handles and TLM ports, self-contained page, the DB
unchanged, a live WAL DB read during an uncommitted write, a config's
`database` and the default cache path, schema 21 refused); unit
1308/1308 (release and debug); Emacs 356/357 (test_37's
included-file diagnostics missed once in the full run, a timing flake:
3/3 alone on the same binary); corpus 1563 / 31 (log
`build/release/corpus_2026-11-29.log`). Rendered in headless Chrome on
ibex.

### 6.21 Semantic Reference-Resolution Diagnostics (unresolved type/import usage)

**Status:** done (2026-10-31): type parameters ("Step 1"), type
references with positions ("Step 2"), the check ("Step 3"); its Emacs
test and the UVM acceptance gate (steps 4-5) are part of step 3. Its prerequisite,
per-source diagnostics, is done (2026-10-01, "Prerequisite done" below).
The leftovers (re-flagging at once, name-length ranges, types in `#(...)`
and casts) are planned as §6.48 (2026-12-04).
Added to the plan 2026-09-12, found
researching §6.4's own "why don't import edges need cross-file invalidation"
question.

**Why this is needed:** every diagnostic this project has ever produced comes
from exactly two sources — ANTLR parse errors, and `LibraryResolver`'s
"unresolved instantiation of X" check (module/interface/program instantiation
only). Confirmed directly (`grep` across every diagnostic-producing call site
in `src/compiler/` and `src/db/`): there is **no check anywhere that a
declared type reference, an imported symbol, or any other identifier actually
resolves to a real declaration**. Concretely: `b.sv` does
`import a_pkg::SomeClass;` then declares `SomeClass obj;`; `SomeClass` is
later removed from `a_pkg` (in `a.sv`) or never existed at all. Today, `obj`'s
declaration still parses cleanly (`SomeClass` is just an `IDENTIFIER` token to
the grammar), and every consumer **fails closed silently** rather than
reporting anything: `hover.cpp` on `obj` calls `findSymbolsByName` (or, for
the *type* itself, whatever resolves `userTypeName()`'s output), gets zero
rows, and returns `nullptr` (no hover, not an error); dot-completion's
`candidatesForResolvedType` chain (§6.10/§6.13/§6.14/§6.17) already
deliberately "fails closed" the same way — no completions, no diagnostic
either. A user sees nothing telling them `SomeClass` doesn't exist — arguably
worse than a stale error, since there's no signal at all, not even a delayed
one. This is also *why* §6.4's cross-file invalidation deliberately scopes
import edges out: there is currently nothing for invalidation to refresh.

**What is missing:**
- A new check, run as part of `CompilationController::compile`'s existing
  extract step, over exactly the set of declared-type references §6.10's
  `userTypeName()` already identifies (class/interface-typed `Signal`s and
  `Parameter`s — the same narrow slice that already exists for dot-completion
  type resolution, not a new extraction pass): for each non-empty
  `userTypeName()` result, resolve it the same way dot-completion's own
  `qualifiedClassScope()`/`pickBestSymbol()` helpers already do (package-aware,
  cross-file, attached-library-DB-aware per §6.19) and emit a diagnostic if it
  resolves to nothing.
- Deliberately narrow scope for v1 — **not** general expression-level
  identifier resolution (an undeclared variable used inside an arbitrary
  expression, a typo'd method call, ...). That is full semantic/type
  analysis, a materially bigger undertaking than anything this project has
  attempted so far (this is a symbol-table-for-IDE-features tool, not a
  compiler-grade checker) and is explicitly out of scope here. Start with
  "does this declared type name resolve," since the resolution machinery for
  exactly that case is already built and proven (§6.10/§6.17); widen only if
  a real need surfaces.
- **A real prerequisite, not just a nice-to-have:** a per-source diagnostic
  clear/replace mechanism. `SymbolDatabase::replaceDiagnostics` today does an
  unconditional `DELETE FROM diagnostics WHERE file_id=?` before inserting —
  shared, undiscriminated storage that already causes a real bug for
  `LibraryResolver`'s own diagnostics (any unrelated live edit silently wipes
  a file's "unresolved instantiation" diagnostic with nothing to re-add it,
  since `LibraryResolver::resolve` isn't re-run on live edits — found in the
  same research pass as this section). §6.7's own schema sketch (`severity`/
  `source` columns, `source = 'parser'|'lint'`) already anticipates exactly
  this problem for its lint engine. This section, §6.7's lint engine, and
  `LibraryResolver` should all land on **one** shared fix — a `source` column
  plus a `replaceDiagnosticsBySource(fileId, source, diags)` that deletes only
  that source's own prior rows — rather than three independent, ad hoc
  patches; whichever of §6.7/§6.21/the `LibraryResolver` live-edit fix lands
  first should build this shared mechanism, not just its own narrow piece of
  it. Proposed `source` value for this section: `'reference'`.

  **Prerequisite done (2026-10-01), with the `LibraryResolver` live-edit
  fix.** Schema **v12** adds `diagnostics.source` (`'compile'` default:
  parse errors and §6.23's missing-argument check; `'library'`:
  `LibraryResolver`) and `diagnostics.subject` (what a row is about where
  its producer needs it -- the module name of a `'library'` row).
  `replaceDiagnostics(fileId, errs, source = "compile")` deletes only that
  source's rows (this is the proposed `replaceDiagnosticsBySource`);
  `appendDiagnostics(fileId, errs, source, subject)`;
  `clearDiagnostics(source)`. A `'library'` row isn't just kept across a
  recompile but re-anchored: `CompilationController::compile` calls
  `SymbolDatabase::refreshLibraryDiagnostics` for the primary file and each
  included file whose instantiations it replaced, after the whole unit is
  persisted, which rewrites each name's rows to one per instantiation of it
  still in the file and drops a name something now declares. The primary's
  rows are in `compile`'s return value (what the server publishes).
  `LibraryResolver::resolve` clears every `'library'` row before re-adding,
  so a second resolve no longer duplicates them (it did before).
  *Left open:* a live edit never adds a `'library'` row for a name the file
  didn't already have one for (library resolution runs only on a project
  compile, and flagging there would false-positive on a `-y` module not yet
  compiled); a row in file F isn't cleared when another file G starts
  declaring the module, until F recompiles; an included file that has parse
  errors but no records keeps its stale instantiations and so its rows.
  *Tests:* 6 unit cases in `test_library_resolver.cpp` (kept + returned,
  moved with its instantiation, dropped when removed, dropped when declared,
  compiler rows still replaced, resolve twice -> one row; the first three
  fail with the old delete) and the v12 migration in `test_database.cpp`.
  Unit 928/928, Emacs 271/271. UVM corpus (run with the next fix): 1132
  assertions / 28 cases, all passing. `--build-db` (with the next fix):
  unchanged -- 1 diagnostic (the known `base/uvm_transaction.svh` parse
  error), 15731 symbol rows, 553 macro rows, 163 files, 960 + 30 docs,
  4.50 MB.
- **Feeds directly back into §6.4**: once this ships, editing `a.sv` to
  remove `SomeClass` must eventually re-flag `b.sv` — the same
  name-based-diff-and-invalidate shape §6.4 already needs for instantiation
  edges (diff a file's declared-type-name set across a recompile, look up
  every file referencing an affected name, queue each for a forced background
  recompile), just keyed off resolved *reference* names instead of
  *instantiated* ones. If §6.4 is implemented before this section, its own
  design should leave room for a second name-index of this shape rather than
  hardcoding "instantiations only."

**Integration tests (once implemented):**
- A file with `import pkg::RealClass; RealClass obj;` where `pkg` genuinely
  declares `RealClass` — zero diagnostics.
- The same file where `RealClass` has been renamed/removed from `pkg` —
  exactly one diagnostic on the `RealClass obj;` declaration line, naming the
  unresolved type.
- A class declared inside a package, referenced via `import`, resolves
  cleanly (regression guard against §6.17's own package-scoped-resolution
  fix regressing once a diagnostic depends on the same resolution path).
- A class that only exists in an attached library DB (§6.19) resolves cleanly
  — this check must reuse the exact same cross-DB-aware resolution path
  hover/dot-completion already use, not a narrower one that would produce
  false positives for perfectly valid library-backed code.

**Unit tests:** the new resolution-check function directly, against a
`SymbolDatabase` fixture — resolves / doesn't resolve / resolves via an
attached library DB / resolves via a package-qualified scope.

**Open question, deliberately unresolved:** default severity. A false
positive here is a real risk independent of genuine bugs — e.g. a class
declared in a project file that hasn't been compiled into the DB yet (an
ordering/incomplete-project-config issue, not a real error, the same class of
false-positive risk `LibraryResolver` already guards against with its own
`compiledPaths`/`failedNames` bookkeeping). Defaulting to `Warning` rather
than `Error` (mirroring §6.7's own "an unrecognized value defaults to
Warning, not Error, so a typo doesn't become build-breaking" reasoning) is
the likely right choice, but not decided here — revisit once real usage shows
how often this actually false-positives in practice.

**Revised steps (2026-10-30).** The design above predates the resolver
rework (§6.30) and doesn't hold as written:
`Resolver::resolveTypeName` returns nothing for a valid enum or built-in
typedef (`followTypedef` has nothing to follow), and a type parameter had no
row at all. The steps:
1. Record type parameters (done, below).
2. A `TypeRefRecord {name, qualifier, line, col, file}` per declared type
   reference from the walker (Signal/Port/Parameter/Typedef alias/return
   type) -- a diagnostic needs the type name's own position, which
   `detail` doesn't carry -- added to the worker encoding.
3. A "type name is declared" predicate (Class, Typedef incl. forward,
   TypeParameter, Interface, covergroup; qualified through
   `resolveQualifierScope`), not `resolveTypeName`, run in `commit` after
   the unit is persisted through a controller callback like
   `setCalleeResolver`, `source = 'reference'`, Warning. Skips: built-in
   classes (`mailbox`, `semaphore`, `process`), names expanded from a macro,
   a qualifier the resolver doesn't understand (`T::type_id`); no
   declare-before-use in v1. `commit` holds `m_dataMutex` (C9): measure
   `uvm_src`, cache per-name results per compile.
4. An Emacs test.
5. Acceptance: UVM `--build-db` gives 0 `'reference'` diagnostics (UVM is
   valid code; every hit is a false positive), and `make perf-check`
   `uvm_src` no regression. Cross-file re-flagging (§6.4) disclosed, not
   built.

**Step 1: type parameters (2026-10-30).** `parameter type T = ...`,
`localparam type T = ...` and `#(type T = ...)` were never recorded (the
corpus `uvm.db` had no row named `T`, `REQ` or `RSP`), so every `T m;` in
UVM would have been flagged, and hover/definition/completion on a type
parameter found nothing.
- New kind **`TypeParameter`** (appended to `ParseRecordKind`; the worker
  encodes kind as a byte, so no encoding change; no schema change). Detail
  = the default type: `$string`/`$event`, else the user type's name
  (`dataTypeName`: qualifiers kept, `#(...)` dropped), else the built-in's
  text (`logic [7:0]`), else "" (no default). Scoped to the class/module/
  package it is declared in. LSP SymbolKind / CompletionItemKind
  `TypeParameter`.
- Walker: `extractTypeParams`, from `enterParameter_declaration` /
  `enterLocal_parameter_declaration` and a new
  `enterParameter_port_declaration`. The same listener and a new
  `enterParameter_port_list` also record the parameter ports written
  without the keyword, `#(int W = 8)` and `#(W = 8)`, which never reached
  `parameter_declaration` (8 new Parameter rows in UVM: `Tname`, `N`,
  `FIELD`).
- Resolver, decided with the user: a value whose type is a type parameter
  **follows the parameter's default**. `resolveTypeName`'s bare-name path
  first looks up a visible TypeParameter (`KindFilter::TypeParameter`, no
  inherited members) and resolves its detail where the parameter is
  declared, so `REQ req; req.` offers `uvm_sequence_item`'s members, and
  `RSP = REQ` chains. A visible type parameter shadows a same-named class;
  no default resolves to nothing. *Correction (step 3):* this was first
  written as "`::` qualifiers are unchanged", which is wrong --
  `resolveQualifierScope` resolves a first segment that isn't a package
  through `resolveTypeName`, so `T::type_id::create` with a class default
  resolves into the default class; with an `int` default (the §6.26 test
  fixtures) it still fails closed. A `#(.T(...))` named connection
  resolves to the TypeParameter.
- Declare-before-use: TypeParameter is a subject (a package's
  `localparam type` used before its declaration isn't offered).
- *Tests:* 7 unit cases -- 3 listener (class type parameters and their
  details, `parameter`/`localparam type`, the keyword-less port forms),
  2 resolution (name / `#(.T())` -> the parameter; a value through its
  default, shadowing), completion (item kind, dot through the default, none
  for `int` / no default), declare-before-use -- plus a type parameter in
  the worker round-trip fixture. Emacs test_51 (5 checks, fixture
  `typeparam.sv`).
- *Verified:* unit **1077/1077**, Emacs **326/326**. UVM `--build-db`: 0
  diagnostics, 1:48 / 2.97 GB, **18737 symbols** (+288 TypeParameter, +8
  Parameter; every other row identical); corpus `uvm.db` swapped in, the
  previous one is `uvm.db.c10.bak`. Corpus 1563 / 31 with the symbol pin
  moved 18441 -> 18737 (log `build/release/corpus_2026-10-30.log`); the
  completion-list cases unchanged; references(`get_name`) 318 -> 324
  locations (calls through a type parameter's default now resolve), 1006 ms
  (1041 ms on 2026-10-27 before this change). `make test-integration-uvm`
  15/15, probe counts unchanged. `make perf-check` small / uvm no
  regression; uvm hover/definition/signatureHelp server time +1.2-1.5 ms
  (under the 5 ms threshold) -- the extra visible-set lookup per
  `resolveTypeName`.

**Step 2: type references with positions (2026-10-30).** The walker emits
a `TypeRefRecord {name, qualifier, line, column, file}` (`parse_record.h`)
for each user type written at a declaration site, at the name token
(translated through the source map like a call's name), once per written
type -- `C a, b;` is one. `WalkResult::typeRefs` is the **last** member
(the listener tests bind the members in order) and is in the worker
encoding (`parse_worker.cpp`) and `walk_dump` (`typeref` lines). Nothing
consumes it yet; no DB change.
- Sites: data declarations, net declarations (the `MyClass foo;` form's
  `net_type_identifier` too), a const-first class property, `for`
  variables, function/task arguments (only an argument's own written
  type: `TfPort::ownType`, so the comma shorthand's `(C a, b)` `b` is a
  name, and an unnamed prototype argument's type counts), ANSI ports
  (net / variable headers, an interface port's interface, not the generic
  `interface`), value parameters and parameter ports, type parameter
  defaults, `typedef <type> name;`, return types (body and prototype),
  struct/union members, `extends` and `implements`, an interface class's
  `extends`.
- A `data_type` names a type through `type_identifier` (qualifier from its
  class/package scope), `class_type` (the last segment; the rest is the
  qualifier, `#(...)` dropped: `p::Outer#(int)::Inner` -> `Inner` in
  `p::Outer`) or a virtual interface's interface (modport not checked);
  built-in, inline struct/union/enum and `type(...)` name none.
- Not a listener on every `data_type`: the grammar also reads a plain name
  as one in `$bits(sig)`, `#(.W(N))` and `arr[SIZE]` (unit case pins
  none). *Not covered:* type arguments inside `#(...)`, casts and other
  expressions, non-ANSI body port declarations (no rows either),
  covergroup types.
- *Tests:* 6 listener cases (variables with qualifiers and positions,
  ANSI ports, argument types, parameters/typedefs/returns/members/
  extends/implements, the expression shapes, source-map translation) and
  `typeRefs` in the worker round trip.
- *Verified:* unit **1083/1083**, Emacs 326/326. `walk_dump` over all of
  UVM: 7715 type refs, 386 distinct names, 0 errors; names nothing in UVM
  declares as a Class / Typedef / TypeParameter / Interface: `process`
  (43), `semaphore` (4), `mailbox` (2) -- step 3's built-in skip list --
  and `UVM_LEGACY_FIELD_MACRO_SEMANTICS` (1), the known unevaluated
  `` `ifdef `` inside `` `m_uvm_field_op_begin ``'s body (it already makes
  a phantom Signal `behavior`); a macro expansion, which step 3 skips by
  position. `--build-db`: symbols and diagnostics identical, 1:47 / 2.97
  GB. `make perf-check` small / uvm no regression.

**Step 3: the check (2026-10-31).** A type name written at a declaration
(step 2's `TypeRefRecord`s) that no visible declaration covers is a
**Warning**, `source = 'reference'` -- this settles the severity question
above. Decided with the user: **strict visibility** (scope chain, imports,
include context, inherited members, declare-before-use -- a type that
exists but isn't imported is flagged too), and **only for files compiled
under a project config** (`.svlsp.json` / `.f`, `--build-db`): without one
svlsp only knows the open files.
- `checkTypeRefs` (`lsp/symbol_resolution.{h,cpp}`, through
  `Resolver::typeRefProblem`) is the controller's `TypeChecker`
  (`setTypeChecker`, set by the server and `LibraryDbBuilder`; svlsp_db
  can't link it). Type-like kinds (`KindFilter::TypeLike`): Class, Typedef
  (forward ones too), TypeParameter, Interface, Covergroup. A bare name
  is visible if the visible set (`findSymbolsVisibleAt`) has a type-like
  row of it, else if `lookupBare` with inherited members finds one; `q::T`
  needs a type-like `T` in the scope `resolveQualifierScope` gives `q`
  (a class's ancestors too). Skipped: `process` / `semaphore` / `mailbox`,
  a `std::` qualifier, a qualifier starting with a visible type parameter
  (`T::type_id`), a qualifier that doesn't resolve but names something
  (only one naming nothing is flagged), and a name not written at its
  recorded position (a macro expansion -- also a type written as a macro
  argument, whose recorded column is the expansion's). Messages: "unknown
  type 'X'", "type 'X' is not visible here (declared in pkg; missing
  import?)", "unknown type 'X' in 'q'", "unknown package or class 'q'".
- `CompilationController::commit` runs it once the unit's include sites are
  persisted (an included file's package-level positions are in its include
  scope only through them -- run before, UVM had 284 false positives),
  over the whole unit's references in the order they are written, then
  `clearDiagnostics("reference", <unit files>)` and one row per warning
  with the written name as `subject`. The primary's are in the return
  value. Then `refreshTypeRefDiagnostics` re-checks every other file's
  'reference' rows and deletes those that now resolve -- this clears a
  project load's order artifacts (a file compiled before the one declaring
  its types) and a warning once the type is added elsewhere; their files
  come back through `commit`'s / `compile`'s new `refreshedFiles`, and the
  server republishes them with the included files. *Not built:* removing
  a declaration doesn't re-flag other files until they recompile (§6.4).
- New kind **`Covergroup`** (a leaf row, `enterCovergroup_declaration`):
  `cg_t cg = new;` names one. LSP Class kinds; a declare-before-use
  subject. UVM has none.
- Diagnostics: severity 2 is now a Warning (`DiagnosticsPublisher::
  buildDiagnostic` made everything but 3 an Error). The range is still one
  character at the name, as every svlsp diagnostic (a name-length range
  needs a `diagnostics` column).
- *Performance.* The first version took 1.9 s on the full UVM unit (7715
  references): a per-file cache (166 files), the inherited-member walk on
  every miss, a `scopeAtPosition` query per reference, a
  `replaceDiagnostics` per file. Now 294 ms: one cache for the unit
  (references in written order, so a type found visible stays visible for
  every later reference whose scope chain holds its declaring scope; a
  top-level one only in its file; an imported or inherited one per
  innermost scope), `Resolver::classChainRows` memoized, each file's scope
  rows read once (`SymbolDatabase::scopeSpansOf` + `scopeAt`, the same
  rule as `scopeAtPosition`, pinned at every position of a fixture), the
  visible set before the inherited walk, line starts indexed for the
  position test, and one `DELETE` per unit. 536 lookups remain (198 ms).
- *Tests:* `tests/unit/lsp/test_type_ref_check.cpp` (10 cases: imported /
  removed, exists but not imported, attached library DB, qualified forms,
  every kind of type declaration incl. inherited typedefs and type
  parameters, macro expansions, no config, refresh across files, forward
  typedef / declare-before-use, recompile clears), the scopeAt agreement
  case (test_symbol_database), severity mapping (test_diagnostics), a
  Covergroup row (test_sv_listener). Emacs test_52 (fixture
  `typeref_proj/`, 2 checks: one Warning at `tref_missing`, fixing the
  edit clears it).
- *Verified:* unit **1096/1096**, Emacs **328/328**. UVM `--build-db`:
  **0 'reference' rows** (the acceptance gate), symbols identical, CPU time
  unchanged (100 s). Corpus 1563 / 31 (log
  `build/release/corpus_2026-10-31.log`; its fixture compiles without a
  config, so the check doesn't run there). `make test-integration-uvm`
  15/15. `make perf-check` small / uvm no regression (uvm edit ->
  diagnostics server 34.7 -> 38.5 ms); `uvm_src` edit -> diagnostics
  unchanged (server 463 -> 468 ms: an edited UVM file is its own unit),
  but references(`get_name`) **REGRESSED 540 -> 914 ms** (318 -> 324
  results). That was attributed to the §6.30 leftovers at the time; the
  bisect below shows it was step 1's, and fixes it.

#### Follow-up: the references(`get_name`) slowdown (2026-11-01)
- *Bisect* (`uvm_src`, `tools/lsp_perf.py --only references --repeat
  20`, release builds in a scratch worktree, server run median; the
  2026-11-01 HEAD re-run gave 586 ms, so the 914 ms above was a noisy or
  stale-binary run):

  | commit | what | median | results |
  |---|---|---|---|
  | 70c7da4 | C4, the baseline | 515 ms | 318 |
  | 0523751 | C8-C10 | 515 ms | 318 |
  | 0eb00f2 | §6.30 leftovers | 515 ms | 318 |
  | 3af586a | §6.21 step 1 | **1125 ms** | 324 |
  | 12b0248 | §6.21 step 3 | 586 ms | 324 |
  | fix | below | **387 ms** | 324 |

  The §6.30 leftovers are not the cause on `uvm_src` (the corpus's
  2026-10-27 jump to 1041 ms was unconfirmed). Step 1 made every
  `resolveTypeName` run a TypeParameter `lookupBare` (a full
  `findSymbolsVisibleAt` query) before the class lookup, roughly doubling
  a type resolution; step 3's `classChainRows` memo then hid about half of
  that.
- *Fix:* `Resolver::isTypeParameterName` -- the TypeParameter lookup runs
  only for a name some TypeParameter row has (`findSymbolsByName`, project
  and attached DBs, memoized per `Resolver`). `uvm_object` and the like
  never are, so their resolution is back to one query. Behavior unchanged.
- *The +6 results* are correct: `seq.get_name()` in
  `reg/sequences/uvm_reg_mem_built_in_seq.svh` (lines 92-149), where `seq`
  is a `uvm_reg_*_seq` extending `uvm_reg_sequence #(type BASE=...)
  extends BASE`; `BASE` now resolves through its default to
  `uvm_sequence`, so the call reaches `uvm_object::get_name`.
- *Verified:* unit 1096/1096, Emacs 328/328, corpus 1563 / 31
  (references(`get_name`) 624 -> 411 ms, 324 locations; log
  `build/release/corpus_2026-11-01.log`). `make perf-check` small / uvm /
  `uvm_src` no regression: `uvm_src` references 540 -> 385 ms, edit ->
  diagnostics server 463 -> 294 ms (the missing-argument and type checks
  resolve types too), typing 18.0 -> 11.5 ms.

### 6.22 References, Rename, Signature Help (`textDocument/references`/`rename`/`signatureHelp`)

**Status:** implemented 2026-09-13, closing out §3.5/§3.9/§3.10's original
one-line sketches (unconditional-`null` stubs until now).

**Why this needed a real design, not just "wire it up":** unlike hover/
definition/completion, none of these three have any data model to build on
directly. There is no reference-tracking table in this schema — only
declarations (`symbols`) — and no per-parameter data for function/task
calls (only the function/task's own name and return type are recorded, see
`enterFunction_body_declaration`/`enterFunction_prototype` in
`sv_tree_walker.cpp`). Building the "real," fully semantic, scope-aware
version of any of these three would be a substantial new subsystem (general
reference resolution — the same underlying gap §6.21 already documents for
a different reason). Given the size of implementing all three in one pass,
each was scoped to a genuinely useful, honestly-limited v1 built on data
that already exists, with the gap to "real" explicitly disclosed rather than
silently accepted.

**References and rename — a lexical, cross-file text search:**
- New `SymbolDatabase::allFilePaths()` — every path in `files`, no reference
  edges to walk.
- New `symbol_utils.h`/`.cpp`: `findIdentifierOccurrences(text, name)` — a
  lexical scanner (not a re-parse) returning every whole-identifier match of
  `name` in `text`, skipping `//`/`/* */` comments and `"..."` string
  literals (same in-string escape handling the preprocessor's own
  macro-argument scanner already uses) so a same-named identifier inside one
  of those is never (wrongly) reported.
- `ReferencesProvider::getReferences(params, db, docText, textForPath)`:
  resolves the word under the cursor (`wordAtPosition`, same helper hover/
  definition already use), confirms it's a real known symbol
  (`findSymbolsByName` non-empty — fails closed otherwise), then scans every
  file `allFilePaths()` returns via `textForPath` (an injected
  path→text lookup, so this provider needs no knowledge of `DocumentStore`
  or the filesystem itself), filtering out the declaration's own location
  unless `context.includeDeclaration` is set.
- `RenameProvider::getRename` reuses the identical scan (always including
  the declaration, since a rename must cover it) and builds a
  `WorkspaceEdit` with one `TextEdit` per occurrence per file. Validates
  `newName` against IEEE 1800's "simple identifier" grammar
  (`[a-zA-Z_][a-zA-Z0-9_$]*`) and throws `lsp::RequestError` (`InvalidParams`)
  otherwise, per the LSP spec's own requirement that an invalid new name be
  reported as an error response, not a silently-broken edit.
- **Disclosed limitation, not fixed:** this is name-based, not scope-aware —
  two unrelated declarations that happen to share a name (two classes both
  named `Packet` in different files, say) are indistinguishable from here
  and both get included/renamed. A real fix needs the same semantic
  reference-resolution machinery §6.21 already scopes out as a separate,
  larger effort.
- Both providers take an injected `textForPath` callback rather than reading
  `DocumentStore`/disk directly, for testability (a unit test backs it with
  a plain `std::map`) and reuse: `LanguageServer` passes its own
  `currentTextFor` (m_store if open, else disk — the same helper
  `forceRecompileAndPublish` already uses for §6.4, extracted for this
  second use).

**Signature help — scoped to module/interface/program instantiation port
lists only:**
- Reuses existing `Port`-kind symbols (name + direction already recorded via
  `enterAnsi_port_declaration`) — no new extraction needed for this part.
- A local (signature_help.cpp-only) lexical scan: `findEnclosingParen` walks
  backward from the cursor with a paren-depth counter to find the argument
  list it's inside; `parseInstantiationHeader` then reads the two
  identifiers immediately before that `(` (`<TypeName> <InstanceName> (`).
  The resolved type name is looked up via `findSymbolsByName`, filtered to
  Module/Interface/Program kind, disambiguated by the existing
  `pickBestSymbol` (same-file-first) — then its ports come from
  `findSymbolsInScope` on its own qualified scope, sorted by (line, col) to
  approximate declaration order.
- Active-parameter tracking counts top-level commas between the paren and
  the cursor for a plain positional index, but also recognizes a named port
  connection (`.portName(` — ubiquitous in real SV verification code) at the
  start of the current argument and resolves that to the matching port's
  index by name instead, when present.
- **A real subtlety found implementing this:** a named connection's own
  parens (`.portName(`) must NOT be treated as a nested call by
  `findEnclosingParen` — a cursor positioned to type the connected signal
  (right after `.a(`) needs the *outer* instantiation's own paren, not this
  one. `isNamedConnectionParen` distinguishes this shape (`.identifier(`
  where the `.` itself starts a fresh argument — preceded by `(`, `,`, or
  start-of-text) from a genuine dotted method call (`obj.method(`, where an
  identifier rather than `(`/`,` precedes the `.`) so the latter is left
  alone (and simply fails to resolve later, since no per-parameter data
  exists for arbitrary calls either way).
- **Function/task calls are explicitly NOT supported** — the reason this
  section opened with: there is no per-parameter data for them anywhere in
  this schema to build a signature from. See the "Follow-up, deliberately
  not started here" subsection right after this list for the full design
  needed to close this; `SignatureHelpProvider`'s own header comment also
  flags it as the concrete next step if it's ever picked up.
- **Also not attempted:** a parameter-override block between type and
  instance name (`Module #(...) inst (`) — `parseInstantiationHeader` only
  recognizes the plain `TypeName InstanceName (` shape and fails closed
  (returns no signature help) otherwise, a disclosed simplification rather
  than an oversight.

**Follow-up — extending signature help to function/task calls, implemented
2026-09-13.** Arguably the more commonly wanted case than module
instantiation (`my_func(a, b, |` mid-expression is a far more frequent
editing moment than typing a port list), explicitly out of scope for the
pass above for the reason already stated: no per-parameter data exists for
functions/tasks anywhere in this schema, only the function/task's own name
and return type (`enterFunction_body_declaration`/`enterFunction_prototype`/
their task equivalents, `sv_tree_walker.cpp`). What closed this, following
the sketch below essentially as designed:

1. **A new listener pair, `enterTf_port_item`** (grammar rule
   `tf_port_item`, reached via `tf_port_list` from
   `function_body_declaration`/`function_prototype`/`task_body_declaration`/
   `task_prototype`'s own `'(' tf_port_list ')'`) — one call per declared
   parameter, extracting its `port_identifier` (name),
   `tf_port_direction` (direction — defaults to `input` per LRM semantics
   when the grammar's own `tf_port_direction?` is absent, so the listener
   should apply that default explicitly rather than leaving it blank), and
   `data_type_or_implicit` (declared type).
2. **Reuse `ParseRecordKind::Port` for these, not a new kind.** A function/
   task parameter is semantically the same shape a module port already is
   (name + direction + type) — reusing `Port` means
   `SignatureHelpProvider`'s existing `findSymbolsInScope(scope)` →
   filter-to-`Port` → sort-by-`(line,col)` pipeline (already built for
   module ports) works for function/task parameters completely unchanged,
   with zero new query code. The only genuinely new provider-side code is:
   (a) the extraction listener itself, and (b) teaching
   `SignatureHelpProvider` a *second* call-header shape — a function/task
   call has no separate instance name, so `parseInstantiationHeader`'s
   "two identifiers before the paren" reading doesn't apply; only *one*
   identifier (the callee's own name) precedes a plain call's `(`. Try the
   existing two-identifier (module instantiation) shape first, then this
   one-identifier shape, resolving via `findSymbolsByName` filtered to
   Function/Task kind instead of Module/Interface/Program.
3. **A verbatim-source-text gap this needs, confirmed by reading
   `SvTreeWalker::walk` directly (not assumed):** ANTLR's default
   `ctx->getText()` strips inter-token whitespace entirely (`"input logic
   [7:0] a"` becomes `"inputlogic[7:0]a"`) — already true of every existing
   `detail` field populated this way (e.g. a function's own return-type
   text), but never mattered before now since those are only ever shown as
   short, single-token-ish hover text, not a multi-token parameter list a
   person will actually read character-by-character in a signature-help
   popup. `SvTreeWalker::walk` constructs its `antlr4::CommonTokenStream`
   as a purely local variable and never passes it to `SvRecordListener` at
   all today — getting real source spacing (via the token stream's own
   `getText(startToken, stopToken)`, not the parse tree context's) needs
   `SvRecordListener`'s constructor widened to accept the token stream, and
   `walk()` to pass `&tokens` through. This is the one piece of this
   follow-up that touches code outside the listener itself.
4. **Default parameter values** (`('=' expression)?` in `tf_port_item`) are
   worth surfacing in the signature label too (`int width = 8`, not just
   `int width`) — same verbatim-text extraction as (3), capturing the
   `'=' expression` span alongside the type.
5. **No overload handling needed:** SV allows only one declaration per
   function/task name in a given scope, so `SignatureHelp.signatures` stays
   a single-entry array here too, consistent with the module-instantiation
   shape already implemented.
6. **Scope this follow-up to bare, undotted calls only** (`my_func(`,
   including a class method called as `my_func(` from inside its own
   class) — a *dotted* call (`obj.method(`) needs the same chain-resolution
   machinery completion's own `resolveChain`/`resolveMemberSegment`
   (`completion.cpp`) already has for dot-completion, which is a
   meaningfully bigger lift than this section's own scope; treat that as a
   further, separate follow-up, not bundled into this one.

**Implementation notes, found doing the above:**
- `enterTf_port_item` (`src/compiler/sv_tree_walker.cpp`) skips a parameter
  with no `port_identifier` at all rather than crash or mis-tag it — this is
  a real, narrow gap, not a defensive no-op: SV's comma-shorthand for
  sharing one direction/type across several parameters (`function int
  add(input int a, b);`, `b` inheriting `input int` from `a`) is genuinely
  ambiguous in this grammar's own `tf_port_item` rule (`data_type_or_implicit`
  is mandatory, `port_identifier` is not, so a bare trailing `b` parses as an
  unnamed parameter *of type* `b`, not a second `int` parameter named `b` —
  the same category of grammar ambiguity as the already-documented
  `data_type`/`variable_decl_assignment` one). **Fixed 2026-09-27** in the
  walker, not the grammar: `enterTf_port_item` resolves each item against
  the ones before it (LRM 13.3 — missing direction inherited; missing type
  `logic` on the first argument or after an explicit direction, else
  inherited) and reads a bare-identifier "type" with no `port_identifier` as
  the name — always in a body, in a prototype only after a named argument
  (`f(int, my_t)` stays an unnamed `my_t`). `b = 2` / `b[4]` already parsed
  as implicit-typed names and now inherit the type too. UVM has 5 such
  sites (e.g. `uvm_links.svh` `set(uvm_object lhs, rhs)`).
- The direction extracted per parameter is only surfaced in the label when
  it's not the default `input` (`output`/`inout`/`ref`/`const ref` are kept,
  since those are genuinely informative; showing `input` on every single
  ordinary parameter would just be noise no real tool does).
- `portLabel()` (`signature_help.cpp`) splits a Port's `detail` on a new
  sentinel byte, `PARAM_DEFAULT_VALUE_SEP` (`parse_record.h`, `'\x1F'` —
  never producible by real SV source), to place a default value *after* the
  parameter name (`int width = 8`) while direction/type stay a *prefix*
  (`output int b`) — the same field format module/interface/program ports
  already use, just with an optional suffix appended past the sentinel; a
  plain port's `detail` never contains it, so existing rendering is
  unaffected.
- `SignatureHelpProvider::getSignatureHelp` tries the two-identifier
  (module-instantiation) header shape first, exactly as piece 2 above
  describes; only if that resolves to no Module/Interface/Program does it
  try the new one-identifier call shape. This has one disclosed, accepted
  overlap: `Foo bar(` where `Foo` isn't a real design-unit type but `bar`
  happens to also be a declared function/task elsewhere would then resolve
  against that unrelated function — an inherent consequence of both shapes
  being lexical heuristics over the same ambiguous prefix, not a new
  regression; not guarded against, since doing so would require knowing
  intent this lexical scan doesn't have.
- `parseCallHeader` explicitly fails closed (returns `nullopt`) when a `.`
  precedes the identifier before the paren, rather than resolving a dotted
  call's method name alone — implementing piece 6's "dotted calls are out of
  scope" as a real guard, not just a documented gap, since silently
  resolving by bare method name would risk matching an unrelated same-named
  method on a completely different class.

**Unit tests:** `tests/unit/compiler/test_sv_listener.cpp` (function/task
parameter recorded as Port; non-default direction kept in `detail`; a
two-token direction like `const ref` keeps its real spacing — a regression
guard for the verbatim-token-stream extraction; a default value appended
past the separator; a class method's parameters scoped `Class::method`; a
pure-virtual method's parameters recorded despite having no body);
`tests/unit/lsp/test_signature_help.cpp` (bare function call with 2
differently-directioned parameters; a task call; a class method called bare
from inside its own class; a zero-argument call resolving to an empty
parameter list rather than null; a default value rendered after the name; a
dotted call still fails closed; a call to a non-function/task symbol still
fails closed). Unit suite now at 2070 assertions / 627 test cases, no
regressions.

**Functional tests:** `tests/integration/test_12_signature_help.sh` gained
one new case against a new fixture addition, `rrsh_compute(input int
rrsh_a, input int rrsh_b = 4)` and its call site in `rrsh_caller` (appended
to the end of `fixtures/ref_rename_sighelp.sv` rather than inserted, so the
two pre-existing cases' hardcoded line numbers stay valid) — confirms the
resolved label (`"rrsh_compute(int rrsh_a, int rrsh_b = 4)"`, direction
dropped since both are the default `input`, default value rendered after
the name), parameter count, and positional `activeParameter` all come back
correctly through a real `initialize`/`didOpen`/`signatureHelp` round trip.

**UVM corpus test, added same day:** `tests/uvm_corpus/test_signature_help_uvm.cpp`
(new, registered in `CMakeLists.txt`'s `uvm_corpus_tests` target) — closes
part of the disclosed gap the original §6.22 pass left open (no
`tests/uvm_corpus/test_*_uvm.cpp` coverage for references/rename/
signatureHelp at all). Scoped to the bare-function/task-call half only: the
real UVM-core corpus is a pure class library with no modules/interfaces to
instantiate anywhere in it, so the module/interface/program-port-list half
of `SignatureHelpProvider` has no real fixture to exercise here. Three cases
against real call sites in `uvm_component::do_execute_op`
(`base/uvm_component.svh`, an out-of-class method body): a bare call to a
single-`input`-parameter method (`get_child(name)`, direction dropped from
the label since `input` is the default); a bare call to a `ref`-direction
parameter (`get_next_child(name)`, direction kept in the label); and a
dotted call (`m_children[c].set_domain(domain)`) confirmed still `nullptr`
against a real method with real recorded parameters, not just a synthetic
unit-test fixture. Both `get_child`/`get_next_child` are declared twice in
this real file (an `extern function ...;` prototype inside the class body,
plus the actual out-of-class `function ... uvm_component::name(...)`
definition) — `pickBestSymbol`'s same-file/earliest-line tie-break resolves
to the in-class prototype's own scope both times, empirically confirmed
rather than assumed (all three cases passed on the first real-corpus run).
Full `uvm_corpus_tests` suite: 505 assertions / 14 test cases, no
regressions (up from the pre-existing baseline's 496/11).

**Unit tests (§6.22's original three, unchanged):** `tests/unit/lsp/test_references.cpp` (cursor not on an
identifier; unknown identifier; excludes/includes the declaration;
cross-file; comment/string exclusion; a file with unavailable text is
skipped, not a crash); `tests/unit/lsp/test_rename.cpp` (the same shape,
plus invalid-identifier rejection via `CHECK_THROWS_AS`, and a
multi-file `WorkspaceEdit`); `tests/unit/lsp/test_signature_help.cpp`
(no enclosing parens; unknown type name; a real port list; positional
active-parameter tracking; named-connection active-parameter tracking
overriding the positional count; works for `interface` too; explicitly
confirms `null` for a function call). Unit suite now at 2029 assertions /
614 test cases, no regressions.

**Functional tests:** `tests/integration/test_07_references.sh`,
`test_11_rename.sh`, and `test_12_signature_help.sh` — these three files
already existed as the original "always null" stub tests and were rewritten
in place (not given new numbers) against a new fixture,
`fixtures/ref_rename_sighelp.sv`. Emacs integration suite now 204/204 across
39 files, no regressions.

**A real fixture-naming bug caught by the full suite, not the isolated
three-file run:** the fixture's first draft named its module `adder` —
already declared by `examples/module_basic.sv`, opened by several earlier,
unrelated tests. Since this daemon session shares one `svlsp` process and
one growing in-memory DB across every `test_*.sh` file, never purged on
`didClose` (a documented risk in this handoff/plan already, "Emacs test
infrastructure" section), `findSymbolsInScope("adder")` silently unioned
*both* files' ports together once `module_basic.sv` had been opened by an
earlier test — a name collision, not a provider bug. Running the new tests
in isolation (just these three files) never surfaces this, since
`module_basic.sv` is never opened in that narrower run — only the full
39-file suite does. Fixed by prefixing every declared name in the new
fixture with `rrsh_`, matching this repo's own established convention for
exactly this reason (`gapb_`, `diagvis_`, `svlsp_test_` prefixes elsewhere).
Worth remembering for any future fixture: check `tests/integration/
fixtures/**` and `examples/**` for a name collision, and always run the
*full* suite at least once before trusting an isolated few-file run — see
handoff.md's own "Emacs test infrastructure" section for the same caution.

**Follow-up, not started: UVM corpus tests for `references`/`rename`.**
`test_signature_help_uvm.cpp` (added 2026-09-13, see this section's own
signature-help follow-up above) closed this gap for signatureHelp's
bare-function/task-call half; `references`/`rename` still have no
`tests/uvm_corpus/test_*_uvm.cpp` coverage at all — the original §6.22 pass
only had unit tests (synthetic, hand-built DB rows) and Emacs functional
tests (a small dedicated fixture), neither of which exercises the lexical
scan against the real ~140-file corpus's actual scale and naming. Candidate
cases, following `test_signature_help_uvm.cpp`'s own pattern of picking
real, stable call/declaration sites in `base/uvm_component.svh`:
- **References:** a `getReferences` call on a widely-used identifier (e.g.
  `get_name` — declared once, called from many places across the corpus)
  confirms every real cross-file occurrence comes back, not just a
  same-file subset — the kind of scale bug a small hand-built fixture can't
  surface.
- **A real same-named-but-unrelated-declaration case, if one can be found**
  (or synthesized alongside real corpus text) — directly exercises this
  provider's own disclosed "name-based, not scope-aware" limitation
  (plan.md, this section, above) against real code, the way
  `test_signature_help_uvm.cpp`'s dotted-call case did for signatureHelp's
  own disclosed limitation.
- **Rename:** a `getRename` call on a real declaration, confirming the
  `WorkspaceEdit` covers every real file the identifier appears in (a
  genuine multi-file edit at corpus scale, not the 2-3-file synthetic case
  the unit test already covers) — read-only (never actually apply the edit
  to the checked-out corpus on disk).
- Register the new file in `CMakeLists.txt`'s `uvm_corpus_tests` target,
  same as `test_signature_help_uvm.cpp`; verify with an isolated run first,
  then the full `uvm_corpus_tests` binary to catch any interaction with the
  other provider tests sharing the same corpus DB.

---

### 6.23 Missing-Required-Argument Diagnostic (function/task calls)

**Status:** implemented 2026-09-17, following this section's own sketch
essentially as designed. See handoff.md's 2026-09-17 entry for the full
writeup. **One follow-up not finished: a full UVM-corpus false-positive
probe was started but interrupted — see handoff.md's "PICK UP HERE NEXT
TIME" note before treating this as fully verified.**

**Motivation:** §6.22's follow-up (above) added, for the first time, real
per-parameter data for function/task parameters — name, direction, declared
type, and whether a default value is present (`enterTf_port_item`,
`sv_tree_walker.cpp`; a default's presence is currently encoded as a
`PARAM_DEFAULT_VALUE_SEP`-delimited suffix on `Port::detail`, `parse_record.h`).
Nothing in this codebase currently checks a real call site against that
data: `my_func(a)` against `function int my_func(int a, int b);` (no default
on `b`) compiles with zero diagnostics today, even though every real
simulator rejects it. This closes that gap.

**Grammar, confirmed by reading `grammar/Sv.g4` directly (not assumed):**
`tf_call: ps_or_hierarchical_tf_identifier attribute_instance* ('(' list_of_arguments ')')?`
— note the parens themselves are optional (a task call with nothing but
defaulted parameters can be written with no parens at all, e.g. `my_task;`).
`list_of_arguments` supports **both** forms real SV allows for a plain call,
not just positional:
```
list_of_arguments :
      expression? (',' expression?)* (',' '.' IDENTIFIER '(' expression? ')')*
    | '.' IDENTIFIER '(' expression? ')' (',' '.' IDENTIFIER '(' expression? ')')*
;
```
Two things worth calling out that an initial, un-verified assumption would
have gotten wrong:
- **Named argument association (`my_func(.b(2), .a(1))`) is legal for plain
  function/task calls in SystemVerilog, not just module port connections.**
  This means the diagnostic needs the *same* named-vs-positional argument
  matching `computeActiveParam`/`isNamedConnectionParen`
  (`signature_help.cpp`) already implements for module instantiations —
  reuse that logic (or extract it to a shared helper) rather than
  re-inventing it.
- **A positional slot can be elided** (`expression?` between commas, e.g.
  `foo(a, , c)`) to explicitly skip a defaulted parameter while still
  supplying later ones by position — this is a real, legal SV construct
  the "missing argument" check must treat as "parameter 2 intentionally
  uses its default," not as a syntax error or an unrelated omission.
- `ps_or_hierarchical_tf_identifier` reaches this same `tf_call` rule for
  **both** bare and dotted calls (`obj.method(...)` is a hierarchical
  identifier, not a separate grammar alternative) — distinguishing them is
  a property of the extracted identifier text (single segment vs.
  containing a `.`), not the grammar shape. Scope this first pass to the
  single-segment (bare, undotted) case only, matching §6.22 follow-up's own
  disclosed scope limit — a dotted call needs the same chain-resolution
  machinery already deferred there.

**Design, following §6.21's own architecture note for the same reason:**
a call site's callee may be declared *later* in the same file (SV classes
allow calling a sibling method declared further down the class body with no
forward declaration, unlike C++) or in another file entirely — so this
cannot be checked inline during the single-file AST walk the way,
say, `enterTf_port_item` populates a record for its own enclosing scope.
It needs a real post-parse resolution step over the completed
`SymbolDatabase`, the same shape §6.21 already scopes out for unresolved
type/import references:
1. A new listener, `enterTf_call`, extracts one `CallRecord` per bare
   `tf_call` site: callee name, an ordered list of argument "slots" (each
   either a supplied positional expression, an elided positional slot, or
   a named `.identifier(...)` connection), plus line/file — the same
   shape `InstantiationRecord` already uses for module instantiations,
   sibling to it rather than folded into it (a function/task call's own
   argument-matching rules, per the two bullets above, are meaningfully
   different from a module port connection's).
2. A new resolution pass (`CompilationController`, run after symbols are
   persisted, mirroring §6.21's own placement) resolves each `CallRecord`'s
   callee name against `SymbolDatabase` (Function/Task kind only,
   `pickBestSymbol` for the same-name-collision case — see this section's
   own disclosed references/rename limitation above for why that tie-break
   is already an accepted, pre-existing simplification in this codebase),
   then reads that symbol's own Port list as `SignatureHelpProvider`
   already does. For each declared parameter, checks whether it received a
   value (by position, honoring elided slots, or by name); one without a
   default and without either counts as a real diagnostic: `error: missing
   required argument 'b' in call to 'my_func'` at the call site's own
   location, persisted through the same `diagnostics` table/
   `replaceDiagnostics` flow every other diagnostic already uses.

**Deliberately out of scope for a first pass:**
- Dotted calls (`obj.method(...)`) — see above.
- `system_tf_call` (`$display`, `$cast`, ...) — variadic/built-in, never
  has `tf_port_item`-recorded parameters to check against.
- A callee name that doesn't resolve to any known Function/Task at all
  (typo, unresolved import, or genuinely routed to a different grammar
  rule entirely — `new(...)`, `randomize()`, a `let` call) is silently
  skipped, not flagged; whether *that* name should itself produce a
  diagnostic is §6.21's own, already-scoped-out concern, not this one's.
- **Worth testing explicitly, not assumed:** a DPI-imported function/task
  (`import "DPI-C" function ...`) reduces to the same `function_prototype`/
  `task_prototype` rules §6.16 already wired up, so it *would* have real
  Port data recorded — confirm this diagnostic behaves sensibly (or is
  deliberately excluded, if DPI's own C-side calling convention makes the
  check meaningless) rather than assuming either way.
- **Not a real risk, but worth recording why:** a virtual method override
  cannot legally redeclare a different parameter list than the method it
  overrides (an LRM constraint), so resolving a bare/self call inside a
  base class's own method body against that method's *statically* declared
  parameter list is always correct — no runtime-dispatch ambiguity to
  worry about here, unlike, say, hover/definition's own same-name-in-
  different-files ambiguity.

**Unit tests, once implemented:** a call missing a required trailing
argument; a call using an elided positional slot to correctly skip a
defaulted parameter (no diagnostic); a call using named association to
supply an otherwise-missing required parameter (no diagnostic); a call to
an unresolved name (no diagnostic, not this check's job); a dotted call
(no diagnostic, out of scope); a DPI-imported call, to settle the "worth
testing" item above one way or the other.

---

### 6.24 Audit Compiler Warnings from `tools/build.sh`

**Status:** done 2026-11-02: reviewed, 12 distinct warnings, 6
first-party fixed, 6 in vendored code silenced (none a bug); `-Werror`
in debug builds (step 4, decided 2026-11-03).

**Motivation:** `-Wall -Wextra -Wpedantic` are already enabled for every
first-party target (`svlsp_options`, `CMakeLists.txt`) — the ANTLR4-generated
parser/lexer and the SQLite amalgamation are the only two exemptions,
deliberately built with `-w` since they're machine-generated/vendored code
this project doesn't own. Nobody has actually sat down and reviewed what
those flags currently surface across `src/`/`tests/` as its own task — a
`tools/build.sh` from-scratch build's warning output has never been
captured and gone through line by line.

**Plan:**
1. Run `tools/build.sh debug` and `tools/build.sh release` from scratch
   (each wipes its own `build/<preset>` first, so this is a genuinely clean
   compile of every first-party file), capturing full compiler output to a
   log rather than letting it scroll past.
2. Grep both logs for `warning:` and review every *distinct* one (same
   warning at the same source location across debug/release only counts
   once) — real bugs get fixed outright; a warning that's a deliberate,
   understood pattern (if any turn out to be) gets a narrow, explained
   suppression (a targeted pragma plus a comment saying why, not a blanket
   flag downgrade) rather than being silently left alone.
3. Record the outcome here or in handoff.md either way — "reviewed, N
   warnings found, M fixed, K deliberately suppressed with reasons" or
   "reviewed, zero warnings" — so this doesn't quietly need re-doing from
   scratch next time someone wonders whether the build is clean.
4. **Open question, don't decide preemptively:** once the backlog (if any)
   is actually clean, consider adding `-Werror` (at minimum to debug
   builds, where ASan/UBSan already make the build strict about other
   classes of bug) to keep new warnings from silently accumulating again —
   flagged here as something to weigh once there's a real "clean" baseline
   to protect, not decided now.

#### Outcome (2026-11-02)

From-scratch builds at 3c58e39 with g++-13: `tools/build.sh release`
(log `build/warnings/release.log`) and a debug build of the same tree
(the debug set is the release set minus lsp-framework's two, which only
show with optimization). clang++-19 (release) reports a subset. 12
distinct warnings, each reviewed:

| Where | Warning | Verdict | Fix |
|---|---|---|---|
| `src/compiler/sv_preprocessor.cpp:769` (2) | `-Wmissing-field-initializers`: `MacroDef{.isFunctionLike, .body}` skips `params` / `defaults` | harmless (empty vectors either way) | `{}` default member initializers on `MacroDef`, which both GCC and Clang accept as initialized |
| `tests/unit/lsp/test_macro_resolution.cpp:74-78` (3) | same, positional `MacroRow{...}` written before `doc` existed | harmless | pass `""` |
| `tests/unit/lsp/test_type_ref_check.cpp:47` | `-Wunused-function`: `mentions` | dead since §6.21 step 3 added it | removed |
| ANTLR runtime `XPathLexer.cpp`, `Vocabulary.cpp` | unused parameter, deprecated declaration | vendored, in its own build (its `-Wall -pedantic -W`) | `DISABLE_WARNINGS=ON` (ANTLR's own option: `-w`) |
| ANTLR runtime `ParseTree.h:50`, in `sv_tree_walker.cpp` and `test_sv_parser.cpp` | `-Woverloaded-virtual`: `RuleContext::operator==` hides `ParseTree`'s | vendored header, warned in *our* TUs | the runtime's include dirs are system includes for svlsp's targets |
| lsp-framework `process.cpp:93`, `jsonrpc.cpp` (2) | unchecked `write()` in a child after a failed `execvp`; `-Wmaybe-uninitialized` in `std::variant`'s string (GCC false-positive shape, release only) | vendored, its own `-Wall -Wextra -pedantic` | `-w` on target `lsp`, include dirs system |

So the policy is now what this section assumed it was: first-party
targets get `-Wall -Wextra -Wpedantic` (`svlsp_options`); every vendored
or generated target is built with `-w` (generated parser, SQLite, ANTLR
runtime, lsp-framework), and the include directories of the ANTLR
runtime, lsp-framework and the generated parser are system includes
(`svlsp_system_includes` in CMakeLists.txt; CMake >= 3.25 could use
`SYSTEM` on `add_subdirectory` / `FetchContent_Declare`, the minimum is
3.24). A warning in a vendored header used by svlsp code is therefore
not shown -- the price of keeping the build log clean.

Also: `ANTLR_BUILD_SHARED=OFF`. The runtime was compiled twice (shared and
static); only `antlr4_static` is linked.

Verified: from-scratch `tools/build.sh debug` and a release rebuild with
**0 warnings** (`build/warnings/{debug,release}-fixed.log`), unit
1096/1096 in both, Emacs 328/328.

*Step 4, decided 2026-11-03:* `-Werror` for **Debug only**
(`svlsp_options`, `$<$<CONFIG:Debug>:-Werror>`), where the tests run. A
release build on a compiler that warns more (a newer GCC, Clang) still
succeeds, so building svlsp to use it is never blocked by a new warning;
a debug build fails, so it is fixed before it lands. Vendored targets
don't link `svlsp_options` and are built with `-w`, so they are
unaffected. Verified: g++-13 and clang++-19 debug builds with `-Werror`
pass, unit 1096/1096 each.

---

### 6.25 Investigate Signature Help for Macro Invocations (`` `uvm_info(...) ``-style)

**Status:** settled 2026-09-26 as the first step of §6.29 part A (findings
and the implementation are recorded there). Macro hover, definition,
references and rename followed the same day (§6.29 "Follow-up"); workspace
symbols for macros are still not done.

**Motivation:** §6.22's follow-up extended signature help to bare function/task
calls; macro invocations (`` `uvm_info(ID, MSG, VERBOSITY) ``,
`` `uvm_object_utils(T) ``, and the whole UVM macro surface that real users of
this LSP actually type constantly) currently get none at all, and it's not
obvious this is a small extension of the existing feature rather than a
mostly-separate one — worth an explicit investigation pass before committing
to a design.

**Confirmed by reading the code directly, not assumed:**
- Macro definitions are resolved entirely inside `SvPreprocessor`
  (`src/compiler/sv_preprocessor.cpp`) as pure text substitution, *before*
  `SvTreeWalker`/ANTLR ever see the token stream — a macro invocation site is
  gone (fully expanded) by the time the parse tree signature help already
  walks even exists. This is a materially different pipeline stage than the
  bare-function-call case, which resolves against `Port` records the AST
  walker itself populated.
- `MacroRecord` (`src/compiler/sv_preprocessor.h`) currently stores only
  `name`, `body` (raw macro-body text), and a definition `line` — **no
  parameter names or count at all**, even though `parseMacroDefinition`
  (`sv_preprocessor.cpp`) clearly parses a parameter list internally to do
  the substitution; that data just isn't retained on `MacroRecord` once
  substitution is done.
- `ParseRecordKind::Macro` already exists (`src/compiler/parse_record.h`) but
  is dead in practice: `grep -rn ParseRecordKind::Macro src/` finds it used
  only in `symbol_database.cpp`'s kind-to-string mapping — nothing anywhere
  actually constructs a `Macro`-kind `ParseRecord`, and `PreprocessorResult::
  macros` (populated per-call) has no consumer in `CompilationController` at
  all. Macros are, today, entirely invisible to `SymbolDatabase` — no macro
  can currently be hovered, go-to-definition'd, or found by workspace symbol
  search either, not just signature help specifically.

**What an investigation pass should actually settle, not implement outright:**
1. Whether `MacroRecord` should carry a real parameter list (names, and
   whether each is variadic/has a default per `` `define FOO(a, b=1) ``-style
   defaults, which SV macros do support) — likely requires widening
   `parseMacroDefinition`'s already-parsed-and-discarded parameter list to
   survive onto the record, the same shape of gap §6.22's follow-up closed
   for `tf_port_item` (parsed data existed, just wasn't retained past its
   immediate use).
2. Whether macros belong in `SymbolDatabase` as real `Macro`-kind
   `ParseRecord`s at all (which would also incidentally unlock macro
   hover/definition/workspace-symbol, arguably a bigger win than signature
   help alone), versus a narrower, preprocessor-local lookup table
   `SignatureHelpProvider` queries directly without going through the DB —
   these have different persistence/invalidation implications (a macro
   redefinition on a later `` `include ``d file, conditional-compilation
   branches changing which definition is "active," etc.) worth weighing
   before picking either.
3. Whether a macro invocation's *call site* is even visible anywhere once
   `CompilerDirectiveStripper`/`SvPreprocessor` have run — since the whole
   point of the preprocessor pass is to erase the invocation by expanding it
   in place, signature help's usual "find the enclosing open-paren at the
   cursor" scan (as `SignatureHelpProvider` does today for both its existing
   shapes) would need to run against something closer to the *original*
   source text/token positions, not the post-expansion buffer the AST walker
   consumes — confirm whether the existing `sourceMap`
   (`PreprocessorResult::sourceMap`, already used to map expanded-line
   positions back to original source for diagnostics) is sufficient for this
   or whether it's the wrong tool for a mid-line cursor position.
4. Scope check against real usage: UVM's own macros are overwhelmingly
   function-like with positional (not named) arguments and no defaults in
   practice — confirm whether SV even allows named-argument or default-value
   macro invocation syntax at all (unlike function/task calls, which
   §6.23 already had to handle named connections and defaults for) before
   assuming the full §6.22/§6.23 argument-matching machinery is needed here
   too; a much simpler positional-only implementation may be all real usage
   ever needs.

**Deliberately not decided here:** whether this is worth building at all
once the above is understood — record the findings (here or in handoff.md)
either way, including "investigated, not worth it because X" as a valid
outcome, rather than treating investigation as an implicit commitment to
ship it.

---

### 6.26 Scope/Type-Aware Method-Call Resolution (`Class::`, bare in-class calls, inheritance)

**Status:** implemented 2026-09-20, following this section's own design
sketch below essentially as planned. Re-running §6.23's own UVM-corpus probe
after this landed: **`PROBE-TOTAL` dropped from 349 to 0** — every false
positive this section's motivation describes is gone. Full unit suite
(2148 assertions/661 cases, 6 new [db][symbol-db][chain] cases for
`baseClassChain`/`resolveMethod`, 4 new [call-args] cases, 1 new
[completion][dot][chain] case, 1 new [signature_help] case), full UVM-corpus
suite (505 assertions/14 cases, unchanged from baseline — no regressions),
and full Emacs functional suite (207/207) all re-run clean. See handoff.md's
2026-09-20 entry for the complete writeup. Not yet committed — bundled with
§6.23 into a single commit per the user's own instruction; only commit when
asked.

**Motivation:** surfaced directly by §6.23's own UVM-corpus verification
step (see handoff.md's 2026-09-20 entry) — running the real §6.23 checker
against the ~170-file UVM corpus produced 349 false "missing required
argument" diagnostics, none caused by the comma-shorthand ambiguity gap
§6.23 itself had flagged as the prime suspect. Root-caused instead to two
more fundamental gaps that predate §6.23 and affect other features too: this
codebase resolves a `Class::method(...)` call, and a bare call inside a
class method body, by name alone across the *entire* database, with no
awareness of which class was actually named (for `Class::`) or which class
the call site is lexically inside (for a bare call), and no notion of
inheritance at all. A survey done as part of this same investigation (see
handoff.md) confirmed the scope of the gap precisely — recorded here so the
fix doesn't have to re-derive it:

- **Dotted calls (`obj.method(...)`)** already have *real*, declared-type-scoped
  resolution — `resolveFirstSegment`/`resolveMemberSegment`/
  `candidatesForResolvedType` (`src/lsp/completion.cpp`) resolve `obj`'s
  declared type via `findSymbolsVisibleAt`, then scope the member lookup to
  that exact class via `qualifiedClassScope` → `db.findSymbolsInScope`. This
  is the one call shape that is *not* broken. Its own limitation, worth
  fixing in the same pass since the underlying data model is the same:
  inheritance is followed exactly **one hop**, and only for the literal
  `super` keyword (`resolveFirstSegment`, `completion.cpp`) — a method
  declared two or more `extends` levels up an ordinary object handle's class
  hierarchy is invisible to completion today, not just to `super.`.
- **`Class::method(...)` calls** — `enterTf_call` (`src/compiler/sv_tree_walker.cpp`)
  discards the `Class::`/`pkg::` prefix entirely and records only the bare
  trailing identifier; `parseCallHeader` (`src/lsp/signature_help.cpp`) does
  the same (it only special-cases a `.`-qualified prefix, never a
  `::`-qualified one). Both resolvers then call `findSymbolsByName` across
  the whole DB and disambiguate with a same-file-preferred tie-break
  (`pickBestSymbol`/`pickCallee`) that has no way to prefer "the method
  actually declared on the named class" when the call site isn't in that
  class's own file — which it usually isn't, since `Class::` is precisely
  the syntax used to call a *different* class's static/scoped method. This
  is the majority root cause of the 349 UVM false positives (e.g.
  `type_id::get()`, a zero-arg factory call generated by every single
  `` `uvm_component_utils ``/`` `uvm_object_utils `` invocation, resolving
  against an unrelated `get(KEY_T key)` on some other class entirely).
- **Bare calls inside a class method body** (implicit `this.method(...)`,
  e.g. calling an inherited method with no qualifier) — same flat
  `findSymbolsByName` path, with no use anywhere of `enclosingClassNameAt`
  (the helper `completion.cpp` already uses for `this`/`super`) or any
  notion of the enclosing class's base-class chain. Minority root cause of
  the UVM false positives (one: `do_write(rw)` inside
  `uvm_reg_indirect_data extends uvm_reg`, resolving against an unrelated
  `uvm_resource::do_write(T t, uvm_object accessor)` instead of the real,
  inherited one-argument `do_write`).
- **Hover and go-to-definition** (`src/lsp/hover.cpp`, `src/lsp/definition.cpp`)
  are flatter still — `wordAtPosition` extracts only the bare identifier
  under the cursor, ignoring any `obj.`/`Class::` qualifier context
  entirely, then the same `findSymbolsByName` + same-file tie-break. Not
  this section's primary trigger, but the same fix should improve these for
  free once a real resolution helper exists, and they're listed here so a
  future session doesn't have to re-survey them.
- **No inheritance-edge data exists in the schema at all.** A class's
  parent (`extends`) is recorded only as a single string in that class's own
  `detail` column (`enterClass_declaration`/`enterInterface_class_declaration`,
  `sv_tree_walker.cpp`) — single-inheritance only (an interface class's
  additional parents beyond the first are dropped, already disclosed
  elsewhere), no dedicated table, no transitive closure, and read back in
  exactly one place (`resolveFirstSegment`'s `super` case). There is nothing
  to query for "give me every ancestor of class X" today.

**Design sketch, not yet finalized:**
1. **Make inheritance queryable without a schema migration first, if
   possible** — `symbols.detail` already holds a class's immediate parent
   name; a `SymbolDatabase::baseClassChain(className, curPath)` helper could
   walk it iteratively (`class → detail → class → detail → ...`, stopping on
   an empty `detail` or a cycle guard) entirely by repeated
   `findSymbolsByName`+`pickBestSymbol` calls, no `CREATE TABLE` needed. Only
   fall back to a real schema addition (a `class_id, base_name, ordinal`
   table, needed anyway if interface classes' *multiple* parents are ever
   worth tracking — currently only the first is even recorded) if the
   iterative approach proves awkward for some case not yet identified.
2. **One shared resolution helper, used by every call shape above** —
   something like `SymbolDatabase::resolveMethod(className, methodName,
   curPath)`: look up `methodName` directly in `className`'s own scope
   first (`findSymbolsInScope`, cheap, matches today for the common case of
   a method declared on the class actually being called); on a miss, walk
   `baseClassChain` outward one class at a time, returning the first match.
   `Class::method(...)` resolution passes the named class directly;
   bare-in-class-body resolution passes `enclosingClassNameAt(path, line)`
   (already exists, currently only used by completion's `super`/`this`
   case); dotted-call resolution keeps its existing single-hop behavior but
   gains the same multi-level walk for the ordinary (non-`super`) case.
3. **Update each call site to use it:**
   - `enterTf_call`/`parseCallHeader` need to *retain* the scope prefix
     (`Class::`/`pkg::`) they currently discard, so the resolver has
     something to resolve against — a small extraction change, not just a
     resolver change.
   - §6.23's `checkMissingArguments`/`pickCallee`
     (`src/db/compilation_controller.cpp`) and signature help's bare-call
     path (`signature_help.cpp`) both switch from `findSymbolsByName` +
     same-file tie-break to the new shared resolver.
   - `completion.cpp`'s `resolveFirstSegment`/`resolveMemberSegment` gain
     the multi-hop walk for the non-`super` case (removing the "one hop
     only" limitation disclosed above).
   - Hover/definition: out of scope for the first pass (see below) but the
     new resolver should be written so plugging them in later is a small
     change, not a rewrite.
4. **Fail-closed semantics preserved throughout** — if `resolveMethod` can't
   find a match anywhere in the chain (unresolved import, genuinely
   ambiguous multiple-inheritance case for an interface class, or a name
   this project's own parser doesn't yet capture), every caller's existing
   "silently skip, not this check's job" behavior stays exactly as it is
   today. This section is about resolving *correctly* when resolution is
   possible, not about flagging cases where it isn't.

**Deliberately out of scope for a first pass:**
- Interface classes' additional (beyond-the-first) `extends` parents —
  already a disclosed, separate limitation; a real fix needs the schema
  table mentioned in step 1 above, not just the iterative `detail`-chain
  walk.
- Hover/go-to-definition switching over to the new resolver — listed above
  as a natural follow-on, not committed to here, to keep this section's own
  first pass scoped to the call shapes that actually produced the 349 real
  false positives.
- Package-qualified calls (`pkg::func(...)`) where `pkg` names a package,
  not a class — `qualifiedClassScope`'s existing package-nesting handling
  (§6.17) may already cover this correctly for dotted/member lookups; needs
  confirming against this section's new resolver, not assumed to already
  work.
- Re-running the full UVM-corpus probe from §6.23's own investigation is
  this section's own acceptance test — see "Unit tests" below.

**Unit tests, once implemented:** a `Class::method(...)` call resolving to
that exact class's own method even when a same-named, differently-shaped
method exists elsewhere in the DB (the core `type_id::get()`-style
regression case); a bare in-class call resolving to an inherited method
several `extends` levels up rather than an unrelated same-named method
elsewhere; dotted-call completion offering a method inherited two or more
levels up an ordinary (non-`super`) object's class hierarchy; the existing
`super.` one-hop case still passing unchanged; an unresolvable case (unknown
class, cyclic `extends` guard) still failing closed with no diagnostic/no
crash. **Acceptance test:** re-run the exact §6.23 UVM-corpus probe
(`tests/uvm_corpus/test_signature_help_uvm.cpp`'s `[.probe]` case, or its
replacement) and confirm `PROBE-TOTAL` drops to 0 (or every remaining hit is
a confirmed genuine bug in the corpus itself, not a resolution failure).

**Implementation notes (what actually landed, 2026-09-20):**
- `SymbolDatabase::baseClassChain`/`resolveMethod` (`src/db/symbol_database.h/.cpp`)
  built exactly per the design sketch's steps 1-2 above — no schema
  migration, the existing `symbols.detail` parent-name string walked
  iteratively with a cycle guard, and an internal same-file-preferred
  tie-break duplicated locally (matching `compilation_controller.cpp`'s own
  pre-existing `pickCallee` precedent, since `svlsp_db` has no dependency on
  `svlsp_lib`'s `lsp::pickBestSymbol`).
- `CallRecord` (`parse_record.h`) gained a `calleeScope` field;
  `enterTf_call` (`sv_tree_walker.cpp`) now retains the *immediate*
  `Class::`/`pkg::` segment (the one directly before the call name — e.g.
  "type_id", not "T", for the doubly-qualified `T::type_id::create(...)`
  idiom) instead of discarding it. `signature_help.cpp`'s `parseCallHeader`
  gained the equivalent lexical scan, returning a `CallHeader{name, scope}`
  instead of a bare name.
- **The open "package-qualified calls" question above was resolved, not left
  open: an explicitly-scoped call (`calleeScope`/`CallHeader::scope`
  non-empty) whose scope name does *not* resolve to a known Class —
  `baseClassChain` comes back empty, whether because it names a package, an
  unresolved typedef alias (UVM's own `typedef ... type_id;` idiom — the
  actual majority case in the corpus), or a genuine unknown — is now
  deliberately skipped entirely (fails closed), never falls back to a flat
  whole-database search.** This was the safer of the two choices available
  and is what actually eliminates the `type_id::get()`-shaped false
  positives (348 of the 349 corpus hits): falling back to a flat search for
  "scope named but unresolved" would have reintroduced exactly this
  section's own bug for that case. The cost is that a genuine
  `pkg::func(...)` call (a real package-scoped function) is no longer
  checked by §6.23/signature-help at all, where before it was attempted via
  flat search (and could coincidentally work or coincidentally collide) --
  an honest trade, not a regression in the direction that matters (a missed
  check, never a wrong diagnostic). Properly distinguishing "known package"
  from "known class" from "truly unknown" so packages could be resolved
  correctly instead of skipped is a further, separate follow-up, not
  attempted here.
- A **bare** (unqualified) call still falls back to the pre-existing flat
  `findSymbolsByName` + same-file tie-break, but only when there is no class
  context at all to have gotten wrong: no enclosing class (an ordinary
  module/program-scope call), or the enclosing class's own hierarchy simply
  doesn't declare that name (most likely a legitimate call to an
  outer-scope free function from inside a method body — legal SV, and
  falling back here is not the same risk as the explicitly-scoped case
  above, since there was never a specific class being named to get wrong).
- `completion.cpp`'s single-hop `qualifiedClassScope` helper became fully
  dead code once `candidatesForResolvedType`/`resolveMemberSegment` were
  switched to a chain-walking `membersAcrossChain` helper (built directly on
  `baseClassChain`) — deleted rather than left unused, per this project's
  own no-dead-code convention.
- Hover/go-to-definition were **not** touched, exactly as scoped out above.

---

### 6.27 Dotted-Call Signature Help (`obj.method(`, `obj.field.method(`)

**Status:** implemented 2026-09-20.

**Motivation:** signature help's disclosed scope limit since §6.22's follow-up
(and unchanged by §6.26) was that a *dotted* call (`obj.method(`) returned
null unconditionally — `parseCallHeader` fails closed the moment a `.`
precedes the call name, since resolving the receiver's type needs the same
chain-resolution machinery dot-completion has, which this file's own lexical
scan never attempted. A user prompt asked for tests exercising exactly this
shape (a package-scoped class-typed variable, a dot-chained call, real
`import` statements) — surfacing that the feature itself didn't exist yet to
test, not just a coverage gap. Implemented before adding those tests, rather
than writing tests against documented-null behavior.

**Design — reuse dot-completion's machinery rather than reimplement it:**
1. **Relocated, not rewritten:** `resolveChain`, `resolveFirstSegment`,
   `resolveMemberSegment`, `membersAcrossChain`, `peelDimensionLayers`
   (plus its own file-local `splitLayers`/`isContainerDimensionTag` helpers)
   moved from `completion.cpp`'s anonymous namespace to `lsp/symbol_utils.h/.cpp`
   — a header both `completion.cpp` and `signature_help.cpp` already
   include, and the natural home given `dotCompletionContext`/`ChainSegment`/
   `DotCompletion` already lived there. No behavior change, purely a visibility
   change so a second file can call them; `completion.cpp` itself is
   unaffected (same names, now free functions instead of anonymous-namespace
   ones). A new `positionForOffset(text, offset)` (`symbol_utils.h/.cpp`) —
   the inverse of every provider's own local `toOffset` — was added
   alongside them, needed to convert `findEnclosingParen`'s byte-offset
   coordinate system into the (line, character) pair `dotCompletionContext`
   expects.
2. **`parseDottedCallHeader`** (new, `signature_help.cpp`, file-local):
   tried only after `parseCallHeader` fails to find an unqualified or
   `::`-qualified name (i.e., exactly when a `.` precedes the call name).
   Calls `dotCompletionContext` with the cursor positioned at the call
   name's own end (not the user's actual cursor, which may be deep inside a
   multi-line argument list) — a small but load-bearing trick: this makes
   `dotCompletionContext` return exactly the *receiver* chain as `segments`
   (everything before the last `.`) and the call's own name as `prefix`,
   with zero new parsing logic. `resolveChain` then resolves the receiver
   chain to its declared type, and `SymbolDatabase::resolveMethod` (§6.26)
   finds `prefix` as a Function/Task on that type or one of its ancestors —
   the same inheritance-aware resolution the bare/`Class::`-qualified paths
   already use. Fails closed (null) if the receiver chain or the method
   itself doesn't resolve.
3. `signature_help.h`'s header comment rewritten to document three
   call-header shapes instead of two.

**A real, disclosed limitation found verifying this against the UVM corpus,
not assumed:** a dotted call from *inside an out-of-class method body*
(`function void uvm_component::set_domain(...); ... endfunction`, a real
corpus site: `m_children[c].set_domain(domain)`) still returns null — but
for a different, deeper reason than "dotted calls aren't supported," since
that's no longer true. Traced (not assumed) to an already-disclosed,
separate gap this section's own UVM-corpus test file already documented in
its header comment: an out-of-class method body's own recorded scope isn't
nested under its declaring class at all (the same category of gap "Dot-
completion into a package-nested class's members," §6.17, fixed for a
sibling case) — so `m_children` (a member of `uvm_component`) is never
visible to `findSymbolsVisibleAt` from inside `set_domain`'s own
out-of-class body, and the receiver chain fails before `resolveMethod` is
ever reached. A dotted call from inside an *in-class* method body (this
section's own new tests, and the UVM corpus's other two `do_execute_op`
cases) is unaffected. Not fixed here — flagged as a real, separate follow-up
(fixing it would also improve hover/completion/definition for the same
out-of-class-body member-visibility gap, not just signature help), scoping
this section to what dotted-call signature help itself needed.

**Unit tests:** `tests/unit/lsp/test_signature_help.cpp` — a basic dotted
call to the receiver's own declared method; a dotted call resolving to a
method inherited from an ancestor class; a two-segment chain
(`obj.field.method(`); the pre-existing "null for a dotted call" test
retitled and re-commented (the receiver is genuinely undeclared in that
fixture, which is why it's still null — not because dotted calls are
unsupported, which is no longer accurate). Three further cases driven
through a **real** `CompilationController::compile` pipeline rather than
hand-built `SymbolRow`s (`RealCompileFixture`, tagged `[real-compile]`),
specifically requested to prove the combination parses and resolves
end-to-end, not assumed from the import-free synthetic tests alone: a
specific import (`import pkg_a::ClassB;`) on its own line, a package-
qualified variable declaration (`pkg_a::ClassB a;`), and a dotted call
(`a.get_something(1, 2)`); the same with a wildcard import
(`import pkg_a::*;`); and the same again where the called method is
declared not on `ClassB` itself but on `BaseClass` in a *different*
package (`pkg_base`) that `pkg_a` itself imports, exercising
`baseClassChain`'s cross-package `extends` walk together with a real
multi-package compile. All three passed on the first real-corpus-shaped
run. Confirmed along the way (documented above, not assumed): the `import`
statements in all three are cosmetically present but not actually
load-bearing for this resolution — `baseClassChain`/`resolveMethod` resolve
a bare class name across the whole database regardless of import
visibility, same as the `qualifiedClassScope` logic they replaced in §6.26;
only the receiver variable's own visibility (via `findSymbolsVisibleAt`)
would ever depend on an import, and these tests declare `a` directly in the
same module, not via a wildcard-imported package-level variable.

UVM-corpus test updated: the third `signature help` case in
`tests/uvm_corpus/test_signature_help_uvm.cpp` (`m_children[c].set_domain(domain)`)
re-titled and re-commented per the disclosed limitation above — still
asserts null, now for the traced, accurate reason. Full unit suite: 2168
assertions/667 cases. Full UVM-corpus suite: 505 assertions/14 cases, no
regressions. Full Emacs functional suite: 207/207, no regressions. Commits:
`cb51a68` (feat + tests), `b21882c` (docs).

**Functional test added 2026-09-21** (closing the gap the entry above left:
unit and UVM-corpus coverage only, no real-client round trip) —
`tests/integration/test_12_signature_help.sh` gained three new cases against
a fixture addition (`rrsh_sh_*`, appended to the end of
`fixtures/ref_rename_sighelp.sv` so the three pre-existing tests sharing that
fixture, incl. `test_07_references.sh`/`test_11_rename.sh`, keep their
hardcoded line numbers valid), each covering a distinct dotted-call scoping
rule and asserting the *full* parameter list (label string, each
`parameters[]` entry's own label, and `activeParameter`), not just
non-null/count — the point being to actually exercise a real function's own
input/direction/default rendering over the wire, not just call resolution:
own-class method resolved via a specific `import rrsh_sh_pkg::rrsh_sh_child;`
(`rrsh_sh_obj.rrsh_sh_child_get(`); a method inherited through `extends`,
two parameters with the second defaulted, so default-value rendering is
covered on the dotted path too (`rrsh_sh_obj.rrsh_sh_base_get(`); and a
two-segment chain through a field declared with its full package-qualified
type and never imported at all (`rrsh_sh_holder_obj.rrsh_sh_field.
rrsh_sh_child_get(`) — a different scoping rule than the specific-import
case. All three passed first run. Full Emacs functional suite re-run:
210/210 (207 + 3 new), no regressions. Not yet committed — only commit when
asked.

---

### 6.28 Module/Interface/Program Port Type Information in Signature Help

**Status:** implemented 2026-09-22.

**Motivation:** function/task signature help (§6.22's follow-up) renders each
parameter as `"<direction> <type> <name>"` (e.g. `int width`, `output bit
valid`) — the type comes from `data_type_or_implicit()` captured in
`enterTf_port_item` (`sv_tree_walker.cpp`). Module/interface/program
instantiation signature help (the original §6.22 shape, `<TypeName>
<InstanceName> (`) never got the same treatment: `enterAnsi_port_declaration`
(`sv_tree_walker.cpp:508-522`) records only the port's direction as its
`detail` — `pushId(ParseRecordKind::Port, portId->IDENTIFIER(), ctx,
currentScope(), dir)` — never the port's own type, so `portLabel()`
(`signature_help.cpp`) falls through to its documented `"<direction>
<name>"` shape for every module port, regardless of whether that port is
typed `int`, `MyIfcClass`, or anything else. A user instantiating a module
with a wide/typed port list currently gets no type hint at all from
signature help — only `output my_port`, not `output logic [7:0] my_port`.

**Design sketch — mirror `enterTf_port_item`'s existing prefix/suffix
convention, don't reinvent it:**
1. `enterAnsi_port_declaration` needs the port's data type, not just its
   direction. The grammar (`grammar/Sv.g4:192-213`) exposes it three ways
   depending on which alternative of `ansi_port_declaration` matched:
   `net_port_header`'s own `net_port_type()`, `variable_port_header`'s own
   `variable_port_type()`, or (for the bare `interface_port_header`
   alternative) nothing to add — an interface port's "type" is the
   interface name itself, already implicit in the port's own declared
   shape, not a separate `data_type`. Each needs its own `m_tokens->getText(...)`
   call, same as `enterTf_port_item` line 480's `m_tokens->getText(dtoi)`.
2. Build `detail` the same way `enterTf_port_item` already does: type prefixed
   before direction only when direction is non-default/informative, or
   simplest — always `"<direction> <type>"` since module ports (unlike
   function parameters) don't have `enterTf_port_item`'s "input is the
   overwhelming majority, suppress it" noise concern to the same degree;
   worth checking real corpus output before deciding, not assumed up front.
   No default-value suffix needed here — `PARAM_DEFAULT_VALUE_SEP` already
   exists for `ansi_port_declaration`'s own `('=' constant_expression)?tail`,
   which today is silently dropped the same way type currently is; folding
   default-value rendering in here too (module ports can have them, e.g.
   `input int width = 8` on a module header) is in scope alongside type,
   not a separate follow-up, since both are the same "detail only carries
   direction" gap.
3. `portLabel()` (`signature_help.cpp`) needs no changes if `detail` is built
   to already match the `"<prefix>[ <PARAM_DEFAULT_VALUE_SEP> = <value>]"`
   convention `enterTf_port_item` established — confirm this by reading
   `portLabel()` again before implementing, not assumed.
4. Non-ANSI port declarations (`enterAnsi_port_declaration`'s sibling that
   doesn't exist yet — non-ANSI ports currently aren't recorded as `Port`
   rows at all, confirmed by grep: only `enterTf_port_item` and
   `enterAnsi_port_declaration` call `pushId(ParseRecordKind::Port, ...)`
   anywhere in `sv_tree_walker.cpp`) are a pre-existing, separate gap —
   out of scope here, not silently fixed as a side effect.

**Verification plan:** unit tests in `tests/unit/lsp/test_signature_help.cpp`
covering a module instantiation with typed ports (`logic`, `int`, a
user-defined type/class-like port, an untyped/implicit port) and a default
value on a module port; a real UVM-corpus check for label-formatting
surprises (unusually wide types, parameterized ports) before calling this
done, same discipline §6.27 used; functional-test coverage via
`tests/integration/test_12_signature_help.sh` for a real end-to-end
`initialize`/`didOpen`/`signatureHelp` round trip against a module
instantiation, not just the function-call cases it already has.

**Implementation, following the design sketch above almost exactly, one
decision resolved by checking real code rather than assuming:**
`enterAnsi_port_declaration` (`sv_tree_walker.cpp`) now extracts `type` from
whichever header matched — `nh->net_port_type()` or `vh->variable_port_type()`
via `m_tokens->getText(...)`, same verbatim-token-stream technique
`enterTf_port_item` already uses for the identical "preserve real inter-token
spacing" reason (`ctx->getText()` would collapse `"var int"` to `"varint"`).
`net_port_header`/`variable_port_header` are mutually exclusive alternatives
of the same grammar rule (`ansi_port_declaration`, `grammar/Sv.g4:208-213`),
so at most one of `nh`/`vh` is ever non-null — restructured as an `if`/`else
if` rather than the pre-existing code's `dir.empty()`-gated cascade, which
worked but obscured that mutual exclusivity. `interface_port_header` gets no
type extraction, exactly as the design sketch called for: its own header
text (`bus_if.master`, `interface.mp`, ...) already **is** the port's type,
so there's no separate `data_type` to pull out — confirmed against a real
interface-port instantiation in `examples/interfaces.sv`
(`bus_if.master bus`), not assumed; its `detail` stays empty, matching the
pre-existing (undirectioned) interface-port shape.

**The "always show direction, don't suppress default `input`" question the
design sketch left open was resolved by reading the pre-existing code, not
by guessing:** `enterAnsi_port_declaration` never had `enterTf_port_item`'s
"input is the overwhelming majority, suppress it" logic to begin with — a
module port's explicit `input` was always kept in `detail` before this
change (`"input"`, not `""`). Matching that existing convention (rather than
introducing suppression as a side effect of an unrelated type-info change)
keeps this section's diff to exactly the type/default-value gap it set out
to close.

**Default-value rendering folded in too, per the design sketch's own call:**
`ctx->constant_expression()` (present on 3 of `ansi_port_declaration`'s 4
grammar alternatives) is rendered the same way `enterTf_port_item` already
renders a function parameter's default — appended after `PARAM_DEFAULT_VALUE_SEP`,
split back apart by the same `portLabel()` (`signature_help.cpp`), confirmed
to need zero changes for this (its `"<prefix>[ <PARAM_DEFAULT_VALUE_SEP> =
<value>]"` split/join logic is already fully generic over which caller
populated `detail`).

**Verified against real code, not just synthetic fixtures, before calling
this done (the design sketch's own "same discipline §6.27 used" instruction
— the UVM corpus itself is a pure class library with no modules/interfaces
at all to exercise this against, per §6.22's own prior finding, so
`examples/module_params.sv` and `examples/interfaces.sv` served as the real
corpus instead):** `module_params.sv`'s packed-dimension port
(`input logic [WIDTH-1:0] d`) renders as `detail == "input logic [WIDTH-1:0]"`
— bracket spacing preserved correctly, no surprises from the verbatim-token
extraction on a multi-token, non-identifier-shaped type. `interfaces.sv`'s
`bus_if.master bus`/`bus_if.slave bus` ports both render `detail == ""`
exactly as designed. Confirmed via a throwaway scratch test case (added,
inspected, then deleted — never landed in the tree) rather than assumed from
the grammar reading alone.

**Unit tests:** `tests/unit/compiler/test_sv_listener.cpp` — the three
pre-existing "port direction in detail" cases updated in place (`"input"` →
`"input logic"`, etc., since the port `detail` shape genuinely changed, not
a broken assertion) plus 6 new `[phase6.28]` cases: a plain typed port
(`int`), a user-defined-type port, a `wire`-typed port (documenting that
`net_port_type` captures the net-type keyword itself, not truly "untyped"),
a default value past the separator, an interface port's empty detail, and a
`variable_port_header`/`var`-keyword port. `tests/unit/lsp/test_signature_help.cpp`
— 3 new `[phase6.28]` cases proving `portLabel()` needed no changes: a typed
module instantiation (`input int width`, `output bit valid`) rendering both
parameter labels correctly, a module port default value rendering after the
name, and a direction-only (untyped) port still falling back to its
pre-existing `"<direction> <name>"` shape. Functional test: a new case in
`tests/integration/test_12_signature_help.sh` (`rrsh_p28_*`, appended to the
end of `fixtures/ref_rename_sighelp.sv` so every pre-existing hardcoded line
number stays valid) — a real `initialize`/`didOpen`/`signatureHelp` round
trip against `rrsh_p28_wide(input int rrsh_p28_width, output bit
rrsh_p28_valid = 1)`, asserting the full signature label, each parameter's
own label, and `activeParameter`, not just non-null/count.

Full unit suite: 2196 assertions/676 cases (was 2168/667), no regressions.
Full UVM-corpus suite: 505 assertions/14 cases, unchanged — this section
touches no code path that corpus exercises (class-library-only, no
modules/interfaces), so an unchanged count is itself the expected, correct
result, not a "didn't run" false negative. Full Emacs functional suite:
211/211 (210 + 1 new), no regressions. Not yet committed — only commit when
asked.

---

### 6.29 Signature Help for Macros, SystemVerilog Keyword Constructs, and System Tasks/Functions

**Status:** implemented 2026-09-26 — parts C (system tasks/functions),
B (keyword constructs) and A (macros).

**Motivation:** signature help today (§6.22, its follow-up, §6.26, §6.27,
§6.28) covers exactly the call shapes that resolve to user-declared `Port`
rows in `SymbolDatabase`: module/interface/program instantiations, bare and
`Class::`/`pkg::`-qualified function/task calls, and dotted method calls.
Three shapes users type constantly get nothing at all:
1. **Macro invocations** — `` `uvm_info(ID, MSG, VERBOSITY) ``,
   `` `uvm_error(ID, MSG) ``, user `` `define ``s with parameters.
2. **Keyword constructs with a parenthesized header** — `if (`, `while (`,
   `for (`, `foreach (`, `repeat (`, `case (`/`casez (`/`casex (`,
   `wait (`, `assert (`/`assume (`/`cover (`, `disable iff (`,
   `randomize(...) with`, `std::randomize(`.
3. **System tasks/functions** — `$display(`, `$sformatf(`, `$fopen(`,
   `$cast(`, `$clog2(`, `$urandom_range(`, `$fatal(`, ... — built into the
   language, never declared anywhere a DB row could come from.

**Confirmed by reading the code directly, not assumed:**
- `isIdentChar` (`src/lsp/signature_help.cpp:10-13`) already treats `$` as
  an identifier character, so `parseCallHeader` today *does* read
  `$display` as the callee name — it just finds no `Function`/`Task` row for
  it and returns null. System-task support therefore needs a lookup
  fallback, not new header-scanning.
- `` ` `` is **not** an identifier character there, so a macro call header
  is currently read as the bare name without its backtick (`uvm_info`) —
  which could in principle falsely match a same-named function. Macro
  support must scan for the backtick explicitly and route to a separate
  lookup before the function/task path.
- `MacroRecord` (`src/compiler/sv_preprocessor.h:7-11`) still has no
  parameter list, and `ParseRecordKind::Macro` is still never constructed
  (§6.25's findings, unchanged).
- `SignatureHelpOptions{}` (`src/lsp/server_state.cpp:27`) advertises no
  `triggerCharacters`/`retriggerCharacters`; clients fall back to their own
  defaults. Worth revisiting here since all three new shapes are `(`/`,`
  driven like the existing ones.
- Precedent for a static, LRM-derived table already exists:
  `src/lsp/sv_builtin_methods.h` (§6.13) and `src/lsp/sv_keywords.h` (§6.9),
  both with an explicit "reconstructed from training-time familiarity with
  IEEE 1800-2017, not verified against an LRM copy" disclosure.

**Design sketch:**

*A. Macros* — builds on §6.25; §6.25's investigation questions (1)-(4) are
the first step of this part, and its "investigated, not worth it" outcome
remains valid for this part alone without blocking B/C.
1. Retain the parameter list `parseMacroDefinition` already parses onto
   `MacroRecord` (names plus optional `` `define FOO(a, b=1) `` defaults).
2. Persist macros as `ParseRecordKind::Macro` rows (with parameters as child
   rows or encoded in `detail`) so signature help — and, as a side effect,
   hover/definition/workspace-symbol for macros — can find them; §6.25 (2)
   decides DB vs a preprocessor-local table, including `` `include ``d and
   redefined-macro semantics (last active definition wins).
3. Signature help: detect `` `name ( `` in the *original* document text
   (the cursor is in the unexpanded buffer the client holds, so no
   `sourceMap` translation is needed for the call site itself — only the
   definition's location), count top-level commas with the existing
   `activeParameter` scanner, and render `` `name(a, b = 1) ``.
4. Macros from files outside the open document (UVM's `uvm_macros.svh`)
   resolve only if that file was compiled into the project DB or a
   pre-built library DB (§6.19) — no special UVM table.

*B. Keyword constructs* — a small static table (`sv_keyword_signatures.h`
or an extension of `sv_keywords.h`) mapping each keyword to one or more
"signatures" describing its header shape, e.g.
`for (initialization; condition; step)`, `foreach (array[index, ...])`,
`case (expression)`, `assert (expression) [else ...]`,
`repeat (count)`, `wait (expression)`, `disable iff (expression)`.
1. Header detection: the identifier before `(` is a keyword from the table
   (checked *before* the function/task DB lookup, since keywords can never
   be user function names).
2. Separator-aware `activeParameter`: `for` uses top-level `;`, not `,`;
   `foreach` highlights the loop-variable segment inside `[...]`; the
   existing comma counter needs a per-signature separator parameter.
3. Open question to settle before implementing: which keywords actually
   earn signature help vs being noise (`if (` / `while (` have a single
   obvious parameter — possibly only worth doing for `for`, `foreach`,
   `case*`, `randomize ... with`, and the assertion forms). Decide from real
   editor use, not up front.

*C. System tasks/functions* — a static table `src/lsp/sv_system_tasks.h`
in the same shape as `sv_builtin_methods.h`: name, parameter list (with
optional/variadic markers), short documentation string. Initial coverage,
grouped by IEEE 1800-2017 Clauses 20/21:
- display/format: `$display`, `$write`, `$strobe`, `$monitor`, their
  `b`/`h`/`o` variants, `$sformatf`, `$sformat`, `$swrite`, `$fdisplay`,
  `$fwrite`
- file I/O: `$fopen`, `$fclose`, `$fgets`, `$fgetc`, `$fscanf`, `$sscanf`,
  `$feof`, `$readmemh`, `$readmemb`, `$writememh`, `$writememb`
- simulation control / severity: `$finish`, `$stop`, `$exit`, `$fatal`,
  `$error`, `$warning`, `$info`
- time: `$time`, `$stime`, `$realtime`, `$timeformat`, `$printtimescale`
- conversion / casting: `$cast`, `$signed`, `$unsigned`, `$itor`, `$rtoi`,
  `$bitstoreal`, `$realtobits`, `$typename`
- math: `$clog2`, `$ln`, `$log10`, `$exp`, `$sqrt`, `$pow`, `$floor`,
  `$ceil`, trig functions
- bit-vector / array query: `$bits`, `$countones`, `$countbits`, `$onehot`,
  `$onehot0`, `$isunknown`, `$size`, `$dimensions`, `$left`, `$right`,
  `$low`, `$high`, `$increment`
- random: `$urandom`, `$urandom_range`, `$random`, `$dist_*`
- plusargs / assertion control: `$test$plusargs`, `$value$plusargs`,
  `$asserton`, `$assertoff`, `$assertkill`
1. Lookup: after the DB function/task lookup fails for a `$`-prefixed
   name, consult the table. Unknown `$names` (vendor/PLI tasks) stay null.
2. Variadic handling: `$display(fmt, args...)` — `activeParameter` clamps
   to the variadic tail once past the fixed parameters; `$fatal`'s leading
   optional `finish_number` rendered as optional.
3. Optionally reuse the same table for `$`-triggered completion (not
   offered today) — a small follow-up, not required for this section.

**Shared infrastructure:** all three parts add a lookup path to
`SignatureHelpProvider::getSignatureHelp` ahead of / after the existing
three shapes; order: macro (`` ` `` prefix) → keyword → instantiation →
bare call (DB, then system-task table for `$` names) → dotted call. The
header comment in `signature_help.h` must be updated to list the new
shapes. Consider advertising `triggerCharacters = {"(", ","}` in
`server_state.cpp` once all shapes land.

**Verification plan:** unit tests in `tests/unit/lsp/test_signature_help.cpp`
per part (`[phase6.29]`): macro with/without defaults, macro vs same-named
function disambiguation, nested call inside a macro argument; `for`
`;`-separated active index, `foreach` bracket segment, `case (`; `$display`
variadic clamping, `$fatal` optional leading argument, unknown `$vendor_task`
returning null. Preprocessor unit tests for the widened `MacroRecord`.
UVM-corpus check that `` `uvm_info ``/`` `uvm_error `` resolve when
`uvm_macros.svh` is compiled in. Functional coverage via
`tests/integration/test_12_signature_help.sh` (append fixtures to the end of
`fixtures/ref_rename_sighelp.sv` so existing line numbers stay valid), one
real round trip per part.

**Out of scope:** hover/completion for system tasks and keywords (possible
follow-ups sharing the new tables); signature help for built-in container
methods (`q.push_back(`, `mbx.put(` — `sv_builtin_methods.h` has only a
one-line `detail`, not structured parameters; a natural later extension of
part C's table format); parameter-override blocks (`Module #(`).

**Implemented 2026-09-26 (part C).**
- `src/lsp/sv_system_tasks.h`: `SYSTEM_TASKS`, a static table of
  `{name, params, doc}` covering the groups listed above, plus the
  display/write/strobe/monitor/fdisplay/fwrite radix variants, `$fflush`,
  `$fread`/`$fseek`/`$ftell`/`$rewind`/`$ferror`/`$ungetc`, the
  shortreal conversions, `$isunbounded`, `$unpacked_dimensions`,
  hyperbolic trig, the sampled-value functions (`$rose`, `$fell`,
  `$stable`, `$changed`, `$past`, `$sampled`), `$assertcontrol`,
  `$monitoron`/`$monitoroff`, `$psprintf` (non-standard, widely used) and
  the coverage-DB functions. Same LRM-not-verified disclosure as
  `sv_builtin_methods.h`. `params` is one `", "`-separated string:
  `[name]` is optional, `name...` is a variadic tail (always last).
- `signature_help.cpp`: an unqualified `$name(` bare call that finds no
  Function/Task row (after the enclosing-class and flat DB lookups) falls
  back to `findSystemTask`; `pkg::$name(` never does. `systemTaskHelp`
  renders the label and parameters as written in the table, sets
  `documentation` to the table's one-line doc, and clamps
  `activeParameter` to a variadic tail once past the fixed parameters.
  `$fatal([finish_number], format, args...)`: when the first argument is
  a string literal, the optional `finish_number` is taken as omitted and
  the index shifts by one (the rule applies to any table entry whose
  optional first parameter is followed by `format`; only `$fatal` today).
- Not done: `$`-triggered completion from the same table and hover (both
  out of scope above); string-literal commas still count as separators
  (the existing `computeActiveParam` simplification).

Tests (`[phase6.29]`, each failing without the fallback except the table
check): fixed parameters with an optional one (`$urandom_range`),
variadic clamping (`$display`, `$sformatf`), `$fatal` with and without
`finish_number`, a no-argument function (`$time()`, no activeParameter),
an unknown `$vendor_task` and `pkg::$display` staying null, a nested
`$clog2(` inside `$display`'s arguments, and a table-integrity check (`$`
prefix, doc present, unique names, variadic only last). `test_12`: a
`$sformatf(` round trip on a new fixture, `fixtures/sighelp_systask.sv`.
Appending it to `ref_rename_sighelp.sv` instead (as the verification plan
said) slowed that file's first compile in the ASan build from 8.9 s to
11.7 s (its deliberately unfinished calls make it slow to parse), which
pushed test_12's first request past the client's timeout -- so the case
got its own file.

Unit suite: 799 cases, 798 pass + 1 known gap (macro). Emacs suite:
238/238. UVM corpus not re-run: the fallback only runs for a `$name(` call
that would otherwise return null, and no corpus case makes one.

**Implemented 2026-09-26 (part B).** Keyword set settled with the user:
`for`, `foreach`, `case`/`casez`/`casex`, the assertion forms and
`randomize`; `if`/`while`/`repeat`/`wait (` stay null (one obvious
expression each -- a popup would be noise).
- `src/lsp/sv_keyword_signatures.h`: `KEYWORD_SIGNATURES`, `{keyword,
  prefix, params, separator, doc}`. `keyword` is the identifier directly
  before `(`; `prefix`, when set, must be the identifier before it, which
  covers `assert`/`assume`/`cover`/`restrict property (`,
  `cover sequence (`, `assert`/`assume`/`cover final (` and
  `disable iff (`. Plain `assert`/`assume`/`cover`/`expect (` are
  immediate forms. The `#0` deferred form isn't handled (`#0` isn't an
  identifier). Same LRM-not-verified disclosure as the other tables.
- `signature_help.cpp`: `findKeywordHeader` runs first, before the
  instantiation and call lookups (a keyword is never a user name); an entry
  whose prefix matches wins over an unprefixed one, and a prefixed-only
  keyword without its prefix (`clk iff (`, `x property (`) falls through
  to the normal lookups and stays null. A backtick before the keyword
  (`` `assert( ``, a macro) is not a match. `keywordHelp` renders
  `for (initialization; condition; step)` with the active parameter
  counted by top-level `;` (so commas in multiple initializers and `;`
  inside nested parens don't count), `foreach (array[index, ...])` with the
  index list active once a top-level `[` is typed, `<prefix> <keyword>
  (operand)` for the rest, and `randomize([variable, ...])`.
- `randomize` is in the keyword table rather than resolved as a method: it
  is built in and can't be user-declared, so bare `randomize(`,
  `std::randomize(` and dotted `obj.randomize(` all match it (the dotted
  form used to fail in `resolveMethod`). `randomize() with (list)` isn't
  handled.

Tests (`[phase6.29]`): `for` (initial, after two `;`, commas and a nested
call's `;` not counted, 3 parameters, documentation), `foreach` (array
part, index list, a bracket inside a nested call), `case`/`casez`/`casex`
after `unique`/`priority`, every assertion form, `randomize` in all three
call shapes, a null set (`if`/`while`/`repeat`/`wait`, `with (`, `iff`
and `property`/`final` without their prefix, `my_for (`, a macro named
like a keyword), and a `$clog2(`
nested in a `for` header getting its own help. The four positive cases
fail without the keyword path. `test_12`: a `for (` round trip on a new
fixture, `fixtures/sighelp_keywords.sv`.

Unit suite: 805 cases, 804 pass + 1 known gap (macro). Emacs suite:
239/239. UVM corpus not re-run: no corpus signature-help case sits in a
keyword header or a `randomize(` call.

**Implemented 2026-09-26 (part A).** §6.25's questions, answered:
1. *Parameter list:* `parseMacroDefinition` already parsed names and
   defaults into `MacroDef`; `MacroRecord` now keeps them
   (`isFunctionLike`, `params`, `defaults`), plus the name's `column` and
   the defining `file` (empty = the compiled file, the same convention as
   `SourceLine`/`ParseRecord`).
2. *DB or preprocessor-local table:* a DB table of its own, `macros`
   (schema v9, `MIGRATION_V8_TO_V9`) -- not `Macro`-kind `symbols` rows. SV
   macro names are a separate namespace (`` `define WIDTH `` next to
   `localparam WIDTH` is routine); in `symbols` they would have reached
   every name lookup (resolver, completion, references, ~25 call sites)
   and needed filtering in each. A DB table (not a preprocessor-local one)
   is what makes macros from `` `include ``d headers and attached library
   DBs available. Redefinitions: every `define in an active branch is
   stored; the call site picks one (below). `ParseRecordKind::Macro` stays
   unused.
3. *Call site:* the cursor is in the client's unexpanded buffer, so the
   `` `name( `` header is read straight from the document text -- no
   `sourceMap` involved; only the definition's position comes from the
   preprocessor.
4. *Argument shapes:* macro actual arguments are positional only (no
   named-argument form); defaults exist (`` `define M(A, B=1) ``). So only
   the positional comma count is needed.

Implementation:
- `SvPreprocessor`: `MacroRecord` gains `column`, `file`,
  `isFunctionLike`, `params`, `defaults`, filled from the parsed
  definition.
- `SymbolDatabase::replaceMacros(fileId, records)` and
  `findMacros(name)` (this DB plus every attached library DB, ordered by
  path and line; a library built before schema v9 has no `macros` table
  and is skipped). `params` is stored as one U+001F-separated string of
  `NAME` / `NAME=default` entries.
- `CompilationController::compile` partitions `preprocessed.macros` by file
  and persists them next to the other per-file rows. A `define-only header
  (UVM's `uvm_macros.svh` tree) has no records or errors, so it used to get
  no file row and wasn't listed as included; it now gets both, so editing
  it also recompiles its includers.
- `SignatureHelpProvider`: checked first -- a `(` whose identifier is
  directly preceded by a backtick is a macro call and never falls through
  (an unknown or object-like macro gets null, never a same-named function
  or keyword). `pickMacro`: the last definition before the cursor in the
  same file, else the first from another file (path order -- which of
  several other files' definitions is active isn't tracked), else a
  same-file one after the cursor. Label `` `name(A, B = 1) ``; the active
  parameter is the top-level comma count, unset past the last parameter.
  Part B's backtick guard in `findKeywordHeader` became unreachable and
  was removed.
- Not done: macro hover/definition/references/workspace symbols (the
  table now makes them possible; the `[!shouldfail]` references test is
  still a known gap), stale macros of an included file that later has no
  records, errors or macros at all (its rows aren't cleared), and
  `triggerCharacters` (still not advertised). **Trigger characters done
  2026-09-27:** `triggerCharacters = {"(", ","}` plus
  `retriggerCharacters = {";"}` (the `for (...)` header's separator; a
  retrigger only fires while help is showing). Unit test in
  `test_server_state.cpp`, and test_12 checks lsp-mode receives both
  lists.

Tests (`[phase6.29]`): preprocessor -- parameters, defaults (a nested-
paren default), column, `` `define Z() ``, and an included file's
records naming that file; DB -- the migration, the `replaceMacros`/
`findMacros` round trip (macros never appear as symbols), per-file
replacement, a default containing `==` and commas, an attached library DB
with macros and one without the table; controller -- macros from the
primary file and a `define-only include persisted under their files, that
include listed as included, a removed define dropped on recompile;
signature help -- parameters and active index, defaults, a macro vs a
same-named function (and a backtick call never reaching a function), an
unknown and an object-like macro, a macro named `assert`, a call nested
in a macro argument, and the redefinition rule. The six signature-help
cases that expect a result failed before the provider change. `test_12`:
a round trip on `fixtures/sighelp_macros.sv`, whose macro lives in the
`define-only `fixtures/sighelp_macros.svh`. UVM corpus: `` `uvm_error ``
(MSG active), a `$sformatf(` nested in it, and a multi-line
`` `uvm_info ``, all in `base/uvm_component.svh`.

Unit suite: 820 cases, 819 pass + 1 known gap (macro references).
Emacs suite: 240/240. UVM corpus: 398 assertions / 20 cases, all pass
(388 / 19 before; the new case adds 10). `--build-db`: 1 diagnostic,
15327 symbol rows (both unchanged), 553 macro rows (425 function-like),
16m38s, 6.96 GB max RSS. `files` grew from 141 to 163 rows and
`file_includes` from 140 to 162: the 22 new ones are all `define-only
headers (`uvm_macros.svh`, the `macros/*_defines.svh` files, and headers
such as `base/uvm_base.svh` whose only directive outside `include`s is
their include guard).

**Follow-up 2026-09-26: macro hover, definition, references and rename.**
- Schema v10 (`MIGRATION_V9_TO_V10`): `macros.body`, for hover.
  `findMacros` reads an attached schema-9 library with an empty body.
- `src/lsp/macro_resolution.{h,cpp}`: shared by all five providers.
  `macroNameAt` / `isMacroOccurrence` decide from the text alone
  (comments and strings blanked) whether a position is a macro name: an
  identifier directly after a backtick, unless it is a compiler-directive
  keyword (`` `define ``, `` `include ``, `` `timescale ``, ...), or the
  first operand of `` `define ``/`` `undef ``/`` `ifdef ``/`` `ifndef ``/
  `` `elsif ``. `pickMacro` (moved from `signature_help.cpp`) and
  `macroSignature` (`` `NAME(A, B = 1) ``). `blankCommentsAndStrings`
  moved from `symbol_resolution.cpp` into `symbol_utils` so both share it.
- Hover: `**Macro** `` `NAME(...) `` `, the body in a code block (cut at
  400 characters with `…` -- UVM bodies are whole class skeletons joined
  onto one line), and `defined at *path:line*`. The range is the name
  under the cursor.
- Definition: the picked `define's name.
- References (and so rename, which shares `findOccurrences`): every
  macro-shaped occurrence of the name in every file the DB knows; a
  `define recorded exactly there is the declaration. Macros are one
  namespace per compile unit, so there is no per-definition filtering
  (two unrelated same-named `define`s in different files are merged).
  Null when no `define of the name is recorded (command-line macros).
- Every one of these checks for a macro name first and never falls
  through to the symbol resolver, so an unknown macro is null. And a
  non-macro symbol's references now drop macro-shaped hits: with
  `parameter WIDTH` and `` `define WIDTH `` in one file, a `` `WIDTH ``
  use used to be counted among the parameter's references (it resolved
  as a bare `WIDTH`).
- Disclosed: a token-paste operand (`` a``NAME ``) reads as a macro use;
  a macro used inside a stringification (`` `"...`" ``) is inside a string
  and isn't found; workspace symbols don't list macros. **Workspace
  symbols done 2026-09-27:** `findMacrosByNamePrefix` (shares
  `queryMacros` with `findMacros`, attached library DBs included) feeds
  workspace/symbol; a macro is listed under its plain name, kind Constant,
  `containerName` `` `define ``. A query starting with a backtick matches
  macros only. Also fixed: prefix queries passed the prefix to `LIKE`
  unescaped, so `_` (in almost every SV name) was a one-character wildcard
  (`a_b` matched `aXb_top`); `likePrefixPattern` escapes `\`, `%`, `_`.
  Tests: unit (DB prefix + escaping, attached DB, provider), test_10, and
  a UVM corpus case (`uvm_info` at `uvm_message_defines.svh:155`).

Tests: `test_macro_resolution.cpp` (new: uses, the backtick itself,
directive operands, directive keywords, parameters and values in a define
body, comments, strings, `macroSignature`); hover (signature, body,
location and range; an object-like value; a cut body; a macro and a
same-named parameter; an unknown macro next to a same-named module);
definition (into an included header, a directive operand, the same-named
parameter still resolving to itself, a redefinition after `` `undef ``, an
unknown macro); references (the formerly `[!shouldfail]` `` `define ``
case, now passing and untagged; a header macro's uses, nested uses and
directive operands without the same-named localparam, with and without
the declaration; a localparam's references without the macro's uses);
rename (define, use and `` `ifdef `` operand, not the parameter); DB (the
v10 migration, `body` round trip, a schema-9 attached library). With the
provider hooks disabled, all 11 new provider cases fail. `test_41` (new):
hover, definition and references on `fixtures/macro_nav.sv`, whose macro
lives in the `define-only `fixtures/macro_nav.svh`, plus the same-named
parameter's references. UVM corpus: definition of `` `uvm_error `` into
`macros/uvm_message_defines.svh`, and its references across the corpus
(every hit is exactly `uvm_error`, never `uvm_error_begin`/`_context`).

Unit suite: 837 cases, all pass (no known gaps left). Emacs suite:
244/244. UVM corpus: 1031 assertions / 22 cases, all pass (398 / 20
before: +4 for the definition case, +629 for the references case, which
checks each of its 313 locations). References on `` `uvm_error ``: 313
locations in 17 ms (`get_name`: 318 in ~630 ms). `--build-db`: 1
diagnostic, 15327 symbol rows, 553 macro rows (509 with a non-empty body,
the rest include guards and flags), 163 files.

---

### 6.30 Scope-Aware Symbol Resolution for Hover, Definition, References and Rename

**Status:** step 1 (same-file wildcard import) implemented 2026-09-24;
step A (shared resolver), step B (hover, definition, references,
rename wired to it), step C (typedef / enum literal / struct member /
genvar recorded) and step D (out-of-class method bodies) implemented
2026-09-25; step D's UVM-corpus check passed 2026-09-26 (`ec4b557`). The
follow-ups below (constructors, typedef aliases, block scopes,
column-granular scopes, include context, forward typedefs and
declare-before-use, struct / interface / hierarchical receivers, ...) are
done through 2026-10-21. No disclosed limit is left open; the receiver
follow-up lists what it doesn't cover (modports, clocking blocks, upward
names), and its leftovers follow-up (2026-10-27) covers those but an
unnamed generate block's `genblk<n>` and a typedef's unpacked
dimensions.
Planned 2026-09-24. The failing cases are already
committed as `[!shouldfail]` tests (`ad85a28`).

**Motivation:** `HoverProvider`/`DefinitionProvider` resolve the bare word
under the cursor with `findSymbolsByName` + `pickBestSymbol` (same file
first, then declaration-like kind, then `path, line` order), and
`ReferencesProvider`/`RenameProvider` do a lexical whole-word search gated
only on the name existing *somewhere*. None of them looks at `::`, `.`,
imports, or the lexical scope. They are correct only when a name is
unique. §6.26/§6.27 already made signature help and completion
scope/type-aware. These four features are what's left, and they're the ones
users hit most.

The gap is pinned down by committed tests, each with a same-named decoy
a name-only lookup would pick and an exact file/line/column assertion:
- `tests/unit/lsp/test_definition_scoped.cpp`: 23 cases, 17
  `[!shouldfail]`:
  - `::`: `pkg_b::Item`, `pkg_b::make()`, `pkg_b::Item::stat()`,
    `Class::method()`, and `p::Shadowed` hijacked by a same-named class in the
    primary file
  - imports: `import pkg_b::*`, `import pkg_b::Item`, a bare call via a
    wildcard import
  - `.`: `obj.get()`, `obj.val`, an inherited method, `a.inner.get()`,
    `this.field`, `super.method()`
  - lexical: a signal in another module, a local variable shadowing a
    class field, an argument shadowing a module signal
- `tests/unit/lsp/test_references_scoped.cpp`: 27 cases, 9
  `[!shouldfail]`:
  - 4 scope cases (same-named signal/local/field/method elsewhere wrongly
    included)
  - 5 names never recorded as symbols (typedef, enum literal, struct
    member, genvar, `` `define ``), so references returns null
- `tests/integration/test_40_scoped_definition_references.sh`: real-client
  round trips for the cases that already pass. The fix must keep these
  green.

**Confirmed by reading the code / a probe DB, not assumed:**
- Every symbol row already carries its fully-qualified scope, and function/
  task locals and arguments are scoped to the function (`m2::f` for `int a`
  and `int t` in `function int f(int a); int t;`). Scope rows carry
  `end_line`. So lexical resolution needs no new data:
  `findSymbolsVisibleAt(path, line)` already returns the local scope chain
  innermost-first.
- `begin … end` blocks and generate blocks are **not** scopes (a variable in
  `initial begin int blk; end` is scoped to the module). Two same-named
  variables in sibling blocks of one module stay indistinguishable. This is a
  disclosed limit here, not fixed. (Fixed 2026-10-08: "Follow-up: block
  scopes".)
- Scope containment is **line-granular** (`scopeAtPosition(path, line)`).
  Two scopes opening on one physical line can't be told apart. The fixtures
  put each scope on its own line. Also disclosed, not fixed. (Fixed
  2026-10-08..13: "Follow-up: column-granular scopes".)
- **A second, independent gap:** `findSymbolsVisibleAt` never sees a
  wildcard-imported package declared *in the same file*. Part 1 (local
  scope chain) only covers the cursor's own chain; Part 2 (cross-file
  top-level + wildcard packages) filters `f.path != ?`; only Part 3
  (specific imports) has no path filter. So `package p; … endpackage
  import p::*; module top; X x;` can't see `p::X`. This affects completion
  today as well. The definition tests put the packages in a separate file
  and so didn't catch it. Add a failing test first, then fix: drop the path
  filter for the wildcard-package scopes only, keeping it for `""` so the
  file's own top-level rows aren't duplicated by Part 1.

  **Implemented 2026-09-24 (step 1).** Part 2's condition is now
  `(f.path != ? AND s.scope = '') OR (s.scope IN (<wildcard pkgs>) AND NOT
  (f.path = ? AND s.scope IN (<local chain>)))`. The wildcard arm has no
  path filter; the `NOT (...)` guard stops a package that is also on the
  cursor's own scope chain from returning its rows twice (cursor inside the
  imported package in its own file). The wildcard arm is omitted entirely
  when there are no wildcard imports. Part 3 (specific imports) already had
  no path filter and is unchanged. Tests, each confirmed failing before the
  fix:
  - `tests/unit/db/test_symbol_database.cpp`: the same-file package is
    visible exactly once; a same-file non-imported package stays excluded.
    A third case guards against duplicates when the cursor is inside the
    imported package; it passed before the fix too and is kept as a
    regression guard.
  - `tests/unit/db/test_compilation_controller.cpp`: the same case through
    a real compile.
  - `tests/integration/test_17_import_resolution.sh` + new fixture
    `fixtures/import_same_file.sv` (`sfwi_` prefix): completion includes
    the imported package's class and excludes the other package's class.
    The positive case was confirmed failing against a binary built without
    the fix.

  None of the `[!shouldfail]` scoped tests flip here (they keep their
  packages in a separate file). Unit suite: 730 cases, 704 pass + 26 known
  gaps. Emacs suite: 224/224.
- Out-of-class method bodies are recorded with the enclosing
  *package's* scope, not the class's. `function void Item::ext();` inside
  `pkg_b` gives Function `ext` scoped `pkg_b`, and its locals `pkg_b::ext`,
  so the class's members are invisible inside the body (already disclosed in
  §6.27). This is pervasive in UVM.
- Signature help already resolves `.` chains
  (`dotCompletionContext` → `resolveChain` → `SymbolDatabase::resolveMethod`,
  `parseDottedCallHeader`), and `Class::`/`pkg::` calls (`parseCallHeader`'s
  scope scan + `resolveMethod`). `membersAcrossChain` gives fields and
  methods across the `extends` chain.
- Named connections look like `.` but aren't member access:
  `.port(sig)` / `.P(8)` inside an instantiation's `( … )` or `#( … )`.
  `signature_help.cpp` already tells them apart (`isNamedConnectionParen`,
  `parseInstantiationHeader`). The committed references tests for ports and
  parameters (lexical, passing today) cover exactly this shape.

**Design sketch:**

*A. One shared resolver.* New `src/lsp/symbol_resolution.h/.cpp` (in
`svlsp_lib`):
`resolveSymbolAt(db, path, text, position) -> std::optional<Resolved>`,
with `Resolved { SymbolRow row; bool exact; }`. `exact=false` marks a
name-only fallback (below). Steps, on the identifier under the cursor:
1. **`::`-qualified** (`A::B::name`): scan the qualifier segments leftward.
   Resolve the first segment as a Package (by name), a visible Class (via
   step 4's lookup), or `$unit` (scope `""`). Then walk each later segment
   inside the previous scope. The final lookup is `findSymbolsInScope`,
   or `membersAcrossChain` when the scope is a class (inherited static
   members).
2. **`.` member access:** first rule out a named connection. If the `.`
   is preceded (ignoring whitespace) by `(` or `,` inside an instantiation's
   port or `#(` parameter list, resolve to the instantiated
   module/interface/program's Port or Parameter of that name
   (reuse/move `isNamedConnectionParen`/`parseInstantiationHeader` from
   `signature_help.cpp`). Otherwise call `dotCompletionContext` at the
   word's end (§6.27's trick) → `resolveChain` → `membersAcrossChain` on the
   receiver type → the field or method named `word`. `this`/`super` already
   work through `resolveFirstSegment`.
3. **Declaration under the cursor:** falls out of step 4. The declaring
   row is visible from its own line.
4. **Bare name:** walk `findSymbolsVisibleAt(path, line1)` innermost-first
   and take the first row whose name matches. Two extra rules:
   - when inside a class (`enclosingClassNameAt`), inherited members
     (`membersAcrossChain`) outrank everything outside the class chain;
   - an explicit specific import outranks a wildcard import (LRM 26.3).
5. **Fallback, `exact=false`:** if a `::`/`.` qualifier or receiver
   can't be understood at all, fall back to today's
   `findSymbolsByName` + `pickBestSymbol`. Cases: an unknown package or
   class, or a receiver whose type isn't a class — a struct, interface or
   virtual interface, a hierarchical instance path like `u_dut.sig`, or a
   Port-typed receiver. Same for a bare name nothing visible declares
   (e.g. a UVM class used without `import uvm_pkg::*`). This is a
   deliberate departure from §6.26's "fail closed": hover/definition on
   those shapes work by luck today, and dropping them would be a
   regression. But when the qualifier or receiver **is** understood and the
   name isn't found there, return null rather than guessing (§6.26's own
   rule, same reason).

**Implemented 2026-09-25 (step A).** `src/lsp/symbol_resolution.h/.cpp`
(in `svlsp_lib`): `resolveSymbolAt(db, path, text, line, character) ->
std::optional<ResolvedSymbol{row, exact}>`. The header comment documents
the shapes. Differences from the sketch above:
- Named connections also cover a called function/task's arguments
  (`f(.a(1))` → `f`'s Port) and `Mod #(..) inst (.p())`.
- A bare name followed by `::` only matches a Package or Class.
- Types are resolved **in the context of their own declaration**
  (the receiver's declaring file and line), so an imported or
  `pkg::`-qualified type means what it meant there, not at the cursor. A
  bare type name nothing visible declares still resolves if exactly one
  class in the DB has that name.
- The resolver scans a copy of the text with comments and string bodies
  blanked (same offsets). A cursor inside a comment or string resolves to
  nothing, which fixes the `wordAtPosition` comment/string bug for every
  provider that moves to the resolver. A comment between `)` and an
  instance name no longer breaks the backward scan.

Prerequisites the sketch didn't anticipate, each with its own tests:
1. **The compiler keeps type qualifiers** (`sv_tree_walker.cpp`:
   `packageScopeName`, `classTypeName`, `userTypeName`, both class
   `extends` sites). `pkg_b::Item x;` now records detail `pkg_b::Item`
   instead of `Item`; `extends base_p::Base` records `base_p::Base`; a
   nested class gives `p::Outer::Inner`; `$unit::T` is kept; `#(...)`
   parameter values are dropped. Before this, `pkg_a::Item` and
   `pkg_b::Item` receivers were indistinguishable.
2. `SymbolDatabase::baseClassChain` accepts a qualified name. It matches
   only a class whose scope equals the qualifier or ends with it on a `::`
   boundary (`Outer::Inner` written inside package `p` is scope
   `p::Outer`); `$unit` means top level.
3. `symbol_utils`: `splitLayers` and the new `firstTypeLayer` split
   layered details on a single `:` only, so `::` stays inside a layer.
   `completion.cpp`'s private `firstLayer` is replaced by
   `firstTypeLayer`. A new completion test shows a `pkg_b::Item` receiver
   now offers pkg_b's members (it offered pkg_a's before; confirmed
   failing without the compiler change).
4. **A pre-existing compiler bug, fixed.** A block's leading assignment
   statement (`function void f(); level = 2; …`) matched
   `data_declaration`'s implicit-type alternative and was recorded as a
   local Signal declaration at the use site, shadowing the real one in any
   scoped lookup. `isMisparsedAssignment` now skips a data_declaration
   with an implicit type and no `var`, signing or packed dimension (the
   LRM requires `var` for an implicit-typed data declaration). Two
   listener tests cover it; the first was confirmed failing before the
   fix.
5. `SymbolDatabase::importsForFile(path)` is public, so the resolver can
   rank a specific import above a wildcard one.
6. `isNamedConnectionParen`/`findEnclosingParen` moved from
   `signature_help.cpp` to `symbol_utils.h/.cpp` (shared, no behavior
   change).

Tests:
- `tests/unit/lsp/test_symbol_resolution.cpp` (`[resolution]`, 25
  cases): `::` (`pkg::Class`, `pkg::f`, `pkg::Class::static_method`,
  `Class::method`, the qualifier itself), specific and wildcard
  imports and their precedence, `.` (inherited member, chain, queue
  element, `this`/`super`), named port / parameter / argument
  connections, lexical shadowing, an inherited field used bare,
  declaration under the cursor, both fallbacks (`exact=false` and
  understood-but-missing → nullopt), comment/string cursors, and a type
  from an `` `include ``d file.
- `test_sv_listener.cpp`: 8 `[phase6.30]` cases (qualified type details,
  qualified `extends`, misparsed assignments).
- `test_symbol_database.cpp`: 4 `[chain][qualified]` cases plus
  `importsForFile`.
- `test_symbol_utils.cpp`: 2 `[layers]` cases.
- `test_completion.cpp`: the qualified-receiver case above.

No provider calls the resolver yet (that's step B), so no `[!shouldfail]`
test flips. Unit suite: 771 cases, 745 pass + 26 known gaps. Emacs suite:
224/224. UVM corpus: 487 assertions / 14 cases, all pass (505 before).
The drop is explained, not a lost check. Diffing the symbol tables of
the UVM `--build-db` output before and after step A: the only changes are
2514 phantom `Signal` rows removed (17312 → 14798 rows; every sampled one
is an assignment such as `common = uvm_domain::get_common_domain();`,
often right under the real `uvm_domain common;`) and 709 Signal details
that gained their qualifier (`uvm_report_object` →
`uvm_pkg::uvm_report_object`). 18 of the removed rows were visible at
`uvm_pkg` level, the exact set the empty-prefix completion case iterates
with one CHECK per item. `--build-db` still reports 1 diagnostic (the
known `data_type` ambiguity).

*B. Providers.*
- **Hover and definition:** call `resolveSymbolAt`, render `row`.
  `pickBestSymbol` stays as the fallback's tie-break only.
- **References:** resolve the cursor to `target`. If it's null, return
  null as today. Otherwise keep today's lexical candidate scan
  (`findIdentifierOccurrences` over `allFilePaths()`), then resolve each
  candidate occurrence and keep it if:
  - it resolves `exact` to the same row (compare by `id`), or
  - it resolves only by fallback (`exact=false`) and `target` is among
    that name's candidates.

  The second rule keeps uses we can't type-resolve (struct fields,
  hierarchical paths) instead of silently dropping real references.
  Over-inclusion there matches today's behavior; no new error. Declaration
  exclusion then uses `target` itself, not "any row with this name at this
  position".
- **Rename:** use exactly the filtered occurrence set from references
  (today `rename.cpp` has its own copy of the lexical scan). Rename is where
  a name-only match does real damage, since it edits the unrelated symbol too.

**Implemented 2026-09-25 (step B).**
- `HoverProvider`/`DefinitionProvider` call `resolveSymbolAt` and render
  its `row`; `wordAtPosition`/`findSymbolsByName` are gone from both. A
  cursor inside a comment or string now hovers/jumps to nothing.
  **Completion followed 2026-09-27:** `insideCommentOrString(text,
  offset)` (the same scanner as `blankCommentsAndStrings`, now shared)
  makes completion return null inside a comment or string. Nine Emacs
  fixtures and two library-attach unit tests had put their probes in
  `// probe: ...` comments (to keep the parser from reading them as
  declarations), so they relied on this bug. Their probes now sit in a
  never-defined `` `ifdef SVLSP_TEST_PROBES `` (the preprocessor drops
  them; completion reads the raw text); `//` became two spaces so columns
  are unchanged, and the fuzzy / chained / typedef probes moved down one
  to three lines. keyword_completion.sv keeps its comment probes: those
  tests complete at column 0, before the comment starts.
- New `resolveSymbolsAt(db, path, text, positions)` resolves many
  positions in one file with one comment/string-blanked copy of the text
  (references resolves every lexical hit; `resolveSymbolAt` re-blanks the
  whole file per call).
- `ReferencesProvider::findOccurrences` is the filtered occurrence set;
  `getReferences` and `RenameProvider::getRename` both use it, so rename
  edits exactly what references reports. Rules, differing from the sketch
  in three ways:
  - **Override families.** An exact hit is kept if it resolves to the
    target's row *or, for a class method, the same override family*
    (`overrideFamilyId`: the id of the same-named Function/Task in the
    topmost `extends` ancestor that declares one). Comparing plain row ids
    broke the committed references test for a virtual method: `d.run()`
    on a derived handle and `this.run()` in the derived class resolve to
    the override, not the base declaration, yet they are references to
    the method (and renaming the base without its overrides silently
    breaks overriding). Sibling overrides share the base's family; an
    unrelated class's same-named method doesn't. Fields keep the plain
    id rule (they shadow, not override).
  - The "`target` among the fallback's candidates" condition is always
    true (the candidates are every row with the target's own name), so it
    reduces to "keep every `exact=false` hit".
  - If the cursor itself only resolves by fallback, `target` is only a
    name-only guess, so no exact hit is dropped (the pre-step-B
    behavior). Hits resolving to nullopt are always dropped.
  - Declaration exclusion keeps the old rule ("a declaration row of this
    name sits exactly here"), applied to the filtered set, so an extern
    prototype and its out-of-class body both count as declarations.

Tests:
- The 17 definition and 4 scope-related references `[!shouldfail]` cases
  now pass; their tags are removed. The 5 "unrecorded" references cases
  stay `[!shouldfail]` (step C / §6.25).
- `test_hover.cpp`: `pkg_b::Item` with a `pkg_a::Item` decoy, and
  comment/string cursors → null (open-work item 1 in handoff.md). Both
  confirmed failing on the old hover.
- `test_rename.cpp`: two real-compile `[rename][scoped]` cases -- a
  same-named signal in another module is left alone; renaming a derived
  override also renames the base declaration, the `super.` call and a
  call through a derived handle, but not an unrelated class's same-named
  method. Both confirmed failing on the old lexical rename.
- `test_40_scoped_definition_references.sh`: `fixtures/defref_top.sv`
  gains an appended `defref_pkg_b` + `defref_top_b` that redeclare every
  name, so the original references cases also check decoy exclusion. 4 new
  definition cases, 2 new references cases, and a rename case that
  collects edit positions without applying them. 9 of the 18 cases fail
  against the step-A binary; all pass now.
- New `tests/uvm_corpus/test_references_uvm.cpp`, each expected set
  hand-checked against `grep -rnw`: `uvm_barrier::cancel` is exactly its
  declaration (the lexical search also returned `uvm_event_base::cancel`
  and `m_event.cancel()`, which dispatches through `uvm_event#(uvm_object)`
  to `uvm_event_base`); `uvm_event_base::cancel` is its declaration plus
  that call; `uvm_comparer::set_threshold` is its extern prototype plus
  the `uvm_comparer::set_threshold` out-of-class body, not
  `uvm_barrier`'s. Plus a timing case for `uvm_object::get_name`.

Unit suite: 775 cases, 770 pass + 5 known gaps. Emacs suite: 231/231.
UVM corpus: 493 assertions / 18 cases, all pass. **Timing** (release):
references on `uvm_object::get_name`, resolving every lexical hit across
the corpus, returns 304 locations in 321 ms. That's fast enough that the
per-request caches sketched under "Performance" below are not
implemented; revisit if a real workspace is slower.

*C. Record the missing kinds* (flips the 4 non-macro "unrecorded"
references tests; independent of A/B and can land separately). New
`ParseRecordKind`s, with no schema change since `kind` is a string column:
- `Typedef` (plain `typedef`). A forward `typedef class Foo;` must not
  become a definition target that outranks the real class.
- `EnumLiteral`, scoped like the enum's own declaration.
- `Member` for struct/union fields, scoped
  `<enclosing>::<typedef-or-variable name>`.
- `Genvar`.

Each needs a mapping in `symbolKindFor`/`completionKindFor` and a check of
what documentSymbol/workspace-symbol should show. Dot-resolution into a
struct type stays out of scope; the `s.refs_hi` use is kept by B's
fallback rule. Macros are §6.25/§6.29 part A, so the macro test stays
`[!shouldfail]` until that lands.

**Implemented 2026-09-25 (step C).** `sv_tree_walker.cpp`:
- `enterType_declaration` records a `Typedef` for `typedef <data_type>
  name;` (detail: the aliased named type via the new `dataTypeName`, e.g.
  `Item`; `userTypeName` now delegates to it) and for `typedef intf.T
  name;` (detail `T`). The forward form (`typedef [class|enum|struct|
  union|interface class] name;`) is not recorded.
- `enterEnum_name_declaration` records an `EnumLiteral` in the current
  scope; detail is the enum's typedef name when it has one.
- `enterStruct_union_member` records a `Member` per declarator, scoped
  `<current chain>::<owner>`. `structOwnerPath` gives the owner: the
  typedef name, the first variable of an inline `struct {...} v;`, or
  `<outer owner>::<member>` for a nested struct. Members of a struct type
  written anywhere else (a port or parameter type) aren't recorded. The
  owner scope is never on a cursor's lexical chain, so members never leak
  into bare-name lookup or completion; `s.hi` reaches the member through
  the resolver's name-only fallback (struct receivers stay out of scope).
  New helper `pushIdInScope` records with an explicit scope.
- `enterGenvar_declaration` and `enterGenvar_initialization` (only when
  written `for (genvar g = ...)`) record a `Genvar`.

LSP kinds: Typedef → TypeParameter, EnumLiteral → EnumMember, Member →
Field, Genvar → Variable (both `symbolKindFor` and `completionKindFor`).
documentSymbol is a flat list, so the new rows just appear with those
kinds; workspace/symbol likewise. Checked every kind-string comparison in
`src/`: the resolver's type lookups filter to Package/Class, so a visible
Typedef never stands in for a class, and `pickBestSymbol` ranks the new
kinds in its data-like tier.

Not done (possible follow-up): the resolver doesn't follow a Typedef to
the class it aliases, so `typedef Item alias_t; alias_t x; x.get()` still
resolves `get` by name only.

Tests (the definition, completion and `test_40` cases were confirmed
failing against the pre-step-C compiler/binary; the listener cases use
the new kinds and can't exist without them):
- `test_sv_listener.cpp`: 5 `[phase6.30]` cases (typedef + detail,
  forward typedef not recorded, enum literals incl. typedef'd enum, struct
  / nested struct / union members and their scopes, genvar declarations
  and inline loop genvars).
- The 4 non-macro "unrecorded" `[!shouldfail]` references cases pass;
  tags removed. The macro case stays tagged.
- `test_definition_scoped.cpp`: typedef / enum literal / genvar uses
  with same-named decoys in another module, and `s.member` via fallback.
- `test_completion.cpp`: typedef, enum literals and genvar are offered;
  struct members aren't offered as bare names.
- `test_symbol_utils.cpp`: the kind mappings.
- `test_40`: a `defref_kinds` module appended to the fixture; definition
  and references on a typedef and an enum literal (4 cases, all failing
  on the pre-step-C binary).

Unit suite: 784 cases, 783 pass + 1 known gap (macro). Emacs suite:
235/235. UVM corpus: 499 assertions / 18 cases, all pass (493 before; the
empty-prefix completion case runs one CHECK per item and now also sees the
new typedef/enum-literal rows). UVM `--build-db`: still 1 diagnostic;
14798 → 15327 rows (+310 Typedef, +189 EnumLiteral, +30 Member, no
genvars in UVM), and no recorded Typedef shares a name with a Class, so
UVM's many forward `typedef class …;` lines were all skipped.

*D. Out-of-class method bodies* (separable, but the UVM-corpus check
below depends on it). In `sv_tree_walker.cpp`, a
`function/task C::m(...)` body should push scope `…::C::m` (and resolve
`C` to its qualified class scope), so the body's locals and arguments
nest under the class and the class's members become visible. Then decide
whether the body's own Function row is recorded under the class, and how
it de-duplicates against the `extern` prototype row. `resolveMethod`
already picks the first of duplicates by same-file/earliest line (the
§6.22 corpus test relies on the prototype winning, so re-check that test).
This also closes the known §6.27 dotted-call gap
(`m_children[c].set_domain(...)`).

**Implemented 2026-09-25 (step D).**
- `sv_tree_walker.cpp`: `pushOutOfClassBody` handles a function/task body
  with a `class_scope`. The row goes in the class's qualified scope (the
  written qualifier relative to the current chain: `Outer::Inner` inside
  package `p` is `p::Outer::Inner`; leading segments that restate the
  enclosing frames are dropped), with `parent` = the class name. The
  body's scope frame is `C::m`, so its locals and arguments are scoped
  `p::C::m`. The exit listeners backpatch `endLine` by the frame's last
  segment.
- **Row de-duplication:** the body's Function/Task row is kept, next to
  the extern prototype, both in `p::C`. Every lookup that picks one takes
  the earliest (the prototype, which precedes its body): `memberInScope`,
  `resolveMethod`, and `lookupBare` at a class-level scope. So calls,
  dotted calls and the body's own `C::m` header all resolve to the
  prototype row, and references/rename treat them as one symbol.
  Bare-name completion dedupes candidates by (name, kind).
- **Parameters:** the prototype's and the body's Port rows now share scope
  `p::C::m`. New `SymbolDatabase::portsOf(scope)` returns ports in
  (file, line, column) order and stops at the first repeated name, so only
  the first declaration's (the prototype's, which carries any defaults)
  are used. Signature help and §6.23's missing-argument check use it; the
  resolver's named-argument lookup takes the first same-named port.
- **Enclosing class:** `SymbolDatabase::enclosingClassNameAt` and the
  resolver's `enclosingClassRow` fall back to the scope chain when no
  class's line range contains the position, so `this.`/`super.`, bare
  inherited members, signature help and the missing-argument check work
  inside out-of-class bodies.
- **Resolver `lookupBare`:** in a non-class scope, the nearest declaration
  at or before the cursor wins over the earliest, so an argument used in
  the body resolves to the body's own declaration, not the prototype's
  same-named one. At a class-level scope the class's own members are also
  looked up in any file, since a body may live in another file than its
  class.

Tests, each confirmed failing against the pre-step-D compiler (except the
two noted):
- `test_sv_listener.cpp`: 2 `[outofclass]` cases -- function body scope,
  parent, endLine, locals/arguments and the restored stack; task body,
  a nested `Outer::Inner::` qualifier and a top-level class.
- `test_definition_scoped.cpp`: inside a body with package-level decoys,
  a class field, a class method, `this.field`, an inherited field, a
  `super.` call and the body's own argument.
- `test_references_scoped.cpp`: a class field's references include the
  body's use and exclude a same-named package variable.
- `test_signature_help.cpp`: `m_children[c].set_domain(` inside the body,
  with the prototype's default and each parameter once.
- `test_completion.cpp`: a class field is offered inside the body; the
  extern method is listed once.
- `test_symbol_database.cpp`: `enclosingClassNameAt` inside a body, and
  `portsOf` (these use hand-built rows, so they test the DB changes
  alone).
- `test_compilation_controller.cpp`: the missing-argument check against an
  extern prototype's default, flagging each missing parameter once. It
  also passed before step D, via the flat fallback; kept as a regression
  guard against doubled ports.
- `test_40`: `defref_ooc_p` appended to the fixture; definition and
  references on a class field used inside an out-of-class body with a
  package-level decoy (both fail on the pre-step-D binary).
- UVM corpus: the `set_domain` signature-help case, which asserted null
  as a known gap, now asserts the real signature
  (`set_domain(uvm_domain domain, int hier = 1)`); new definition case for
  `m_children` (a `uvm_printer` field shares the name) and a bare
  `get_child(name)` call, both inside out-of-class bodies.

Unit suite: 793 cases, 792 pass + 1 known gap (macro). Emacs suite:
237/237. UVM corpus: 388 assertions / 19 cases, all pass (499 / 18
before). The new definition case adds 8 assertions and the `set_domain`
case goes from 1 to 6 (+13). The empty-prefix completion case checks
`sortText` per item, and its list went from 388 to 264 items (-124) because
of the (name, kind) dedup: exactly the 124 duplicate rows in the visible
scopes -- 116 prototype/body Function/Task pairs, 6 repeated
macro-expanded `uvm_pkg` Signals (`__tmp_rsrc__` x4 at one line,
`_local_report_object_` x4) and the `name`/`parent` Ports explained below.
`--build-db`: 1 diagnostic, 15327 symbol rows (unchanged: step D moves
rows' scopes, not their number), 17m23s, 6.96 GB max RSS.

**Found while checking the count (not fixed; pre-existing):** constructors
are never recorded -- the walker has no `class_constructor_declaration`
handler, in-class or out-of-class. So `function uvm_component::new(string
name, uvm_component parent)` has no Function row, and its arguments and
locals (`error_str`, `top`, `cs`, ...) are recorded in `uvm_pkg` scope,
where they are visible package-wide.

**Follow-up: constructors (2026-09-27).** Fixed.
- *Recording.* `enterClass_constructor_declaration` /
  `enterClass_constructor_prototype` record Function `new` exactly like a
  method: in the class's scope, with a `<class>::new` frame for the body
  (`pushOutOfClassBody` for `function C::new`). Arguments and locals
  now nest under it. `new` is a literal token, found by `newKeyword()`.
- *Found on the way, also fixed:* a declaration initialized with a
  constructor (`T x = new(...)`, `T x = new;`) or a dynamic-array `new[n]`
  was never recorded. `new(...)` isn't an `expression`, so ANTLR takes
  `variable_decl_assignment`'s `class_new` / `dynamic_array_new`
  alternatives, whose identifier sits under `class_variable_identifier` /
  `dynamic_array_variable_identifier`. The walker only read
  `variable_identifier()`. `declaredVariable()` reads all three, and the
  dynamic alternative's leading `[]` is tagged `$dynamic_array`.
- *Resolution by context, never by name.* A `new` row found by name
  would be an arbitrary class's constructor (the probe showed `x = new(1)`
  in class B hovering B's `new` although `x` is an A). The resolver's
  `resolveNew` handles `new` before every other shape:
  - a constructor's own declaration resolves to that class's constructor;
  - `super.new` resolves to the parent's own constructor;
  - `C::new` resolves to that class's constructor;
  - `lhs = new` / `T v = new` resolves to the class of `lhs`, re-read as a
    receiver chain by appending a `.` and reusing `dotCompletionContext` +
    `resolveReceiver`;
  - anything else (`new[n]`, `new obj`, `return new`, an argument) is
    nothing.

  Constructors are never inherited, so only the class's own `new` counts
  (`constructorIn`, earliest row, so the extern prototype wins over its
  body). `overrideFamilyId` makes each class's `new` its own family.
- *Providers.*
  - Signature help routes `new(` through the resolver: new feature,
    constructor signatures for `x = new(`, `T v = new(`, `super.new(`.
  - Completion drops Function `new` rows (`obj.new` isn't legal; the
    keyword is still offered).
  - Rename refuses a constructor with an InvalidParams error.
  - References returns the class's own declarations and the `new`s that
    construct it.
- *Verification.*
  - Unit: 862 cases, all passing.
  - Emacs: 248/248 (new `sighelp_ctor.sv` case in test_12; definition +
    references cases appended to `defref_top.sv` for test_40).
  - UVM corpus: 1018 assertions / 22 cases, all passing (1031 before). The
    −13 is the empty-prefix completion case, which checks each item: its
    list went 264 → 251. The dropped items were diffed against the old
    build and all 13 are constructor arguments/locals that used to leak
    into `uvm_component`/`uvm_pkg` scope: `name`, `parent`, `error_str`,
    `top`, `cs`, `bld`, `common`, `found`, `rp`, `rq`, `rsrc`, and the
    macro-expanded `__tmp_rsrc__` / `_local_report_object_`. Nothing was
    added.
  - `--build-db`: 1 diagnostic (unchanged), 15731 symbol rows (15327
    before; +404 = 318 constructor rows + 86 `T x = new` declarations now
    recorded), 553 macro rows, 163 files, 14m42s, 6.96 GB max RSS.
- *Not done:* `return new(...)` (would need the enclosing function's
  return type) and `new` passed as an argument get no constructor
  resolution. `super.` dot-completion doesn't offer `new`.

**Follow-up: typedef aliases and inherited completion (2026-09-27).**
Fixed.
- *Typedefs.* A Typedef that aliases a class is followed to the class in
  both chain resolvers:
  - `Resolver::resolveTypeName` (hover / definition / references /
    rename): after no Class matches, a Typedef found by the same lookup is
    resolved from its aliased type, in the typedef's own context. That
    covers receivers (`alias_t x; x.get()`) and `::` qualifiers
    (`uvm_config_int::set`). Chains of typedefs work; the existing depth
    guard stops loops.
  - `SymbolDatabase::baseClassChain` (completion, dotted / `::` signature
    help): a Typedef row continues the walk with its aliased type; the
    visited guard covers loops.

  `dataTypeName` already drops `#(...)`, so `typedef C#(int) c_t;` aliases
  `C`. Typedefs of structs, enums or built-ins have an empty detail and
  stop the walk.
- *Inherited members in bare-name completion.* Inside a class or an
  out-of-class body, completion appends the members of every `extends`
  ancestor (`enclosingClassNameAt` → `baseClassChain`) after the visible
  set. The (name, kind) dedup keeps the class's own member when it
  overrides one. Not filtered: an ancestor's `local` members (qualifiers
  aren't recorded) -- filtered since the class-member access follow-up.
- *Verification.*
  - Unit: 868 cases, all passing.
  - Emacs: 251/251 (typedef dot-completion in test_27, definition through
    a typedef receiver in test_40, inherited completion in test_16).
  - UVM corpus: 1106 assertions / 24 cases, all passing (1018 / 22
    before). +8 from two new definition cases: `uvm_config_int::set` (a
    typedef of `uvm_config_db#(uvm_bitstream_t)`) lands on
    `uvm_config_db::set`, and `super.new(name)` in `uvm_component::new`
    lands on `uvm_report_object`'s constructor. +80 from the empty-prefix
    completion case at `uvm_component`'s header: its list went 251 → 331,
    diffed; all 80 added items are `uvm_report_object` / `uvm_object`
    members (`get_name`, `print`, `uvm_report_info`, ...), none removed.
    Some are `local` in their class (`m_inst_count`), the limit above.

**Follow-up: the whole `::` qualifier of a call (2026-09-29).** Fixed.
- *Symptom.* Since the typedef-alias follow-up, the UVM `--build-db`
  reported a 2nd diagnostic (found during §6.31):
  `reg/uvm_reg_predictor.svh:141` "missing required argument 'parent' in
  call to 'create'" on `t = BUSTYPE::type_id::create("t");`, with
  `BUSTYPE` a type parameter.
- *Cause.* The walker's `extractCalleeScope` (and signature help's
  `parseCallHeader`) kept only the segment directly before the method name,
  so the call's qualifier was just `type_id`. Once `baseClassChain`
  followed `type_id` typedefs, its same-file tie-break picked
  `uvm_reg_predictor`'s own `type_id` (a `uvm_component_registry`, whose
  `create(name, parent, contxt="")` requires `parent`). Before, a typedef
  qualifier resolved to nothing and the check skipped the call. The same
  flaw made `SomeClass::type_id::create` land on whichever `type_id` the
  calling file declares first, not SomeClass's own.
- *Fix.* Keep the whole qualifier: `CallRecord::calleeScope` and
  `CallHeader::scope` are now `T::type_id` (whitespace around `::`
  dropped). `baseClassChain` already matches a qualified name by scope
  suffix, so `BUSTYPE::type_id` finds no `type_id` declared in a class
  `BUSTYPE` and fails closed, while `item::type_id` resolves item's own
  registry.
- *Not covered:* a bare `type_id::create(...)` in a file with several
  classes still uses the same-file tie-break rather than the enclosing
  class's own `type_id`.
- *Emacs coverage for multi-level `::`* (none existed before): test_39
  (`callargs_scoped.sv`: `C::type_id::`, `pkg::C::type_id::` and
  `BUSTYPE::type_id::` factory calls, exactly the two component-registry
  calls reported), test_12 (`sighelp_scoped.sv`: the same three shapes in
  signature help) and test_40 (`defref_top.sv`'s `defref_ml_*` section:
  definition on every segment of `pkg::C::method` and
  `pkg::C::type_id::method`, a same-named decoy package, and references).
  They found a resolver gap: a class-scoped typedef as a *middle* segment
  (`pkg::C::type_id::create`) wasn't followed -- definition on `type_id`
  was null, and `create` only resolved through the name-only fallback.
  `resolveQualifierScope` now follows a nested typedef to its class, and a
  word followed by `::` accepts a typedef when no package/class matches.
- *Verification.*
  - Unit: 917 cases, all passing (the UVM shape across two files and
    `Class::type_id::create` through the right class in
    test_compilation_controller; a signature-help case; the listener case
    now expects `T::type_id`, with and without spaces around `::`; a
    test_definition_scoped case for each segment of
    `pkg::C::type_id::create` against decoys declared first).
  - Emacs: 271/271 (+13).
  - UVM corpus: 1132 assertions / 28 cases, all passing (unchanged, also
    after the resolver fix; the `::` signature-help cases exercise the
    changed `parseCallHeader`).
  - `--build-db`: **1 diagnostic** again (`base/uvm_transaction.svh:443`
    only), 15731 symbol rows, 553 macro rows, 163 files, 960 symbol docs +
    30 macro docs, 4.50 MB; 14m15s, 6.96 GB max RSS.

**Follow-up: a typedef's aliased type resolved where the typedef is
declared, and shared helpers (2026-09-30).** Fixed.
- *Symptom (found in review).* `SymbolDatabase::baseClassChain` followed a
  class typedef by continuing with its `detail` as a bare name, found by
  name with a same-file tie-break. With `typedef Reg type_id;` in
  `tq_b::User` and another `Reg` in `tq_a` declared first in the same
  file, `tq_b::User::type_id::create(` got `tq_a`'s signature in signature
  help, and the missing-argument check resolved to the same wrong method
  (a missed diagnostic here; a false one when the signatures differ the
  other way). Go-to-definition was right: it uses `Resolver`.
- *Fix.* A bare aliased type is qualified with the innermost scope on the
  typedef's own scope chain that declares a class or typedef of that name
  (`$unit` for top level) before the walk continues; unchanged when
  nothing on the chain declares it.
- *Streamlining in the same change:* `SymbolDatabase::scopeChain(innermost)`
  (static) replaces the two copies in `findSymbolsVisibleAt` and
  `Resolver::scopeChain`; `SymbolDatabase::pickSameFilePreferred` (static,
  public) replaces `compilation_controller.cpp`'s identical `pickCallee`;
  `Resolver::classInScope` (a class, or a typedef followed to its class)
  replaces the same logic in `resolveTypeName` and `resolveQualifierScope`.
- *Left open:* signature help and the compile-time check still resolve
  `::` qualifiers through `baseClassChain`, not `Resolver` (see handoff).
- *Verification.* Unit: 919 cases, all passing (+2: the signature-help and
  compile-time cases above). Emacs: 271/271. UVM corpus: 1132 assertions /
  28 cases, all passing. `--build-db`: unchanged -- 1 diagnostic, 15731
  symbol rows, 553 macro rows, 163 files, 960 symbol docs + 30 macro docs,
  4.50 MB; 13m43s CPU, 6.96 GB max RSS.

**Follow-up: signature help resolves callees with `resolveSymbolAt`
(2026-09-30).** Done.
- *Why.* Signature help had its own callee resolution: `::`-qualified
  calls through `SymbolDatabase::resolveMethod`/`baseClassChain` (textual
  qualifier suffix match, same-file tie-break), bare calls through the
  enclosing class then a name-only search, dotted calls through
  `resolveChain` + `resolveMethod`. Hover and definition use `Resolver`,
  so the two could disagree on the same call. Two cases the old path got
  wrong: a bare `bi_make(` in a module that imports `bi_b::*` showed
  `bi_a::bi_make` (same file as `bi_b`'s, declared first), and `o.bd_get(`
  on an `Obj o;` typed through `import bd_b::*` showed `bd_a::Obj`'s.
- *Change.* `resolveCallName` resolves the call name with `resolveSymbolAt`
  and keeps only an exact Function/Task. A qualified or dotted call fails
  closed otherwise (§6.26); an unqualified call that nothing visible
  declares keeps the name-only fallback (and then the `$` system-task
  table). `parseDottedCallHeader` became `dottedCallName` (the name only);
  `CallHeader::scope` became `bool qualified`.
- *Left open:* the compile-time missing-argument check stays on
  `resolveMethod`/`baseClassChain` -- `svlsp_db` can't use `svlsp_lib`
  (done in the next follow-up).
- *Verification.* Unit: 921 cases, all passing (+2, both failing on the
  old path). Emacs: 271/271. UVM corpus: 1132 assertions / 28 cases, all
  passing (unchanged). `--build-db` not re-run: `svlsp_db` is unchanged.

**Follow-up: the missing-argument check resolves callees with
`resolveSymbolAt` (2026-10-01).** Done.
- *Why.* The compile-time check (§6.23) still had its own callee
  resolution: `resolveMethod` on the qualifier or the enclosing class,
  then a name-only search with a same-file tie-break. So it could disagree
  with hover, definition and signature help on the same call, e.g. a bare
  `ci_f(1)` in a module importing `ci_one::*` was checked against
  `ci_two::ci_f(int x, int y)` (declared first, flagging `y`), and the
  reverse case hid a real missing argument.
- *Change.* `svlsp_db` can't link `svlsp_lib`, so the resolver is
  injected: `CompilationController::setCalleeResolver(CalleeResolver)`,
  and `lsp/symbol_resolution.h`'s `resolveCallees` is the resolver the
  server, `--build-db` (`LibraryDbBuilder`) and the corpus fixture set.
  Unset, the check doesn't run. `resolveCallees` resolves each call at the
  callee name (new `CallRecord::nameLine`/`nameColumn`) with one
  `resolveSymbolsAt` per file, against the primary's `text` or an included
  file read from disk, and applies signature help's rule: an exact
  Function/Task is used; otherwise a qualified call fails closed and an
  unqualified one falls back to a name-only Function/Task search with the
  same-file tie-break. `SymbolDatabase::resolveMethod` had no callers left
  and is gone (with its 3 unit cases).
- *Behaviour change:* a call expanded from a macro isn't checked any more
  -- its recorded position is the macro use, where the callee name isn't
  in the source text, so it can't be resolved there (the old path checked
  it by name and reported it at the macro use).
- *Tests.* 5 unit cases in `test_compilation_controller.cpp`: import
  picks the imported function both ways (both fail on the old path),
  `pkg::`-qualified calls resolve in that package, a macro-expanded call
  isn't checked, no resolver -> no check.
- *Verification.* Unit: 930 cases, all passing (+5, -3 `resolveMethod`).
  Emacs: 271/271. UVM corpus: 1132 assertions / 28 cases, all passing
  (unchanged). `--build-db`: unchanged -- 1 diagnostic (the known
  `base/uvm_transaction.svh` parse error; UVM had no missing-argument
  diagnostics before either, so dropping macro-expanded calls changed
  nothing), 15731 symbol rows, 553 macro rows, 163 files, 960 + 30 docs,
  4.50 MB; 17.4 min, 7.0 GB RSS.
- *Emacs correction (2026-10-04).* The 271/271 above can't have run a
  current binary: test_39's multi-level `::` case fails on this commit in
  the debug (ASan) build. Not a resolver bug -- its fixture's compile
  takes ~2.7 s there (the callee check itself 18 ms, measured), and the
  test read diagnostics after a fixed `sit-for 2`. It now polls for them
  (up to 15 s); fixed with the access follow-up below.

**Follow-up: the missing-argument check fails closed (2026-11-03).** Done
(the open question raised 2026-10-08, decided by the user).
- *Why.* An unqualified call scoped resolution couldn't resolve exactly
  still fell back to any same-named Function/Task (same file first), so
  `f(1)` with no `f` in scope was checked against an unrelated `f` -- a
  false warning when the arities differ. Qualified calls already failed
  closed, and completion and rename never match by name.
- *Change.* `resolveCallees` keeps only the exact Function/Task
  `resolveSymbolsAt` gives; the `findSymbolsByName` /
  `pickSameFilePreferred` fallback is gone. Cost: a callee the resolver
  can't see (a missing import, a file not compiled yet) gets no check.
  Signature help keeps its own name-only fallback for unqualified calls --
  a hint, not a diagnostic.
- *Tests.* 2 unit cases (`[call-args]`): a function in a package that
  isn't imported and another class's method aren't checked (failed
  before); an imported package's function still is.
- *Verification.* Unit 1098/1098, Emacs 328/328 (test_39's
  missing-argument cases included), release build 0 warnings, UVM
  `--build-db` 0 diagnostics / 18737 symbols / 553 macros, as the corpus
  `uvm.db` (98.7 s, 2.97 GB). UVM had no missing-argument diagnostics, so
  the fallback never fired there.

**Follow-up: an ancestor's `local` members aren't offered by completion
(2026-10-04).** Done.
- *Why.* Bare-name completion inside a class appends every `extends`
  ancestor's members (typedef follow-up above), including the ones an
  ancestor declares `local`, which a subclass can't access (LRM 8.18).
  In UVM, e.g. `uvm_object`'s `m_inst_id` was offered in every
  component.
- *Recording (schema v13).* `symbols.access` ('local', 'protected' or
  ''), from `ParseRecord::access`. The walker's
  `enterClass_property`/`enterClass_method` read the item's
  `class_item_qualifier` (directly, or inside a `property_qualifier` /
  `method_qualifier`) and tag only the rows the item declares directly in
  the class's scope: its variables, or the method itself -- never a
  method's arguments or locals. An `extern local` prototype carries it;
  the out-of-class body row has none. Not recorded: the `const
  class_item_qualifier* data_type const_identifier` alternative (`const
  local int x = 1;`), which the walker doesn't record at all; `local
  const int x = 1;` goes through `data_declaration` and is.
- *Query.* `SymbolDatabase::localMemberNames(scope)`: names declared
  `local` directly in a class scope, across the main DB and every
  attached library DB (one built before v13 has no column and
  contributes none). By name, so an out-of-class body is excluded through
  its prototype.
- *Completion.* Each ancestor scope's rows are dropped when their name is
  in that scope's `localMemberNames`. The class's own `local` members are
  still offered (they come from the visible set, not the ancestor walk);
  `protected` members stay.
- *Not changed:* dot completion (`obj.`, `super.`) still offers
  `local`/`protected` members -- whether they're accessible depends on
  the cursor's class, not the receiver; hover/definition/references
  ignore access (correct: they resolve what is written).
- *Tests.* Unit (+5): walker qualifiers (`test_sv_listener.cpp`), v13
  migration (`test_database.cpp`), `localMemberNames` in the main DB and
  across attached v12/v13 library DBs (`test_symbol_database.cpp`), and
  completion in a derived class vs the base itself
  (`test_completion.cpp`). Emacs (+1): test_16, a new `icmpa_` section
  appended to `fixtures/inherited_completion.sv`.
- *Verification.* Unit: 935 cases, all passing. Emacs: 272/272 (with the
  test_39 polling fix). UVM corpus (2026-10-05): all 28 cases pass,
  1132 → 1125 assertions: the empty-prefix completion case at
  `uvm_component`'s header lost 7 items, 331 → 324 -- exactly the 7
  `local` members of its ancestors, `uvm_report_object` (`m_rh_set`,
  `m_rh_init`) and `uvm_object` (`m_pack`, `m_unpack_pre`,
  `m_unpack_post`, `m_leaf_name`, `m_inst_id`; `uvm_void` has none),
  checked against the sources and the new DB's `access` column. None
  is shadowed by a `uvm_component` member. `m_inst_count` is `static
  protected` and is still offered, correctly. The case now pins 324
  items, `m_inst_id` absent and `m_inst_count` present (+2 → 1127;
  the `[completion]` subset re-run with the pin passes, 337 assertions /
  4 cases).
  `--build-db` unchanged: 1 diagnostic, 15731 symbol rows (429
  `local`, 306 `protected`), 553 macro rows, 163 files, 960 symbol docs
  + 30 macro docs, 4505600 bytes, ~14 CPU min, 6.96 GB RSS.

**Follow-up: dot completion filters `local`/`protected` members by the
cursor's class (2026-10-05).** Done.
- *Why.* `obj.`, `this.`, `super.` and chained receivers offered every
  member of the receiver's class and its ancestors
  (`candidatesForResolvedType`), including ones the cursor can't access
  (LRM 8.18). E.g. `comp.` outside the class hierarchy offered
  `uvm_object`'s `m_inst_id`.
- *Rule.* For a member row in class scope `S` (one of the receiver's
  `baseClassChain` scopes), with the cursor's enclosing class scopes `E`
  (innermost first: the class, then any class it's nested in):
  - no qualifier → always offered;
  - `local` → offered iff `S ∈ E` (same class -- `other.m_x` inside `C`
    is legal for another instance of `C`; a nested class has its
    containing class's access rights, LRM 8.23);
  - `protected` → offered iff `S` is on `baseClassChain(e)` for some
    `e ∈ E`.
  Outside any class `E` is empty: public members only. Deliberately
  lenient on `protected` through a handle of a sibling type (tools
  differ; over-offering beats hiding a legal member).
- *Shadowing.* Filtered *after* the first-name-wins dedup: `obj.x` names
  the nearest `x` up the chain, so if that one is inaccessible no
  farther `x` is offered in its place. The randomize-family collision
  check uses the unfiltered names (an inaccessible `randomize` override
  still replaces the built-in).
- *Query.* `localMemberNames(scope)` became `memberAccess(scope)`: name →
  'local'/'protected' (qualified members only), same per-attached-DB
  v13 column check. Bare-name completion reads `local` from it.
- *Cursor classes.* `SymbolDatabase::enclosingClassScopesAt(path, line)`:
  qualified class scopes, innermost first, from
  `scopeChain(scopeAtPosition(...))` filtered to entries that are a
  Class row. `scopeAtPosition` already gives `p::C::m` inside an
  out-of-class body and `p::C` on a class header or between members, so
  no fallback was needed. A top-level class (scope "") is passed to
  `baseClassChain` as `$unit::C`, so it can't pick a same-named class
  elsewhere. Bare-name completion still uses `enclosingClassNameAt`.
- *Not changed:* hover/definition/references/signature help ignore
  access; there is no `::` scope completion yet (when there is, `C::`
  should apply the same rule).
- *Found:* a function/task argument wasn't a dot receiver -- fixed by
  the next follow-up.
- *Tests.* Unit (+2 cases): `enclosingClassScopesAt`
  (`test_symbol_database.cpp`: nested class, out-of-class body, a
  non-class scope), and dot completion (`test_completion.cpp`, compiled
  source: same class through another instance, a nested class, an
  out-of-class body, a subclass via `super.`/`this.`/a handle, a module,
  the shadowing case, `randomize` kept). The `localMemberNames` tests
  became `memberAccess` tests (attached v12/v13 library DBs). Emacs
  (+1): test_27, a `DotAcc*` section appended to
  `fixtures/dot_completion.sv`. UVM corpus (+1 case, pending): `this.`
  in `uvm_component::m_set_full_name`'s body and `comp.` in
  `uvm_port_base::new`.
- *Verification.* Unit: 937 cases, all passing. Emacs: 273/273 (debug
  build, rebuilt `svlsp`). UVM corpus (2026-10-06): passing, +1 case
  (+11 assertions).

**Follow-up: a function/task argument is a dot receiver (2026-10-05).**
Done.
- *Why.* `resolveFirstSegment` (completion) and `Resolver::typeOfRow`
  (hover/definition/references on `obj.member`) took only Signal/
  Parameter rows, so in `function void f(C obj); obj.` dot completion
  returned nothing and `obj.m` didn't resolve. UVM code is full of these
  (`phase.`, `parent.`).
- *Recording.* A Port's detail dropped its unpacked dimensions
  (`ref uvm_component children[$]` was `ref uvm_component`), so a queue
  argument looked like its element. `enterTf_port_item` now writes them,
  as written, into the suffix after `PARAM_DEFAULT_VALUE_SEP`, before any
  default: `ref C\x1F[$]`, `int\x1F[4] = '{...}`. Signature help labels
  show them (`ref uvm_component children[$]`). No schema change, but a
  library DB built before this has no dims on its Ports (a container
  argument from such a DB resolves as its element type until rebuilt).
  Module/ANSI ports are unchanged.
- *Reading.* `portHasDefault(detail)` (parse_record.h) replaces "has a
  separator" in the missing-argument check -- a separator alone no longer
  means a default. `portValueType(detail)` (symbol_utils) gives the
  Signal-style layered type: direction words (`input`/`output`/`inout`/
  `ref`/`const ref`/`var`), `#(...)` and packed dims dropped, string/event
  mapped to their tags, each `[...]` mapped to a container tag (`[$...]`
  queue, `[]` dynamic, `[*]` or a leading built-in type keyword assoc,
  anything else fixed -- the grammar's own reading of `[N]`). Both
  receiver paths use it. `displayDetail(row)` drops a Port's separator
  for hover, completion and document symbols, which showed the raw byte
  before (`int\x1F = 8`); now `int = 8`, `ref C[$]`.
- *Tests.* Unit (+5 cases): walker dims/default order and
  `portHasDefault` (`test_sv_listener.cpp`; the comma-shorthand case's
  `c[4]` now records `[4]`), `portValueType`/`displayDetail`
  (`test_symbol_utils.cpp`), completion on argument receivers (class,
  queue, indexed queue and fixed array, string, an out-of-class body;
  `test_completion.cpp`), hover through an argument and its display
  (`test_hover.cpp`). UVM corpus (+1 case, pending):
  `uvm_component::get_children`'s `children.` / `children[0].`. Emacs:
  the opt-in UVM test below (`phase.`, `kids.`, `kids[0].`).
- *Verification.* Unit: 942 cases, all passing. Emacs: 273/273, and the
  opt-in UVM test 13/13 (debug and release). UVM corpus (2026-10-06):
  1145 assertions / 30 cases, all passing (+1 case, +7). `--build-db`:
  unchanged counts; exactly 190 Port rows differ, each only by its new
  dimensions (`output string\x1F[$]`, `ref int\x1F[]`, ...), checked
  row by row; same size, 4505600 bytes. The rebuilt DB is installed as
  `<corpus>/uvm.db` and the UVM Emacs test passes 13/13 against it.

**Emacs test against the UVM library DB (2026-10-05).** Opt-in, for
library-scale behavior and profiling.
- `tests/integration/uvm_corpus/uvm_completion.sh` (+ `uvm_completion.el`
  helpers, `uvm_tb.sv` fixture), run by `make test-integration-uvm`. Not
  a `test_*.sh`, so the default suite doesn't pick it up. Needs a v13+
  UVM library DB: `SVLSP_UVM_DB`, default `$SVLSP_UVM_CORPUS_DIR/uvm.db`;
  skipped with the reason otherwise.
- Isolation: the fixture is copied into a temp dir with a generated
  `.svlsp.json` (`libraryDbs`) and added as its own workspace folder, so
  lsp-mode starts a separate svlsp for it -- library DBs attach to the
  server's one DB, and the rest of the suite shares one server. Probes
  are found by their text, so the fixture's lines can move.
- Covers (13 checks): library class by prefix and by fuzzy pattern,
  inherited members by prefix, an ancestor's protected vs local, empty
  prefix in a `uvm_component` subclass (1067 items), dot on an argument,
  a property, `super.`, a chained call, a queue argument and its
  element, and dot from a module (public members only).
- Profiling: each request's client-observed time and item count go to a
  log printed at the end (`SVLSP_UVM_PERF_LOG` keeps it);
  `SVLSP_BIN=$PWD/build/release/svlsp` profiles the release build
  (`emacs-test-daemon.sh` now honors an `SVLSP_BIN` override). Release,
  2026-10-05: initialize 853 ms (lsp-mode), library visible 874 ms,
  bare prefix 6-59 ms, empty prefix 361 ms / 1067 items, dot 5-114 ms
  (227-item class lists 68-114 ms). End to end, including lsp-mode's
  JSON handling; the server's own share is in the next section.

**Server-side request timing: `--log-requests` (2026-10-06).** Done.
- *Why.* The UVM Emacs test's times are client-observed, so they couldn't
  say whether a slow request was the server or lsp-mode.
- *What.* `svlsp --log-requests <path>` appends one line per request and
  compile: `[request] textDocument/completion /p/tb.sv:21:13 wait 0.001
  ms, run 3.712 ms`. `TimedLock` (`src/lsp/request_log.h`) replaces the
  handler's `lock_guard` on `m_dataMutex`: `wait` is the time to acquire
  it, `run` the time it's held; the line is written before unlocking, so
  the mutex serializes log writes from the debounce threads too. Covered:
  hover, definition, references, completion, completionItem/resolve,
  documentSymbol, workspace/symbol, rename, signatureHelp (positional
  ones log `path:line:char`), `compile` (didOpen/didChange/didSave) and
  `recompile` (an includer of a saved file). Not covered: the trivial
  store updates. Excluded from `run`: JSON (de)serialization and
  transport. Documented in docs/usage.md.
- *Harness.* `emacs-test-init.el`'s client takes `svlsp-test-server-args`
  (read when a server starts); the UVM test starts its own server with
  `--log-requests` and prints each request's server time next to the
  client's.
- *Finding (release, 2026-10-06).* The server's own completion time is
  2-7 ms for every probe, including the 1067-item empty prefix (5.6 ms);
  the first compile (project load + library attach) is 306 ms. The
  client-observed 50-364 ms is almost all serialization, transport and
  lsp-mode's JSON parsing, and grows with the item count (227 items ~70-115
  ms, 1067 items ~364 ms). So the next profiling target is the response
  size, not the queries: each DB item carries a `data` object (path, line,
  col, kind, scope) for `completionItem/resolve`; candidates are a compact
  `data` (a row id) and capping a large unfiltered list with
  `isIncomplete: true`. Measure the payload first.
- *Tests.* Unit (+2 cases, `test_request_log.cpp`): the line format with
  and without a position, unlocking, and no log = plain lock.
- *Verification.* Unit: 944 cases, all passing. Emacs: 273/273;
  `make test-integration-uvm` 13/13 (release). No corpus impact (server
  wiring only).

**Follow-up: the constructor and out-of-class completion gaps
(2026-10-06).** Done. Closes the small §6.30 follow-ups left open by
"constructors" and step D.
- *`return new`.* `resolveNew` resolves `return new(...)` to the
  constructor of the enclosing function's return type:
  `enclosingFunctionRow` takes the innermost function frame on the scope
  chain (`<parent>::<name>`, its first declaration, so an out-of-class
  body reads its extern prototype). It stops at the first frame: a task,
  a void function or a non-class return type gives nothing.
- *`new` as an argument.* After a '(' or ',', `argumentType` finds the
  call's '(' (`findEnclosingParen`), its callee (`connectionOwner`, which
  must resolve to a Function/Task, a constructor included, so
  `CxW w = new(new(4))` resolves the inner `new` to the class of `CxW`'s
  constructor's parameter) and the parameter, by `.name(` or by
  top-level comma count, then the parameter's type. Signature help
  routes `new(` through the resolver, so it gets these shapes too;
  references to a constructor now include them.
- *`super.` completion offers `new`*, only inside a constructor body
  (innermost scope `...::new`; `super.new` is legal nowhere else): the
  parent's own constructor row (so resolve gets its doc), else a plain
  item for the implicit constructor.
- *Bare-name completion in an out-of-class body in another file* now
  offers the class's own members. It appends the class's own scope
  (before its ancestors), found with `enclosingClassScopesAt` (qualified)
  instead of `enclosingClassNameAt` + a by-name `baseClassChain`. The
  (name, kind) dedup drops the duplicates where the class is in the
  cursor's file.
- *Still open (disclosed limits, kept):* `begin`/`end` and generate
  blocks aren't scopes (closed since, "Follow-up: block scopes" below),
  scope containment is line-granular (closed since, "Follow-up:
  column-granular scopes" below), and struct/interface/hierarchical
  receivers use the name-only fallback.
- *Tests.* Unit (+4 cases): `return new` (in-class, out-of-class body,
  void) and argument `new` (positional, named, a constructor's argument,
  an unknown callee) in `test_symbol_resolution.cpp`; `super.` in a
  constructor/method/implicit-constructor parent and a cross-file
  out-of-class body in `test_completion.cpp` (the older out-of-class case
  now also checks the inherited member it said wasn't offered). Emacs
  (+3): test_40 definition on `return new` and `take(new(1))` (a
  `defref_CtxUser` section appended to `defref_top.sv`; the constructor
  references case gains the `return new` site), test_27 `super.` in a
  constructor vs a method (`DotNewChild` appended to `dot_completion.sv`).
- *Verification.* Unit: 948 cases, all passing. Emacs: 276/276;
  `make test-integration-uvm` 13/13 (release, item counts unchanged).
  UVM corpus (2026-10-06): 1145 assertions / 30 cases, all passing
  (unchanged).

**Follow-up: block scopes (2026-10-08).** Done. Closes the first §6.30
disclosed limit: `begin`/`end` and generate blocks weren't scopes, and
for/foreach loop variables weren't recorded at all.
- *What is a scope.* A `begin`/`end` or `fork`/`join` block that is named
  or declares something (LRM 9.3.5; a leading `x = 1;` the grammar reads
  as a declaration doesn't count, `isMisparsedAssignment`); a generate
  block's `begin`/`end` form, always (27.5); a `for` loop that declares
  its variables and a `foreach` loop with index variables (12.7.1,
  12.7.3), whose scope holds the variables and the body.
- *How it is recorded.* New kind `Block` (`ParseRecordKind::Block`; no
  schema change, `kind` is text). Its name is the label, else
  `@<line>.<col>` of its first token (`begin`, `fork`, `for`,
  `foreach`), and its row spans the block (`end_line` from the context's
  stop token, no backpatch). Declarations inside are scoped under it:
  `m::f::@12.4`, `m::t::blk`, `m::g_on`. `for (int i = 0, j = 1; ...)`
  records `i` and `j` (Signal, detail the declared type); `foreach
  (a[i, j])` records `i` and `j` (Signal, no detail). An inline
  `for (genvar k = ...)` stays in the enclosing unit, as before.
- *How it is read.* `scopeAtPosition` includes Block rows, so the scope
  chain (`findSymbolsVisibleAt`, `Resolver::lookupBare`) has the block
  frames and a block's locals are visible only inside it -- no resolver
  change was needed. `scopeAtPosition(path, line, false)` skips them
  (`super.` completion's "inside a constructor" check), and
  `scopeKindAtPosition` never reports Block, so keyword legality inside a
  block follows the enclosing unit. Completion never offers a Block row;
  document and workspace symbols don't list them; hover and a workspace
  symbol's container read the scope through `displayScope`, which drops
  `@` segments (`in *m::f*`, a named block's label kept).
- *Found on the way.* The old "nearest preceding declaration" tie-break
  already told sibling blocks' locals apart when each use followed its
  own declaration; it failed for an outer local used after an inner
  block that shadows it (it picked the inner one), and loop variables
  had no declaration to land on. test_44's first case pins the shadowing
  shape.
- *Disclosed, not changed:* an unnamed block's name is positional, not
  the LRM's `genblk<n>`; hierarchical names into a block (`blk.x`,
  `g_on.s`, `gen[0].w`) still use the name-only fallback; containment is
  still line-granular, so a one-line `for (int i...) x += i;` scopes its
  whole line (closed since, "Follow-up: column-granular scopes" below);
  an inline genvar isn't scoped to its loop generate.
- *Tests.* Unit (+20 cases): walker records in `test_sv_listener.cpp`
  (9: sibling, empty, named, nested, for, assigning for, foreach,
  generate, leading assignment), resolution in
  `test_symbol_resolution.cpp` (5: sibling, shadowing, for/foreach, not
  visible after the block, `return new` inside a block), completion in
  `test_completion_visibility.cpp` (2) and `test_completion.cpp`
  (`super.` in a block in a constructor), hover, document symbols and
  workspace symbols (1 each). Emacs (+5): test_44
  (`fixtures/block_scopes.sv`): definition after a shadowing inner block,
  references of a block local and of a loop variable, rename of a loop
  variable, completion in a loop body. Against the pre-change binary 4
  of the 5 fail.
- *Verification.* Unit: 986 cases, all passing. Emacs: 285/285. UVM
  corpus: 1147 assertions / 30 cases, all passing; only the pinned symbol
  count moved, 15731 -> 18239. `--build-db`: +2508 rows -- 1872 Block (6
  named) and 636 loop variables; 1485 existing locals moved into a block's
  scope; no row lost; diagnostics, macros, files and docs unchanged (1 /
  553 / 163 / 960 + 30); 5.27 MB (was 4.51). The corpus `uvm.db` is rebuilt
  with it (`uvm.db.v14.bak` is the one before); `make test-integration-uvm`
  13/13, item counts unchanged.

**Follow-up: column-granular scopes (2026-10-08).** Done. Closes the last
§6.30 walker limit: scope containment was line-granular, so two scopes on
one line, or a use after a scope's end on its last line, couldn't be told
apart.
- *Schema v15.* `symbols.end_col` (0-based, just past the scope's last
  token; `ParseRecord::endCol`). 0 = unknown (a pre-v15 row), and such a
  scope spans its whole end line. Migration + test.
- *Walker.* `translatedEnd(stop)` gives the end line and column;
  `backpatchEndLine` became `backpatchEnd`; blocks set both at enter.
- *Reading.* `SrcPos {line, col}` (symbol_database.h) replaces the `int
  line` parameter of `scopeAtPosition`, `scopeKindAtPosition`,
  `findSymbolsVisibleAt`, `enclosingClassScopesAt` and
  `enclosingClassNameAt`. A scope contains a position from its row's
  (line, col) -- the name, label or keyword -- to (end_line, end_col)
  (`kContains` / `bindContains`). The resolver threads `SrcPos at`
  (`posAt(text, offset)`; `posOf(row)` for a declaration's own context)
  instead of `line1`; `closestBefore` compares columns too; completion's
  `resolveChain`, `resolveFirstSegment` and `isSuperInConstructor` take it.
  A consequence: on a class header, the text before the class name (`virtual
  class `) is in the enclosing scope, not the class.
- *Disclosed, not changed:* references keep a use that only the name-only
  fallback resolves (by design), so an argument named after `endfunction`
  on the same line is still listed by references. The features that fall
  back to a by-name match when scoped resolution fails are hover,
  definition and references (`Resolver::fallback`, `exact = false`) and
  the missing-argument diagnostic for an unqualified call
  (`resolveCallees`, `pickSameFilePreferred`; removed 2026-11-03, see
  "the missing-argument check fails closed"); completion never does.
- *Tests.* Old calls converted to `{N, 0}`; one `enclosingClassScopesAt`
  case moved onto the class name (column 0 is now outside). test_44
  checks the one-line scope end through completion.

**Follow-up: include context (2026-10-12/13).** Done. Found by the first
corpus run on column-granular scopes: in an included file (UVM's
`base/uvm_component.svh`), a position that no scope row of its own
contains got scope `""` -- nothing recorded where the file was included --
and `findSymbolsVisibleAt` took only the cursor's own file, so the rest of
`uvm_pkg` was never offered. Also found, pre-existing: opening or editing
an included file compiled it standalone with an empty scope stack,
rewriting its rows unscoped (`my_driver`, not `my_pkg::my_driver`) while it
was open. A first cut stored one `files.include_scope` per file; the
include-site model with a seeded standalone compile replaced it.
- *Schema v16.* Table `include_sites(primary_file_id, included_file_id,
  includer_file_id, line, scope)`, replaced per primary on every real
  recompile (like `file_includes`), and `diagnostics.severity` (1 error, 3
  information). The migration runs when `v < 16` or `include_sites` is
  missing.
- *Preprocessor.* `PreprocessorResult::includeSites` (`IncludeSite {file,
  includer, line}`, one per resolved `` `include ``);
  `define(const MacroRecord&)` seeds a full macro, function-like too,
  without reporting it.
- *Walker.* `SvTreeWalker::walk(..., initialScope)` pushes a seed scope's
  segments; `WalkResult::includeScopes` records each included file's scope:
  the scopes open when its first rule is entered, or, for a file with no
  tokens of its own (only `` `include ``s or `` `define ``s), the scopes
  open across its blank output lines -- the common prefix of the scope
  stacks at the tokens before and after them (`visitTerminal`,
  `scopeGapBefore`; the seed before the first token and after the last).
  Found by the `--build-db` check: UVM's wrapper files
  (`tlm1/uvm_tlm.svh`, `comps/uvm_comps.svh`, `dap/uvm_dap.svh`,
  `tlm2/uvm_tlm2.svh`, `dpi/uvm_dpi.svh`), included inside `package
  uvm_pkg`, got scope `''`, so opening one would have compiled the files
  it includes unscoped.
- *DB.* `replaceIncludeSites`; `includeSitesOf(path)` (main schema, then
  attached library DBs that have the table); `includeContextOf(path)`, the
  first site; `macrosOfUnit(site, excludePath)` (the primary and its
  `file_includes`, minus the file's own, so its include guard isn't
  pre-defined); `importsVisibleFrom(path)` (own imports plus each
  includer's, up to the primary). `scopeAtPosition` and
  `scopeKindAtPosition` fall back to the context's scope;
  `findSymbolsVisibleAt` and `Resolver::lookupBare` use
  `importsVisibleFrom`; `findSymbolsVisibleAt`'s new "Part 1b" adds a
  chain package's members from every other file.
- *Controller.* With an include context, `compile` seeds the preprocessor
  with `macrosOfUnit` and the walker with the site's scope (logged
  `[context]`), records this compile's sites, and writes a
  `context`-source Information diagnostic on line 1 when a file's sites
  disagree: "svlsp: `include'd in N different scopes: 'a' (x.sv:7), 'b'
  (y.sv:2); using 'a'". `buildDiagnostic` maps severity 3 to Information.
- *Disclosed, not changed:* rows are per file, so a file has one context
  (the first site by primary path -- arbitrary but deterministic; the
  diagnostic names it); seeded macros are the whole unit's, not only those
  defined before the `` `include ``; declare-before-use is ignored (done
  since: "Follow-up: forward typedefs and declare-before-use"); a file included mid-module-body still
  doesn't parse on its own; a file dropped by its includer keeps a stale
  published diagnostic in the client until it is compiled again (the DB
  row is cleared).
- *Tests.* Unit: 9 `[include-scope]` cases in
  `test_compilation_controller.cpp` (sites recorded; scope and kind
  outside own rows; another included file visible and resolving; the
  includer's import applies; a standalone compile keeps the scope and the
  includer's function-like macro; own include guard not seeded; the
  two-scope diagnostic, cleared when the sites agree again; a tokenless
  wrapper or macro file gets the scope around it, standalone too), plus
  migration and table cases in `test_database.cpp`. Emacs: test_45
  (`fixtures/incctx_*.sv[h]`): completion in an opened included file,
  definition of a macro-declared member, the two-scope diagnostic. UVM
  corpus: the empty-prefix case moved from the class header (line 59,
  column 0, now in the package) into the class body (line 60); a new
  package-level case pins that position; the `uvm_comp` prefix case now
  checks that every item fuzzy-matches and prefix matches rank first --
  21 non-prefix fuzzy matches from the rest of `uvm_pkg`
  (`uvm_port_component`, `UVM_TLM_COMPLETED`, ...) are now legitimately
  offered.
- *Verification (both follow-ups, 2026-10-15).* Unit: 1004 cases, all
  passing. Emacs: 292/292. UVM corpus: 1903 assertions / 31 cases, all
  passing (the in-class empty-prefix list 325 -> 1042: all of `uvm_pkg`
  is now visible, diffed against the new package-level case's 795 -- the
  same minus 7 keywords not legal in a class body, plus the class's 254
  own and inherited members). `--build-db`: schema v16; the 18239 symbol
  rows are identical apart from `end_col` (set on 5764 scopes); macros,
  docs, diagnostics and `file_includes` unchanged (553 / 960 + 30 / 1 /
  162); 166 files (+3: the tokenless wrappers `tlm1/uvm_tlm.svh`,
  `comps/uvm_comps.svh`, `tlm2/uvm_tlm2.svh` now have a site row); 165
  `include_sites` rows, 146 in `uvm_pkg` and 19 at file level (the
  macro files and `uvm_pkg.sv`); 5.31 MB. The corpus `uvm.db` is rebuilt
  with it (`uvm.db.blocks.bak` is the one before); `make
  test-integration-uvm` 13/13 (release).

**Follow-up: forward typedefs and declare-before-use (2026-10-15/16).**
Done. A forward `typedef class C;` was not recorded, so with no class C
compiled the name resolved to nothing; and every name in a scope was
visible on every line of it, so a local declared on line 9 was offered on
line 8, and all of `uvm_pkg` was offered at the top of the first included
file. Decisions (user, 2026-10-15): the forward typedef is a *fallback*
row; declare-before-use applies across the compilation unit's include
order, types included; it applies to completion and resolution, while
hover / definition / references still find a not-yet-declared name
through the name-only fallback (`exact = false`).
- *Walker.* `enterType_declaration`'s third alternative records a Typedef
  whose `detail` is the forward keyword(s): `class`, `interface class`,
  `enum`, `struct`, `union`, or `type` for a bare `typedef T;`. A real
  typedef's detail is a type name or `""`, never a keyword, so
  `isForwardTypedefDetail(detail)` (`parse_record.h`) /
  `isForwardTypedef(row)` (`symbol_database.h`) tell them apart. No schema
  change.
- *DB.* `includeSitesOfUnit(primary)`: every file a compile included with
  its first site, in recorded order (main schema, then attached library
  DBs for files not seen yet). `findSymbolsVisibleAt` ends with
  `keepDeclaredBefore`: the unit's primary is found by following include
  contexts up from the cursor's file; a position's key is the `` `include
  `` line of each file from the primary down, then (line, col), compared
  lexicographically (an include line sorts after everything else on that
  line of its includer). A Signal / Parameter / Typedef / Class /
  EnumLiteral / Genvar row whose scope is on the cursor's chain and is not
  a class on it (class members are order-independent; a method's locals
  are not exempt) is dropped when its name comes after the cursor --
  unless a forward typedef with the same (scope, name) is at or before the
  cursor. Exempt: functions and tasks, ports, modules / interfaces /
  programs / packages, blocks, members, imported rows (their scope is not
  on the chain) and rows in files outside the unit. Then a forward row is
  dropped wherever a non-forward row with its (scope, name) remains. The
  chain's classes are read from the rows already fetched. Caches
  (cleared by `clearIncludeCaches` in `replaceIncludeSites`,
  `resetAllFiles`, `attachLibraryDbs`): `includeSitesOf` /
  `includeSitesOfUnit` results per path, each file's unit primary, and a
  `UnitOrder` per primary (each file's key prefix, compared by
  `keyLessEq` without allocating). The filter marks rows and compacts
  once at the end, so its forward-row key sets hold `string_view`s into
  `rows`, and only names that some forward row has are looked up in
  them.
- *Consumers.* `resolveTypeName`, `classInScope` and `baseClassChain` never
  follow a forward row's detail (a visible forward row means its class
  isn't; resolution goes on to the name-only search). `pickBestSymbol`
  takes a forward row only when nothing else has the name. Hover shows
  `typedef class C`. Completion offers a forward row only when no other
  row has its name (`candidatesFromRows`), with the kind it declares
  (`completionKindFor(row)`: Class, Interface, Enum, Struct). Document and
  workspace symbols skip forward rows.
- *Disclosed.* A file with several include sites uses its first; a
  class whose out-of-class body lives in a file outside
  its package's unit is not recognised as a class on the chain (none in
  UVM).
- *Tests.* Unit: the walker case (all six forward forms, detail and
  position); 5 `[decl-before-use]` cases in
  `test_compilation_controller.cpp` (`includeSitesOfUnit`; a local after
  the cursor, class members and functions exempt, the declaration itself
  visible; module data, an imported package and another unit's top level
  exempt; a package class in a later included file hidden, visible after
  a forward typedef which then disappears, the forward row alone kept
  with no class; an included file compiled on its own keeps the unit's
  order); 3 resolver cases (a use after a forward typedef resolves to the
  later class; a forward typedef with no class is the declaration; a
  name declared after the use resolves by fallback); completion (later
  names not offered, the forward-declared class offered once as a
  Class); hover; document and workspace symbols. 18 dot-completion cases
  in `test_completion.cpp` recorded their receiver variable after the
  cursor on the same line (column 10, cursor at 4-8): it is now at
  column 2, where the fixture text writes it. Emacs: test_46
  (`fixtures/fwdtd_*`): completion in an included file (earlier local,
  forward-declared class once, not a later local or a later included
  file's class), definition across included files, document symbols.
- *Performance.* In-process A/B of references(`get_name`) on the UVM
  corpus (318 locations either way, filter off/on alternated 3x): the
  first cut 5.5 s -> 7.9 s (+45%); with the unit-order cache 3.73 ->
  4.37 s (+17%). Instrumenting the filter (2026-10-19) showed its own time
  (~893 ms in 1187 calls) exceeded the whole gap -- the dropped rows make
  the rest cheaper -- and most of it was a `std::set` of copied (scope,
  name) pairs for every non-forward row whenever a forward row was
  visible (always in `uvm_pkg`). With the marking rewrite above: 3.66 s
  -> 3.85 s (**+5%**), filter ~640 ms in 1187 calls
  (`build/release/tmpab_2026-10-19b.log`).
- *Verification (2026-10-16/19).* Unit **1016/1016** (debug); Emacs
  **295/295** (test_46 new); UVM corpus **1563 assertions / 31 cases**
  (`build/release/corpus_2026-10-19.log`; pins: symbols 18239 -> 18440,
  docs 960 -> 965, in-class empty prefix 1042 -> 714, package-level
  795 -> 467 -- the 328 dropped names were each checked to come after
  `base/uvm_component.svh:59` in include order, and all 201 forward rows
  have a real class in UVM). `--build-db`: **+201 Typedef rows, 18440
  symbols, 965 symbol docs**, every other table unchanged (1 diagnostic,
  166 files, 165 include_sites, 553 macros), 5.32 MB, 14 min / 6.9 GB
  RSS; corpus `uvm.db` swapped in (previous one `uvm.db.v16.bak`).
  `SVLSP_BIN=$PWD/build/release/svlsp make test-integration-uvm` **13/13**
  (probe-empty stays 1067: the probe file is outside the UVM unit, so
  library rows are exempt).

**Follow-up: struct, interface and hierarchical receivers (2026-10-21).**
Done. Closes the last §6.30 disclosed limit: `s.f` (struct), `vif.sig`
(virtual interface), `p.sig` (interface port), `u_sub.sig` (instance),
`blk.x` / `gen[0].w` (named block) and `top.u_sub.sig` (a design unit
named from the top) used the name-only fallback for hover / definition /
references / rename, and dot completion offered nothing after them.
Decisions (user, 2026-10-21): instances become symbol rows (new kind
`Instance`), and dot completion moves onto the same resolver in this
change.
- *Walker.* `recordInstantiations` also records an `Instance` per named
  instance: scope = the enclosing unit, detail = the instantiated type
  after a `$fixed_array:` per unpacked dimension (`sub u[2]()` ->
  `$fixed_array:sub`); its doc is the instantiation statement's.
  `dataTypeName` handles `virtual [interface] intf [#(...)] [.mp]` ->
  `intf` / `intf.mp` (so a virtual interface variable, typedef and member
  all record it; a function's return type goes through `returnTypeText`
  for the same reason). An ANSI `interface_port_header` port records its
  header text (`intf.mp`, `intf`, `interface`) -- before, only a modport-
  less `intf p` got a type, through `net_port_header`. A user-typed array
  that parses as a net declaration (`MyType arr[4];`, the bare
  `MyClass foo;` ambiguity) records its unpacked dimensions like
  `enterData_declaration` does (`$fixed_array:MyType`; it recorded
  `MyType`). No schema change.
- *Resolver.* `typeOfRow` returns a `ReceiverType` (header): `owner` is
  the row whose qualified scope holds the members -- a Class, a struct/
  union Typedef (detail `""` and Member rows of its own, `hasMembers`), a
  variable or member declared with an inline struct (its members are
  scoped under it; `struct {...} s[4]` after its dimensions are indexed
  away), an Interface/Module/Program, or a Block (its own owner, indexed
  or not for a generate loop); otherwise `builtin` is the remaining type
  text (a container, `$string`, `mailbox`, or a type that resolves to
  nothing). `resolveTypeName(..., valueType=true)` drops a `.modport`,
  returns a struct typedef (`followTypedef`), and resolves a name no
  class or typedef has to the top-level design unit of that name.
  `KindFilter::Value` (what a `.` can follow) adds Member, Instance,
  Block and the design units. `resolveReceiver` returns the owner; the
  member lookup is unchanged (`memberInScope`: a class's chain, else the
  owner's scope). A name exactly at a recorded declaration's position
  resolves to that row when no lexical chain reaches it (a struct
  member's own declaration resolved by fallback, so references on it kept
  every same-named hit).
- *Completion.* `getCompletion` calls `resolveReceiverType` (the
  resolver's chain walk, exported) instead of `resolveChain`: a non-class
  owner offers its scope's rows (`candidatesFromRows`), a class owner goes
  through `candidatesForResolvedType` by its qualified name (`$unit::C`
  for a top-level class, so `baseClassChain` can't pick a same-named
  class elsewhere), and `builtin` goes through it as before (container
  methods, `mailbox`, or a by-name class lookup). `resolveChain`,
  `resolveFirstSegment`, `resolveMemberSegment` and `membersAcrossChain`
  are gone; `splitLayers` / `isContainerDimensionTag` are exported.
- *Disclosed.* Modports and clocking blocks aren't recorded, so `vif.cb`
  resolves to nothing (an understood receiver without the member) and
  `vif.cb.sig` falls back by name; the same for an unnamed generate
  block's `genblk<n>`. Completion after a module receiver doesn't offer
  its named blocks (`candidatesFromRows` skips every Block). Upward
  hierarchical names (`$root`, a parent instance) aren't resolved. A
  typedef's unpacked dimensions (`typedef T arr_t[4];`) still aren't
  recorded.
- *Tests.* Unit: 4 walker cases (`[receivers]`: instances incl. arrays and
  comma lists, virtual interface detail incl. typedef / return type /
  array, interface port headers, net-declared user-type arrays; the
  §6.28 case that pinned an interface port's `""` detail now expects
  `my_if.mp`); 6 resolver cases replacing the "struct / instance
  receivers fall back" case (struct incl. nested, alias, inline, array,
  class member; interface via instance, virtual interface, array, port,
  class member; instances, named and generate blocks, a module path; an
  instance name; an understood struct without the member is nothing; an
  unknown receiver still falls back); 3 references cases (two
  same-shaped structs, an interface signal through instance / virtual
  interface / port with another interface's decoys, an instance's
  references incl. `top.inst`); completion (struct, nested, array
  element, instance, virtual interface, interface port, module instance,
  named block, and an array's own methods); `symbolKindFor` /
  `completionKindFor("Instance")`. Emacs: test_47 (`fixtures/
  rcvr_top.sv`): definition through each receiver shape and on an
  instance name, references on a struct member, completion after a
  virtual interface, a struct and a module instance.
- *Verification (2026-10-21/22).* Unit **1029/1029** (debug and release);
  Emacs **305/305** (test_47 new); UVM corpus **1563 / 31 cases**, no pin
  moved (references(`get_name`) 3.82 s, was 3.85 s); `--build-db`
  identical in every table (18440 symbols, 553 macros, 965 docs, 165
  include_sites, 1 diagnostic; 14 min / 6.96 GB) -- UVM has no
  modules, interfaces, programs or virtual interfaces, so no `Instance`
  rows and no changed details; the corpus `uvm.db` was kept as is;
  `make test-integration-uvm` 13/13.

**Follow-up: the receivers' leftovers (2026-10-27).** Done. Closes the
disclosed limits above except an unnamed generate block's `genblk<n>`
and a typedef's unpacked dimensions. Decisions (user, 2026-10-27): new
kinds for modports and clocking blocks; a modport-typed handle offers only
what the modport exposes; upward names are `$root` only (no instance-tree
search).
- *Named blocks after a module receiver* (b66bd5d). `candidatesFromRows`
  takes `namedBlocks`: dot completion on a module / interface / block
  owner offers its named Block rows (CompletionItemKind Module); unnamed
  ones ("@<line>.<col>") and bare completion are unchanged.
- *Modports and clocking blocks* (0eb00f2). New kinds `Modport` (SymbolKind
  Interface, CompletionItemKind Interface) and `Clocking` (Event / Event),
  recorded in their interface or module with their members listed in
  `detail`: "<direction> <name>, ..." -- input/output/inout/ref, import/
  export for a task or function, `clocking` for a modport's clocking block;
  a clockvar sampled both ways is `inout`. An unnamed clocking block is
  skipped. The members are *not* rows: they are views of the enclosing
  scope (`isView`). `Resolver::memberOf(owner, name)` takes a view's
  member only if the view lists it and finds it in the scope the view is
  declared in, so `vif.cb.data`, `vmp.data` and `u_if.mp.drive()` resolve
  to the interface's own signal / task, and references / rename of the
  signal include the modport and clocking lists and every use through a
  view (a clockvar row of its own would have split them). `typeOfRow`
  makes a view its own owner; `KindFilter::Value` includes both;
  `resolveTypeName(..., valueType=true)` resolves `intf.mp` to its Modport
  row (the interface when there is none, e.g. a library DB built before).
  Completion on a view owner offers `viewMembers` (each listed name's row
  in the enclosing scope). An unlisted member through a modport resolves
  to nothing (an understood receiver without the member).
- *`$root`.* A lone `$root` receiver is `ReceiverType{nullopt, "$root"}`;
  the next segment resolves only as a top-level design unit
  (`Resolver::rootMember`), and on that segment itself exactly (hover /
  definition on `top` in `$root.top.u.sig`). Completion after `$root.`
  offers `topLevelDesignUnits`. A module name used upward (`top.u.sig`)
  already resolved.
- *Tests.* Unit: walker ("modports and clocking blocks are recorded with
  their member lists"), resolver (clocking view, modport view incl.
  unlisted members and the modport's own list, `$root` paths), references
  (an interface signal through modports and clocking blocks), completion
  (named blocks after a module / block receiver, modport / clocking views,
  `$root.`). Emacs: test_47 gains completion after a module instance
  offering its named blocks (fails on the binary before); new test_49
  (`fixtures/views_root.sv`, decoys declared first): definition through a
  clocking block, a modport-typed handle and a `$root` path, hover on a
  clocking block, completion after a modport-typed handle and after
  `$root.` (5 of 7 fail on the binary before; the other two already
  resolved).
- *Verification (2026-10-27).* Unit **1067/1067**; Emacs **318/318**;
  UVM corpus 1563 / 31 (log `build/release/corpus_2026-10-27.log`);
  `--build-db` identical (18441 symbols, same kinds, 0 diagnostics -- UVM
  has no modports or clocking blocks; corpus `uvm.db` kept); `make
  test-integration-uvm` 15/15; `make perf-check` small / uvm no
  regression on AC (on battery, 800 MHz, the binary without the change
  measured the same ~1.8x on several uvm rows).

**Ordering:** wildcard-import same-file fix (with its own test, done) → A → B
(hover/definition first, then references + rename) → C → D. After each
step, remove the `[!shouldfail]` tag from every test that now passes:
Catch2 reports a `[!shouldfail]` test that passes as a failure, so each flip
is forced, not optional.

**Performance:** references now resolves every lexical hit instead of just
listing it. That's one visible-set query and possibly a chain resolution
per occurrence. For a common name across the UVM corpus (`get`, `name`)
that's thousands of resolutions. Cache per request:
- the visible set per `(path, line1)`
- the scope chain per `(path, line1)`
- resolved receiver types per `(path, line1, chain text)`

Measure on the UVM corpus (release build) before and after, and record
the numbers here. If it's still too slow, resolve only occurrences whose
file contains a declaration or import that could reach `target`.

**Verification plan:**
- every `[!shouldfail]` in the two scoped test files flips (except the
  macro case), tags removed;
- new unit cases: the same-file wildcard import; specific-over-wildcard
  import precedence; an inherited field used bare inside a derived class; a
  named port / `#(.P())` connection resolving to the module's Port /
  Parameter; the fallback path (struct field, hierarchical `u_dut.sig`)
  still returning today's answer; `this.`/`super.` inside an out-of-class
  body (D);
- existing hover/definition/references/rename unit tests unchanged;
- `test_40` gains the `pkg_b` decoy cases (appended to the end of
  `fixtures/defref_top.sv` so existing positions stay valid) plus a rename
  round trip;
- UVM corpus: definition/hover on a method called from an out-of-class
  body, and references on a commonly-overloaded method name (e.g. a class's
  own `get`), checked against a hand-verified count, not just non-null.
  Record the timing.

**Out of scope:**
- block-level (`begin`/`end`, generate block) scopes;
- column-granular scope containment;
- hierarchical references (`top.u0.sig`) and interface/virtual-interface
  member resolution — these use the fallback (done since, "Follow-up:
  struct, interface and hierarchical receivers");
- `bind`;
- references into attached library DBs beyond what `allFilePaths()`
  already covers;
- macros (§6.25/§6.29).

---

### 6.31 Doc Comments on Declarations (Hover, Signature Help, Completion)

**Status:** done 2026-09-28 (planned 2026-09-27). Implementation notes,
the user-requested space measurement and the `docComments` switch are in
"Implementation" at the end of this section.

**Goal:** a comment block directly above a declaration (no blank line in
between) is recorded as that declaration's docstring, for modules,
interfaces, programs, packages, classes, functions, tasks, ports,
parameters, signals/fields, typedefs, enum literals, struct members and
`` `define``s. Hover, signature help and completion show it.

**Research findings:**
- The lexer puts `ONE_LINE_COMMENT`, `BLOCK_COMMENT` and `WHITE_SPACE` on
  the HIDDEN channel (`grammar/Sv.g4:3786-3788`), and the preprocessor
  keeps comments in its output, so `SvTreeWalker`'s `m_tokens` has them.
- The preprocessor emits a blank line for every directive and every line
  of an inactive `` `ifdef `` branch, and `m_sourceMap` maps each output
  line to its original (file, line).
- The user's code documents methods directly above, with qualifiers
  before the keyword (`// put all policy's you want` above
  `pure virtual function void put_policy(...)`, `policy_api.sv`).
- UVM mostly puts a `// @uvm-ieee 1800.2-2020 auto 13.1.3.3` tag directly
  above and the real doc one blank line higher. Across UVM's
  class/function/task/module/interface/package/typedef lines: 669 have a
  real doc directly above, 1607 only a tag (748 of those with a doc one
  blank line up), 2476 nothing.

**Decisions (confirmed):**
- *Strict adjacency.* Only a comment block whose last line is the line
  directly above the declaration counts. A block that is nothing but tag
  lines (`@uvm-ieee ...`) or separator lines (`//----`, `//====`) is no
  doc; there is no skipping over a blank line.
- *Trailing fallback.* When nothing is above, a comment after the
  declaration on its own line (`int count; // number of items`,
  `input clk, // main clock`) is the doc.
- *First round covers* hover, signature help, completion (via
  `completionItem/resolve`) and macros.

**Extraction rules (walker):**
1. Anchor: the declaration's first token, i.e. the listener ctx's start
   token moved left over default-channel tokens on the same line (so
   `pure virtual`, `protected`, `extern`, `local`, `static` and
   attributes on that line are included). Two declarations on one line
   (`int a; int b;`) share the doc above; accepted.
2. Walk the hidden tokens left of the anchor. Collect comment tokens that
   are each the first non-whitespace on their original line, whose
   original lines are consecutive and in the anchor's file, the last one
   ending on the anchor's original line - 1. Contiguity is checked on
   `m_sourceMap` (file, line), so a blank line, a directive, an inactive
   `` `ifdef `` or an `` `include `` boundary breaks it. A comment that
   follows code on its line (a trailing comment of the previous
   declaration) stops the walk.
3. Trailing fallback: the first comment token after the declaration's
   last token on the same original line (for a port or enum literal, after
   the following `,`).
4. Cleanup: strip `//`, `///`, `/*`, `/**`, `*/` and a leading ` * `;
   drop separator lines and tag-only lines; dedent; keep line breaks;
   trim leading/trailing empty lines. An empty result is no doc.
5. Macros: `SvPreprocessor` records the doc of each `` `define `` from the
   raw lines above it in the same file (same rules, text-based), and
   the trailing comment already split off the define line as fallback.

**Storage (schema v11):**
- New table `symbol_docs(file_id, line, col, doc)`, replaced per file
  with the symbols, keyed by position (not symbol id, which collides
  across attached DBs). `ParseRecord` gains `doc`; `replaceSymbols`
  writes the non-empty ones.
- `SymbolDatabase::docFor(const SymbolRow&)`: looks up (path, line, col)
  in the main schema and every attached library DB that has the table (a
  library built before v11 has no docs until rebuilt).
- `macros.doc` column (the `macros.body` precedent: an attached DB
  without it reads as empty). `MacroRow` gains `doc`.
- Not a column on `symbols`: `findSymbolsVisibleAt` loads hundreds of
  rows per completion request and every symbol projection (4 places)
  would change.

**Providers:**
- Hover: doc rendered under the existing header (plain paragraphs, line
  breaks kept). For a method, the resolver lands on the extern
  prototype; if the prototype has no doc, use the out-of-class body's.
- Signature help: `SignatureInformation.documentation` for functions,
  tasks, constructors, modules/interfaces/programs and macros (the field
  is already set for system tasks and keywords).
- Completion: advertise `resolveProvider`; items carry enough `data`
  (path, line, col or macro name) for `completionItem/resolve` to fill
  `documentation`. No doc fetched for the whole list.

**Verification plan:**
- Unit (walker): doc directly above; blank line between (none); trailing
  comment of the previous line not taken; qualifiers before the keyword;
  block comment and `/** */`; `` `ifdef``/`` `define`` line between
  (none); comment at the end of an `` `include``d file not attached to the
  includer's next declaration; ports, enum literals, class fields,
  typedefs; trailing fallback; tag-only and separator-only blocks (none);
  cleanup output.
- Unit (DB): round trip, replace on recompile, attached library with and
  without the table, schema migration v10 → v11.
- Unit (providers): hover, signature help, completion resolve, macro doc,
  prototype/body fallback.
- Emacs: hover and signature help on a documented fixture; completion
  resolve.
- UVM corpus: count of recorded docs, and a spot check (e.g. a method
  with a real doc directly above, and a `@uvm-ieee`-only one with none).
  `--build-db` time and size before/after.

**Out of scope:** NaturalDocs formatting (`//|` example blocks as code,
`~arg~` emphasis), skipping blank lines, docs in workspace/document
symbols.

**Implementation (2026-09-28):**
- `src/compiler/doc_comment.{h,cpp}`: `cleanDocComment` (rule 4). Tag
  lines are those starting `@uvm` (`@uvm-ieee`, `@uvm-accellera`,
  `@uvm-compat`, ... -- all UVM uses); separator lines are 3+ characters
  of `-=*/#~_+`.
- Walker (`SvRecordListener::docFor`, called from `pushIdInScope`, which
  now takes the declaration ctx): the anchor moves left over same-line
  tokens but stops at `;` `,` `(` `)` `{` `}` `begin` `fork` `join*` and
  `end*`. So `f(int a, int b)` on one line gives the arguments no doc
  (never the function's), and in `int a; int b;` only `a` gets the doc
  above -- stricter than the "share it" the plan accepted. The trailing
  fallback applies only when the declaration's ctx ends on its first line
  (a leaf, or a prototype), so `endfunction // name` is never a doc.
- Preprocessor: `macroDocAbove` on the raw lines of the defining file; the
  trailing `//` of a single-line `define as fallback.
- Schema v11 as planned; `symbol_docs` is `WITHOUT ROWID` with primary key
  (file_id, line, col), written by `replaceSymbols`.
- Providers: `symbolDoc` (symbol_utils) does the prototype/body fallback
  both ways; `docMarkdown` turns single line breaks into hard breaks.
  Signature help also sets each parameter's `documentation` from its Port
  doc. Completion items carry `data` {path, line, col, kind, scope};
  `CompletionProvider::resolve` handles `completionItem/resolve`.
- **Switch (user request):** `initializationOptions.svlsp.docComments:
  false` and `svlsp --build-db ... --no-doc-comments`, both through
  `CompilationController::setCollectDocs` (the walker skips extraction;
  macro docs are cleared). For `--build-db` the setting is appended to the
  recorded build version (`"<git> (no doc comments)"`), so switching it
  forces a full rebuild instead of keeping cached files' docs. The live
  server's lazy `libraryDbSources` builds always collect docs.
- **Space (UVM `--build-db`, user request):** 960 symbol docs (132 KB of
  text) + 30 macro docs (2.3 KB). File 4,497,408 B with docs vs 4,300,800
  B with `--no-doc-comments` (+192 KB, +4.6%; after VACUUM 4.09 MB vs 3.90
  MB, +4.8%). Symbols/macros/files unchanged (15731 / 553 / 163). Peak RSS
  identical (6.96 GB); wall time 14:48 with docs vs 18:30 without -- noise,
  no measurable extraction cost.
- Both builds report **2** diagnostics, not the 1 recorded since §6.30 step
  D: the extra one is `reg/uvm_reg_predictor.svh:141` "missing required
  argument 'parent' in call to 'create'" (`BUSTYPE::type_id::create("t")`).
  Present with and without docs, so not this section's; most likely from
  the typedef-alias follow-up (5870b3a), whose write-up didn't re-run
  `--build-db`. Fixed since (§6.30, "Follow-up: the whole `::` qualifier
  of a call").
- A test fixture's file-header comment directly above its class became the
  class's doc (`kind_tiebreak/zzz_class_decl.sv`, whose comment mentions
  "Signal", which test_26 forbids in the hover); a blank line now separates
  them.

### 6.32 Negative Completion Visibility and Scoped Imports

**Status:** done 2026-10-06. Requested before the completion-size work:
negative tests proving bare-name completion offers a function, task, class
or package item only where the LRM makes it visible, and that a class /
function / task is offered as a declaration only where it may be declared.

**Rules pinned** (`tests/unit/lsp/test_completion_visibility.cpp`, every
case with an empty prefix so the whole list is checked):
- A package keeps its items to itself (26.2-26.6): visible inside the
  package, or through `import p::*` / `import p::item` (that item only);
  a plain import isn't transitive; `export p::item` re-exports only that
  item. Same in another file.
- An import applies only inside the unit it is written in (module,
  package, program, function); a compilation-unit import applies to the
  units after it.
- A class's members are never bare names outside the class and its
  subclasses; a module's functions, tasks, classes and signals stay in the
  module; a subroutine's arguments and locals stay in it; a nested class is
  a bare name inside its outer class only, and its members never are.
- `class` is offered at the top level and in packages, modules,
  interfaces and classes (nested, 8.23), not in a function or task body;
  `function`/`task` aren't offered in a subroutine body (13.3); design-unit
  keywords never nest; `endclass` only in a class.

**Gaps the tests found, fixed:**
- *Imports were per file.* `findSymbolsVisibleAt` applied every import in
  the cursor's file, so one `import p::*` anywhere (another module, a
  package's own import) made `p` visible everywhere in that file -- which
  also made plain imports look transitive and a specific import look like
  a wildcard whenever the file had both. Schema **v14**: `imports.scope`
  (the walker's scope chain at the import: "" for the compilation unit,
  `m`, `p`, `m::f`; `ImportRecord::scope`, `ImportRow::scope`). An import
  applies only if its scope is on the cursor's scope chain; the
  resolver's specific-import step (`lookupBare`) checks the same. A pre-v14
  row has scope "" and so behaves as before (file-wide).
- *Exports were per file too.* `collectExportedImports` read every export
  in the package's file, crediting `vis_r`'s `export` to `vis_q` in the
  same file. Now only the package's own exports (scope = the package, or
  "" for a pre-v14 row).
- *`class` wasn't offered in a class body.* Nested classes are legal
  (8.23); `class` gained the Class context.
- *Program wasn't a scope.* `scopeAtPosition`/`scopeKindAtPosition` skipped
  Program rows although the walker pushes a program scope, so a program's
  own declarations had no local chain and -- once imports were scoped -- an
  import inside a program would have applied nowhere. Both now include
  Program, which also activates the keyword table's Program bit.
- Found on the way: SQLite's `DROP COLUMN` finds a column's start by
  scanning back to the previous comma, so a comment with a comma right
  above the dropped column broke the v14 migration test ("incomplete
  input"). The `imports.scope` comment has none, and says why.

**Not changed (disclosed):** a compilation-unit import applies to the
whole file, not just the lines after it; top-level declarations of other
files are visible everywhere (one compilation unit); `::` completion
doesn't exist yet, so `p::` isn't covered.

**Tests.** Unit (+18 cases): 15 in `test_completion_visibility.cpp`, the
walker's import scope (`test_sv_listener.cpp`), the v14 migration
(`test_database.cpp`), an import in another module not resolving exactly
(`test_symbol_resolution.cpp`). Emacs (+4): test_43
(`fixtures/completion_visibility.sv`): an import's reach, no leak from
another module, no transitivity, nothing foreign in a class method.

**Verification.** Unit: 966 cases, all passing. Emacs: 280/280. UVM
corpus: 1147 assertions / 30 cases, all passing (+2: the `class` keyword
in the empty-prefix list, 324 -> 325, and its explicit check).
`--build-db`: unchanged apart from the schema -- 1 diagnostic, 15731
symbol rows, 553 macro rows, 163 files, 960 symbol docs + 30 macro docs,
4505600 bytes (UVM has no package imports, only DPI ones, so the new
column is empty). The corpus `uvm.db` is rebuilt at v14 (the v13 one is
`uvm.db.v13.bak`); `make test-integration-uvm` 13/13 against it.

### 6.33 Performance and Memory: Benchmarks, Regression Checks, Findings

**Status:** measurement tooling done 2026-10-22; findings recorded below;
tooling committed 2026-10-23 (ac3c5c3); C7 done (a5fb6e1), C5 done (24413e8)
and C1 done (0bf7257, c91eac2) 2026-10-23/24; C2 done 2026-10-24/25
(8028b9f, a3468cd); C4 done 2026-10-25 (d43bdea); C8 done 2026-10-26
(a5757cf); C9 done 2026-10-26 (f9de8f7); C10 done 2026-10-26 (0523751); C3 open (not
needed after C2). Requested so
that (a) a shared server with a memory cap per user can be sized, and (b)
code reviews can show that a rewrite does not regress latency or memory.

**Tooling (tests/perf/README.md).**
- `tools/lsp_perf.py` and the Emacs harness (`tests/perf/emacs_perf.el`)
  read the server's `/proc/<pid>/status` at the end of each phase
  (initialize/open = first compile, library load, requests, edits, typing,
  2 s idle) and print RSS at the end, its anonymous part and the peak
  during the phase (VmHWM, reset per phase through `clear_refs`; a 10 ms
  sampler where the reset is refused). `--max-rss MB` fails a run over a
  per-user limit.
- `--baseline FILE` compares a run with an earlier `--json` result: a
  request regresses when its client p90 or server median run is over by
  >25% **and** >5 ms, memory when peak or end RSS is over by >10% **and**
  >10 MB; changed result counts are shown. Results record host, CPU and
  `svlsp --version`. `make perf-check` (scenarios `small uvm`, add
  `PERF_SCENARIOS=uvm_src`) runs all against `tests/perf/baselines/`;
  `make perf-baseline SCENARIO=...` refreshes one. Checked: a doctored
  baseline (edit 2x faster, peak RSS halved) is flagged and exits 1; a
  +1 ms change on a 0.1 ms request is not.
- New scenario `uvm_src`: the UVM sources as the project, no library DB --
  the server compiles `uvm_pkg` live (worst single-user load).

**Findings (2026-10-22, release build, i7 laptop, 8 threads, 15 GB).**
- *F1 -- library-DB workflow is cheap.* `uvm` scenario (testbench +
  UVM `libraryDbs`): every request p90 <= 15 ms standalone, first compile
  1.6 s, server peak RSS **55 MB** (45 MB anonymous). `small`: 38 MB.
- *F2 -- the "completion response size" open item is a client setting.*
  The 1067-item empty-prefix completion is 155 KB (145 B/item, 61% of it
  the `data` object). In Emacs the 45 ms raw / 85 ms capf round trip (9 ms
  server) is garbage collection at the default `gc-cons-threshold`
  (800 KB): with 100 MB it is 14 / 22 ms, and the ~30-40 ms p90 spikes on
  every other request disappear. `read-process-output-max` (1 MB) alone:
  no change. JSON parse of the response is only 5.9 ms. Documented in
  docs/usage.md and tests/perf/README.md. Closed; see T3 for `data`.
- *F3 -- a live compile of a large unit is the problem.* `uvm_src`: first
  open -> diagnostics **896 s**, peak **6.8 GB**, and the server **keeps
  6.6 GB** afterwards (anonymous); edit -> diagnostics **10.3 s** (the
  open file recompiled in its include context); references(`get_name`)
  4.0 s; other requests 3-26 ms. `--build-db` of UVM has the same profile
  (14:13, 6.96 GB).
- *F4 -- the time is ANTLR's full-LL prediction.* Stack samples (gdb, 29
  over a `--build-db`) are all in `ParserATNSimulator::adaptivePredict`
  (`execATN`, `closure_`, `PredictionContext::merge`, the merge cache).
  Preprocessing UVM (86k lines, 3 MB) takes 0.06 s and lexing (808k
  tokens) 0.24 s. Parse: **~850 s cold, 409 s warm** (second parse in the
  same process, DFA cache filled). ANTLR's profiler (`setProfile`),
  top decisions by prediction time:

  | decision | rule | share | invocations | LL fallbacks | SLL max look |
  |---|---|---|---|---|---|
  | 1060 | `primary` | 24.0% | 47237 | 26521 | 326 |
  | 1061 | `primary` | 17.6% | 52952 | 5422 | 1899 |
  | 307 | `class_type` | 9.7% | 6795 | 93 | **368910** |
  | 957 | `subroutine_call` | 6.0% | 4275 | 2670 | 347 |
  | 720 | `seq_block` | 5.8% | 9400 | 2068 | 178 |
  | 969 | `method_call_body` | 5.3% | 6156 | 6137 | 147 |
  | 1095 | `hierarchical_identifier` | 5.2% | 33360 | 8757 | 262 |

  The grammar (transcribed from the LRM) is ambiguous where it matters
  most: a bare `a.b.c` is `class_qualifier hierarchical_identifier select`
  (two ways), a paren-less `tf_call`, `primary '.' method_call_body`,
  `sequence_method_call`, and an identifier alone is also `let_expression`
  and `randomize_call` (`IDENTIFIER`-led). Full LL must look far ahead to
  find that these alternatives never diverge.
- *F5 -- the memory is ANTLR's static caches.* Freeing the parser, tree
  and tokens returns nothing (1273 -> 1270 MB on a 24k-line slice). The
  DFA and the shared prediction-context cache are process-wide statics;
  `clearDFA()` + `malloc_trim(0)` gets back 56% (-> 561 MB), the context
  cache has no API to clear it, and a cleared DFA makes the next parse
  cold (~2x slower). So the server holds roughly its peak for life.
- *F6 -- completion filters by the whole word under the cursor.* The
  first `uvm_src` run's "empty prefix" completion returned 3 items: the
  position was the start of `m_children` on a non-blank line, and
  `wordAtPosition` (used for the bare-name and the dot prefix) takes
  identifier characters on **both** sides of the cursor, so the prefix
  was `m_children` (likewise `child.|get_name` -> `get_name`).
  Reproduced on a 3-file miniature (2 items vs 131 on a blank line). The
  scenario now completes on a blank line and after `child.get_name`; LSP
  clients treat only the text before the cursor as the prefix (C7).
- *F7 -- stale version string.* `svlsp --version` reports the `git
  describe` from CMake *configure* time (`c8d4992-dirty` on a build of
  13ce8e1), so `--build-db`'s "different version -> full rebuild" check and
  the perf baselines can carry a stale version.

**Tried (2026-10-22).**
- *T1 SLL prediction / two-stage parse* -- **not usable.** SLL parses UVM
  in 114 s cold / 14 s warm but reports **19,348** spurious syntax errors
  (LL: 1 real one), so an SLL-first parse with LL fallback would always
  fall back; it can only pay off once the grammar is SLL-clean (C2).
- *T2 grammar disambiguation in `primary`* (scratch experiment, walker not
  adapted; 12.5k-line slice, LL, cold): baseline 29.7 s. E1 -- drop
  `let_expression` and `sequence_method_call` from `primary` /
  `restricted_constant_primary` (both covered by other alternatives),
  guard `randomize_call` with `{LT(1) == "randomize"}?`: **23.8 s
  (-20%)**. E2 -- E1 plus `tf_call` requires parentheses (a paren-less
  call statement gets its own `subroutine_call` alternative): **22.1 s
  (-26%)**, still 0 errors. Worth doing, far from enough alone: on the
  slice the left-recursive `primary` loop decision (1061) still costs
  4.3 ms per prediction.
- *T3 compact completion `data`* (array instead of object, kind/scope
  only for Function/Task): 155 -> 107-122 KB, Emacs parse 5.9 -> 5.0 ms.
  **Not worth it** (F2: the cost was GC).
- *T4 `gc-cons-threshold`* -- see F2; documented, client side.
- *T5 `clearDFA()` + `malloc_trim(0)` after a compile* -- see F5; frees
  56%, costs the next compile its warm DFA.

**Candidates (open, roughly in order of value / cost).**
- *C1 -- compile in a child process.* The compile's results go to SQLite
  anyway; a forked worker (preprocess + walk + DB write) returns all of
  ANTLR's memory at exit, so the server between compiles stays near the
  F1 numbers (~50 MB) whatever was compiled; the peak stays (6.8 GB for
  UVM, transient). Cost: every compile is DFA-cold (UVM-sized unit ~2x;
  small files: to measure). Measure with `make perf-check` and
  `PERF_SCENARIOS=uvm_src`. Optionally keep the worker alive across
  edits and recycle it above an RSS threshold (warm DFA, bounded memory).
  **Done 2026-10-23 (0bf7257, e2167dc, 79e1a2b).** Only the walk moved:
  `compiler/parse_worker.{h,cpp}` runs `SvTreeWalker::walk` in
  `svlsp --internal-parse-worker` (posix_spawn of /proc/self/exe, a
  socketpair on the child's stdin, its stdout /dev/null, PDEATHSIG; framed
  flat binary of WalkRequest / WalkResult). `CompilationController::
  setWalker` is the seam (also LibraryResolver's -v pre-parse and a live
  `libraryDbSources` build through `LibraryDbBuilder::build(..., walker)`).
  Recycled after a job over `--parse-worker-max-rss` (1024 MB; 0 = never);
  a dead worker is restarted and the job retried once, then one error
  diagnostic. `--in-process-parse`; `--build-db` is in-process. The perf
  harnesses count child processes (total, server, workers).
  Measured (`uvm_src`, release): RSS after the run **6659 -> 298 MB**
  (server 46, worker 253), peak 6.8 GB unchanged, first open ->
  diagnostics 896 -> 922 s, **edit -> diagnostics 10.3 -> 19.4 s** (the
  worker is replaced after the project compile; the fresh one, warmed only
  by the open file's context compiles, stays at 19 s), other requests
  unchanged or faster. `small` / `uvm`: no regression; the server alone is
  ~12 MB, the worker ~50 MB (uvm total 63.7 vs 55.2 MB).
  *Recycle policy (2026-10-24, c91eac2; the user chose "after N s
  idle").* Over the limit after a job -> replaced once idle
  `--parse-worker-idle` s (60; 0 = right away). Measuring it found the
  real cause of the slow edits: **malloc arena fragmentation**. The warm
  worker's edit walk took 27.4 s vs ~10 s in-process -- the big walk
  fills its thread's glibc arena with long-lived DFA / prediction-context
  objects between the holes of its freed temporaries, and every later
  walk on that arena is slower; in the server the project compile and the
  edits happened to run on different threads (different arenas). A
  scratch harness (20k-line slice, 700 MB): a small walk 21 ms on the big
  walk's thread, 13 ms on a second thread. Fix: the worker walks on a
  walk thread and retires it (parked, so its arena isn't reused) after a
  walk that grew RSS by >= 256 MB. `uvm_src` vs an in-process run of the
  same code: **edit -> diagnostics 11.96 -> 12.02 s**, first open 908 ->
  916 s, **RSS after 75 s idle 6659 -> 46 MB**, peak 6797 -> 6871 MB,
  other requests the same or faster (no regression). Baselines refreshed
  (19874cc). Not tried: the same arena effect may cost the in-process
  server's own later compiles of a big unit, or the first compile after
  a big one on the same thread; and a malloc with less fragmentation
  (jemalloc / mimalloc) as an alternative to the thread rotation.
- *C2 -- make the hot decisions cheap in the grammar*, driven by the
  per-decision profile (`setProfile`; the scratch harness from T2:
  generate from a copy of `Sv.g4`, parse a slice, compare). Order:
  `primary` (E1 + E2, then the left-recursive `.` loop), `class_type` /
  `ps_class_identifier` (368910-token SLL lookahead), `subroutine_call`,
  `method_call_body`, `hierarchical_identifier`, `seq_block`. The parse
  tree is the walker's API (`enterTf_call` records calls, including
  paren-less ones for the missing-argument check), so each change needs
  the unit, Emacs and corpus suites. Goal: SLL-clean on UVM, then T1's
  two-stage parse (SLL warm was 14 s vs LL 409 s).
  **Done 2026-10-24: the grammar is SLL-clean on UVM and the parse is
  two-stage.** Measured (release, same laptop): `--build-db` of UVM
  **14:13 / 6.96 GB -> 119 s / 2.96 GB**, the corpus suite ~14 min ->
  117 s, `uvm_src` first open -> diagnostics **916 -> 108 s**, edit ->
  diagnostics **12.0 -> 2.0 s**, peak RSS 6871 -> 2953 MB; a warm reparse
  of all of UVM 1.4 s. What the walker records is unchanged (below).
  - *Harness* (`tools/grammar_profile.sh`, `tools/grammar_profile/`): a
    standalone CMake project per grammar file (build/grammar_profile/<name>,
    the ANTLR runtime reused from build/release). `pp_dump` preprocesses
    UVM once like the corpus (`UVM_NO_DPI`; build/grammar_profile/uvm.pp.sv,
    85787 lines, 808156 tokens). `grammar_profile` parses it (the T2 slice:
    cut after the first `endclass` at or after line 12500, 12523 lines;
    `--input uvm` for all of it) with LL or `--sll`, prints time, syntax
    errors and peak RSS, and with `--profile` the decision table (time
    share, invocations, LL fallbacks, SLL/LL max lookahead, ambiguities,
    **context sensitivities** -- where SLL conflicted and LL then chose one
    alternative, i.e. where SLL can go wrong; `--sort ctx`, `--where D`
    prints their locations). `walk_dump` runs svlsp's own walker on the
    grammar's parser and prints every record, call, import, instance and
    error sorted -- `diff` of two dumps is the check that a change kept
    the walker's API.
  - *Why SLL went wrong.* An SLL prediction that leaves the decision's
    rule assumes anything in the global FOLLOW can come next, and a tie
    goes to the lowest alternative (for a loop: continue). `(` really can
    follow a hierarchical_identifier (`@ev (a).b();`), so in `re.len()`
    the `.` loop took `re.len`, and `primary`'s name alternative had no
    place for the `(`; `class_type`'s `::` loop is shared by class_scope
    (ends before the last `::`) and data_type; `uvm_config_db#(T) x` took
    the `type_identifier` alternative before `class_type`; `9200s` was a
    number. The fix in each case: the greedy alternative first, and able
    to finish whatever SLL starts.
  - *Grammar changes* (each commented in Sv.g4 with "plan.md §6.33 C2";
    in order of the profile): E1 (`let_expression`, `sequence_method_call`
    out of the primaries, `randomize_call` guarded by
    `{LT(1) == "randomize"}?`); E2 (`tf_call` needs parens; a call
    statement without them is `paren_less_tf_call`); `primary` /
    `constant_primary`: tf_call first, the name alternative (`class_qualifier
    hierarchical_identifier select`, `ps_parameter_identifier
    constant_select`) takes optional call parens, `ps_or_hierarchical_tf_
    identifier` lost its hierarchical alternative (a dotted call is a name
    with parens, so tf_call dies at the first `.`), no `primary '.'
    method_call_body` in constant_primary; `subroutine_call` spells out the
    `.method` chain per callee form (no `primary '.' method_call_body`,
    which the greedy primary swallowed); `method_call_body` merged with
    `built_in_method_call` (randomize first); `class_scope` with
    `class_type` inlined; `data_type`: class_type before type_identifier;
    `primary_literal`: time_literal first; `class_property`'s `const`
    alternative takes a class_new (`const local uvm_event_pool events =
    new("events");` in uvm_transaction.svh, UVM's one syntax error --
    simulators accept it, and it alone would have sent all of UVM to LL).
  - *Slice, LL cold, by step:* 32.4 s; E1 26.6; +E2 21.8; +names 11.4;
    +method_call_body 11.0; +class_scope 9.4 (SLL errors 385 -> 35);
    +data_type 9.4 (10); +undotted tf_call, subroutine_call, constant_primary,
    time literal: **7.7 s, 0 SLL errors, 0 context sensitivities**. All of
    UVM: LL ~914 -> 293 s, SLL 19,348 -> 0 errors (102 s cold, 1.4 s warm).
    What still costs LL time is true ambiguity (decisions 1068 `primary`,
    1103 `hierarchical_identifier`: `a.b` is a name, or a name plus select
    `.b`, or a name plus the method loop) -- it matters only for files with
    syntax errors now.
  - *Two-stage parse* (`SvTreeWalker::walk`, `ParsePrediction::TwoStage`,
    the default): SLL with `BailErrorStrategy` and no parser error
    listener (ANTLR's generated rules report before the strategy throws);
    on `ParseCancellationException` `parser.reset()` and a full LL parse
    with the default strategy and the listener. The lexer listener stays
    attached throughout (each token is lexed once). LL / SLL alone are for
    the harness and tests.
  - *Walker:* `recordCall` shared by `enterTf_call` and
    `enterParen_less_tf_call` (`initial t;` still a zero-slot call); the
    '.'-text check is gone (tf_call can't be dotted); `classScopeName` for
    the inlined class_scope. New: `bodyStop` -- a function/task/constructor
    body ended early by a syntax error (a half-typed `occ` before
    `endfunction`) keeps its scope to its own end keyword (never past the
    next `function`/`task`). The old grammar's long lookahead had made
    `function void C::run(); occ endfunction` (out of class) record a
    phantom Function `occ` in a `C::run` scope, which three completion
    tests depended on; the new grammar recorded `run` with a header-only
    scope until bodyStop. In-class bodies were truncated before too.
  - *What it must not lose -- checked.* walk_dump of all of UVM: old
    grammar LL (914 s) vs new two-stage (98 s) identical (18440 records,
    4179 calls) except the removed error; the slice identical under LL and
    SLL. `--build-db`: symbols, docs, macros, include data identical, same
    size (5320704 bytes), 0 diagnostics (was 1). The repo's 95 .sv
    fixtures: same LL error counts as before except recovery cascades on
    two already-invalid inputs (uvm_perf_tb.sv without UVM, 1 -> 2). The
    language: a paren-less call inside an expression (`x = f;`) was never
    recorded as a call (LL resolved it to the name) and still isn't; `5;`,
    `"s";`, `{a,b};` are still statement errors; `a.b[2];` is now accepted
    (as `a[1];` was).
  - *perf-check:* `small`, `uvm` no regression. `uvm_src` as above, and
    one flag: typing completion server run 10.9 -> 18-32 ms over six runs
    (p90 <= 38 ms, budget 200). Not the change: a temporary DB dump at
    shutdown showed the live DBs of the old and new binary identical (bar
    temp paths and the removed diagnostic), and back to back on the same
    machine state both took 15.3 / 15.4 ms; in-process on the corpus DB
    10.4 vs 10.7 ms. The baseline (and the earlier 11 ms) came from a
    cooler machine. The `uvm_src` baseline should be refreshed after the
    commit (its first-open and edit numbers are obsolete).
  - *Tests:* unit 1046 (+5: the SLL shapes under LL and SLL, the call
    statement forms and non-call statements, dotted vs package-scoped
    calls, a half-typed body's scope, two-stage = LL errors and records),
    Emacs 309/309, `make test-integration-uvm` 13/13, UVM corpus 1563 / 31.
  - *Found by C2, fixed 2026-10-25 (walker only):* a paren-less `t;`
    leading a block (begin, fork, a function or task body) parsed as an
    implicit-typed declaration of `t` -- block_item_declaration is tried
    before any statement -- which the walker dropped as a misparsed
    assignment; it is now recorded as a call when it is a lone declarator
    with no dimensions and no `=` (`parenLessCallName`). A `const`-first
    class property (`const local int j = 4;`) matched class_property's
    second alternative, which no hook read; `enterClass_property` records
    its const_identifier as a Signal (type detail as for a
    data_declaration, access from its qualifiers). All of UVM: +1 call
    (`m_hb_process;` in uvm_heartbeat's fork), +1 symbol (uvm_transaction's
    `events`); the corpus symbol count 18440 -> 18441. Unit 1047, Emacs
    309/309, `make test-integration-uvm` 13/13, corpus 1563 / 31 (log
    `build/release/corpus_2026-10-25.log`).
- *C3 -- a different parser* (e.g. slang's hand-written one) if C2
  stalls. Not measured here; the walker would be rewritten against its
  syntax tree.
- *C4 -- references(`get_name`) 4.0 s* on a live UVM project (3.8 s in
  the corpus test): over the 1 s navigation budget; profile separately.
  **Done 2026-10-25 (d43bdea).** Timed by phase (temporary
  instrumentation, corpus test): of 3.6 s, 3.5 s was resolving the 327
  textual hits, and 2.7 s of that was 1187 `findSymbolsVisibleAt` calls
  fetching 1.2 M rows -- every bare-name lookup (`lookupBare`) read the
  whole visible set (all of uvm_pkg's members, from ~150 files) to keep
  the rows of one name. Changes:
  - `findSymbolsVisibleAt(path, pos, name, chain)`: with `name`, each
    UNION ALL arm also filters `s.name IN (name, <last segment of each
    chain scope>)` -- keepDeclaredBefore finds the chain's own Class rows
    among the fetched rows, so those names stay until after it -- and the
    extra names are dropped afterwards. `chain` lets `lookupBare` pass the
    scope chain it already computed (scopeAtPosition ran twice per lookup).
    Checked: a temporary assertion in `lookupBare` compared the filtered
    set with the unfiltered one narrowed to the name on every lookup of
    the unit and corpus suites -- equal as sets everywhere; only the order
    of ties differed (the query plan differs). The sort is now
    `std::stable_sort`, so ties keep the arms' order (the cursor's file,
    the chain's packages, the rest) whatever the plan; the unit case "the
    visible set filtered by name is the unfiltered set's rows of that
    name" pins the equivalence on the declare-before-use fixture.
  - `findSymbolsInScope(scope, name)`: the same for a class's members
    (`idx_symbols_scope_name`), used by every resolver call that wanted
    one name -- lookupBare's own/inherited members, memberInScope,
    overrideFamilyId, constructorIn, enclosingFunctionRow, a port or
    parameter connection.
  - *Result:* corpus references(`get_name`) 3653 -> **571 ms** (318
    locations, unchanged). `make perf-check`, all three scenarios no
    regression; uvm_src p90: references(`get_name`) 2856 -> **540 ms**,
    edit -> diagnostics 2118 -> **745 ms** (the missing-argument check
    resolves every callee through lookupBare), typing completion 35 -> 14
    ms, signatureHelp 13.7 -> 4.2 ms. Both of uvm_src's BREAKS FLOW rows
    are now within budget. Unit 1048, Emacs 309/309,
    `make test-integration-uvm` 13/13, corpus 1563 / 31.
- *C5 -- fix F7*: compute the version at build time, not configure time.
  **Done 2026-10-23 (24413e8).** Target `svlsp_git_version` runs
  `cmake/GitVersion.cmake` on every build; it rewrites
  `<build>/version/svlsp_git_version.h` only when `git describe` changed.
  Checked: an unchanged tree rebuilds nothing, a changed version
  recompiles `main.cpp` only, `--version` matches `git describe`.
- *C7 -- completion prefix = text before the cursor* (F6): change
  `wordAtPosition`'s use in completion (not hover/definition, which want
  the whole word) to stop at the cursor; unit + Emacs test for a cursor
  at the start / middle of an existing word.
  **Done 2026-10-23 (a5fb6e1).** `wordBeforePosition` (symbol_utils)
  is the prefix for both bare-name and dot completion;
  `dotCompletionContext` / `wordAtPosition` unchanged (resolution and
  signature help want the whole word). Unit cases, Emacs test_48.
  Verified: unit 1031/1031, Emacs 309/309, UVM corpus 1563 / 31 (14:10,
  6.96 GB), unchanged.
- *C6 -- default `PERF_SCENARIOS` for reviews*: `small uvm` (seconds);
  `uvm_src` only for parser/walker/compile changes (~25 min, ~7 GB).
- *C8 -- library locations named the wrong file* (found by the latency
  benchmarks, 2026-10-19) -- **done 2026-10-26 (a5757cf).** Definition of
  `get_full_name` from a testbench returned `<server cwd>/base/
  uvm_component.svh`. Cause: `processInclude` tried a relative
  `` `include `` name against the process's working directory before the
  includer's directory and the include dirs. `--build-db` run from inside
  the library's own directory (as the corpus `uvm.db` always was) hit
  there and recorded every included file cwd-relative; providers then
  absolutize with `FileUri::fromPath` against the *server's* cwd. A live
  server whose cwd held a same-named file would even include the wrong
  file. Fix: a relative name is looked up only beside its includer and in
  the include dirs, an absolute one as is, and the hit is
  `lexically_normal()`ed (`./`, `../` gave one file two names). The UVM
  corpus fixture compiled `uvm.sv` from inside the corpus root and so
  pinned the relative paths (and hid the bug); it now compiles by absolute
  path. Library DBs built before the fix keep their relative paths until
  rebuilt. Not caused by this: references from a testbench find no
  library occurrences because `findOccurrences` scans only the main DB's
  `files` (`allFilePaths`), never an attached library's.
  *Follow-up, symlinked paths (found 2026-11-03 writing the `pathToUri`
  comment) -- done.* `FileUri::fromPath` also canonicalized an existing
  file, resolving symlinks, while a client URI is parsed as sent (Emacs
  sends the path as opened). Through a symlinked directory: an included
  file's diagnostics went to the real path, and a dependency recompile
  (`forceRecompileAndPublish`) missed the open buffer, compiled the disk
  copy as a second file under the real path (duplicate rows) and
  published there. Fix: `pathToUri` builds the URI itself -- absolute,
  symlinks kept -- so a stored path maps back to the URI it came from.
  Tests: unit `[symlink]` (`pathToUri`; a server-level save through a
  symlinked directory, which failed on the old code), Emacs test_53 (fails
  on the old binary: diagnostics left under the real directory). A file
  reached by two names is still two files, as before. (Superseded by
  §6.40 D6: one canonical name inside svlsp, the client's name in every
  URI sent back.) Verified: unit
  1100/1100, Emacs 329/329, `make test-integration-uvm` 15/15, corpus
  1563 / 31 (log `build/release/corpus_2026-11-03.log`), release build
  0 warnings.
- *C9 -- didChange blocked the message loop during a compile* (found by
  the latency benchmarks, 2026-10-19) -- **done 2026-10-26 (f9de8f7).** A compile
  held `m_dataMutex` from start to end, the parse included; didChange
  takes it (untimed) to update the store on the message thread, so it and
  every message behind it waited out the compile -- and §6.8's "a request
  during a compile is answered from the previous state" never held.
  Fix: `CompilationController::compile` is `prepare` (DB reads: hash,
  include context, the includer's macros), `parse` (strip, preprocess,
  walk -- no DB), `commit` (DB writes, callee resolution);
  `LanguageServer::compileCurrent` holds the data mutex for prepare and
  commit only, and a new `m_compileMutex` (taken first) keeps compiles one
  at a time. `TimedLock::reportSince` keeps one `[request] compile` line
  over the whole compile. Measured on `uvm_src`, typing one character per
  350 ms (each debounced compile overlaps the next keystroke): completion
  round trip median 3830 -> 4.8 ms, p90 3858 -> 59 ms, max 3867 -> 302 ms
  (a keystroke that lands in a commit; the commit still holds the
  mutex). Edit -> diagnostics unchanged (~750 ms). Unit case "didChange and
  requests are handled while a compile is parsing" holds a parse with a
  gated walker. Left: didOpen and didSave still compile on the message
  thread.
- *C10 -- references search the attached library DBs* (found while
  fixing C8) -- **done 2026-10-26 (0523751).** References from a testbench found no
  library occurrences: `findOccurrences` searched only the project DB's
  `files` (`allFilePaths`). Now `SymbolDatabase::libraryFilePaths` lists
  every attached DB's files and references also search those the project
  doesn't have itself -- but only when the target's override-family root
  (a macro: one of its `define`s) is declared in a library file, since a
  library never refers to what only the project declares (references to
  a local member stay at 2 ms instead of 11.6). Rename passes
  `includeLibraries=false`: a library is never edited, so references and
  rename now differ on library files. Override families are keyed by
  their root's declaration (file, line, column, name), not its row id:
  ids are per DB, so a project row and a library row could compare equal
  (`overrideFamilyId` -> `overrideFamilyRoot`, returning the row).
  Measured: `uvm` references(`get_full_name`) 1 -> 726 locations, 7 ->
  320 ms; the UVM Emacs test's references(`uvm_component`) 5 -> 382
  locations (377 in the library), server 183 ms.
  - *Follow-up: rename fails closed on a library declaration* -- **done
    2026-10-27.** Rename of a symbol a library declares used to edit only
    the project's uses, leaving them naming nothing (or a project override
    of a library method no longer overriding it). `findOccurrences` now
    reports the library file holding the declaration (the override
    family's root; for a macro, any of its `define`s) when only an
    attached DB has that file, and rename throws `RequestFailed` ("'x' is
    declared in the library file F, which can't be edited") instead of
    editing. A file the project compiles itself stays renamable. Tests: 4
    rename cases in `test_references_library.cpp` (library method, library
    macro, project override, project symbol with a library attached) and
    `test_50_library_rename.sh` (builds a small library DB with
    `--build-db`, opens a project attaching it in its own workspace).
    Unit 1070/1070, Emacs 321/321.

---

### 6.34 Background Project Loading, a Persistent Project DB, and Incremental Refresh (branch switches)

**Status:** planned 2026-11-07, at the user's request; decisions D1-D4
taken the same day (see "Decisions" at the end). All stages done or
decided 2026-11-07 (in the order S0, S1, S2, S4, S3, S5, S6, S7, S3b, S8;
schema v18). S8 built parallel parsing as an opt-in (the commits are the
bottleneck) and left out the content-addressed cache. Open: the commit's
cross-file checks on a first load, and the server load's per-unit
overhead (S8).
Grows handoff "next step 1" (after C9: the commit still holds the data
mutex; didOpen / didSave compile on the message thread) into a whole
plan, and closes §6.19's open staleness question with the same mechanism.
It also covers §6.5's open question about a file-backed DB, and the
prerequisite in §6.20 item 1.

**Why.** svlsp is meant for codebases that take longer to compile than a
user wants to wait. Measured on `uvm_src`, open -> diagnostics takes 100 s.
The user wants three things:
1. **Answers before the compile finishes.** The compile runs in the
   background. Answers are incomplete at first, but never wrong in a way the
   user would act on: no false diagnostics.
2. **Compiling before the editor starts.** The project's own DB (not only
   library DBs) can be built outside the editor, with `--build-db` or a
   git hook. The server then starts from that DB.
3. **Branch switches are normal.** Every file carries an identity that says
   whether it changed. A `git checkout` then recompiles only the units whose
   inputs changed, not the whole DB. The same identity tells whether an
   attached library DB is stale (§6.19).

**What the code does today (read 2026-11-07, at a765053):**
- **The first `didOpen` compiles the whole project inside `prepare`, on the
  message thread, holding both mutexes.** `compileCurrent` calls
  `m_projects.configFor(path)` under `m_dataMutex`. `ProjectRegistry::
  loadAndCache` then runs `resolveLibraryDbSources`, which can build a whole
  library DB, and then `ProjectCompiler::loadProject`, which compiles every
  file. No message is handled until all of that finishes. This, more than
  the commit's lock time, is what makes a big project unusable at start.
- didOpen and didSave call `compileAndPublish` on the message thread.
  `commit` holds `m_dataMutex` for up to about 300 ms on `uvm_src`, and is
  several SQLite transactions (`BEGIN`/`COMMIT` in each `replace*`), not
  one.
- The DB is `:memory:`, so every restart pays the full compile again.
- `hashContent` is `std::hash<std::string>`, described as "within-session".
  An included file's row gets hash `""` (`upsertFile(filePath, "")`).
- A compile hits the cache when **the primary file's** hash matches. A
  change to an included file is noticed only through didSave's
  `includersOf`, so it goes unnoticed when it happens outside the editor.
  **This is probably a live `--build-db` bug too:** rerunning it after only
  an included `.svh` changed (with `uvm.sv` / `uvm_pkg.sv` unchanged) hits
  the cache and keeps stale rows. Confirm it with a failing unit test first.
- Rows of a file removed from the project, or deleted on disk, are never
  deleted. There is no `deleteFile`.
- A project config is loaded once per session (`m_loaded`). An edited or
  checked-out `.f` / `.svlsp.json` is not reread.
- The cross-file diagnostics come in two kinds:
  - Declared-type 'reference' warnings: `refreshTypeRefDiagnostics` only
    re-checks warnings that already exist. Removing a declaration never
    adds a warning (the §6.4 name-index gap, §6.21 "Open").
  - Missing-argument diagnostics: the call records aren't stored, so these
    are only redone when their own unit recompiles.

**The idea in one paragraph.** Each file gets a stable fingerprint: stat
data (mtime, size) as a cheap first check, and a content hash as the
truth. Each compiled unit gets an *inputs fingerprint* made from its
primary file, its whole include closure, the config and its include
context. A **refresh** compares what is on disk with what the DB recorded,
and recompiles only the units whose inputs changed. It also deletes what
is gone and compiles what is new. `--build-db`, server startup, a
branch-switch event and an explicit command all run that same refresh,
against a file-backed project DB. The server runs refreshes and the
initial load on a background compile queue, never on the message thread
or under the data mutex. Requests are answered meanwhile from whatever is
already committed.

#### Stages (each one can ship alone; the order is S0, S1, S2, S4, S3, S5, S6, S7, then S3b once S3 has been used for a while)

**S0 -- Baselines first -- done 2026-11-07** (measured at a765053, release,
on AC). Tooling:
- `tools/gen_perf_project.py`: a generated multi-unit UVM testbench. The
  UVM source is one compilation unit, so it can't show "the opened unit
  first" or a partial refresh. The default size has ~120 units:
  - 40 agent packages, each with its interface, one class per `.svh`, and
    `` `include "uvm_macros.svh" ``;
  - 8 envs, a tests package, 31 RTL modules and a top;
  - 14.6k lines, 9439 symbol rows, 0 errors or warnings.

  `--variant B` is a "branch": 10% of the agents changed, one removed and
  one added, 29 files differ.
- `tests/perf/gen_tb.json`: a new scenario on it. It opens
  `envs/env_3_pkg.sv`, with the UVM library DB attached.
- `tools/lsp_perf.py`:
  - a scenario's `generate` runs the generator into the workspace;
  - its `duringLoad` requests are sent right after the didOpen (`during
    load:` rows, flagged when they are answered after the first compile);
  - the client advertises `window.workDoneProgress` and records
    `$/progress`, so the new `open -> indexed` phase ends when the server's
    progress ends. Today there is none, so it equals the first diagnostics.

  `uvm_src.json` gained three `duringLoad` requests.
- `tools/refresh_perf.py uvm|gen` (`make perf-refresh`): build a project DB
  with `--build-db` on a git tree, then rerun it on the same DB after:
  - no change;
  - an edit to one included file, and its revert;
  - a switch A -> B and back.

  Each rerun is timed and compared row by row with a fresh build of that
  tree. `uvm` clones the corpus checkout `--shared` and switches the tags
  `2020.3.0` / `2020.3.1` (49 files differ under `src/`). `gen` commits the
  generator's variants.
- Baselines committed: `tests/perf/baselines/gen_tb.json`,
  `refresh_gen.json`, `refresh_uvm.json`, and `uvm_src.json` refreshed for
  its during-load rows (it matches 2026-11-02's: open 99.5 s, references
  375 ms, edit -> diagnostics 607 ms, peak 2956 MB). `make perf-check`
  (`small` / `uvm`) shows no regression with the changed script.

Numbers:

| scenario | open -> first diagnostics | = open -> indexed | during load: hover / completion / documentSymbol answered after | peak |
|---|---|---|---|---|
| `uvm_src` (1 unit) | 99.5 s | yes | 99.5 / 99.5 / 99.5 s | 2956 MB |
| `gen_tb` (~120 units) | 8.4 s | yes | 8.4 / 8.4 / 8.4 s | 106 MB |

Every request sent during the load waits out the whole project compile,
including documentSymbol, which needs nothing outside the file. Once the
load is done, every `gen_tb` request is instant (p90 <= 39 ms).

`--build-db` reruns (the `refresh_*.json` baselines):

| step | `uvm` time | `uvm` result | `gen` time | `gen` result |
|---|---|---|---|---|
| full build (disk) | 104.1 s, 2899 MB | -- | 59.0 s, 89 MB | -- |
| no change | 0.1 s | correct | 0.5 s | correct |
| edit one included file | 0.0 s | **stale**: 237 symbol rows | 0.6 s | **stale**: 17 symbol rows |
| revert it | 0.0 s | correct | 0.6 s | correct |
| switch A -> B | 0.0 s | **stale**: ~900 symbol rows, 74 macros, 36 include sites | 7.0 s | **stale**: 96/263 symbol rows, the removed agent's 8 files kept |
| switch B -> A | 0.0 s | correct (back where it was built) | 5.0 s | **stale**: the B-only agent's rows kept |

Findings:
- *F1, confirmed: a `--build-db` rerun misses changes to included files.*
  The cache key is the primary file's hash. UVM's `uvm.sv` doesn't change
  between the tags, so the rerun returns at once with the old DB. S1's
  `inputs_fp` fixes it. Removed files keep their rows (S2).
- *F2, new: on a multi-unit project, fsync is most of a file-backed build.*
  `gen` builds in 59 s on ext4 and in 8.9 s on tmpfs. The server builds
  the same project in its `:memory:` DB in 8.4 s. `Database` opens with
  SQLite's defaults (rollback journal, `synchronous=FULL`), and a commit is
  several transactions per file (9 `BEGIN`s in `symbol_database.cpp`).
  UVM, one unit, loses only 104 vs 96 s. S3 must not inherit this: use
  WAL + `synchronous=NORMAL`, and one transaction per commit (S5). It can
  also be fixed for `--build-db` alone ahead of S3 (a small, separate
  change).
- *F3: on one-unit UVM, any change means a full 100 s recompile.* S1/S2
  make a refresh *correct* there, but not fast: the one unit always changes.
  For UVM as a library, the answer is a library DB (§6.19), and S7 for
  keeping it fresh. S2 pays off on multi-unit projects (`gen`: the
  changed units, about 10%).
- *F4, side observation, not §6.34: every package's `` `include
  "uvm_macros.svh" `` gives 18 Information diagnostics on the UVM macro
  files* ("`include'd in 9 different scopes ... using 'agent_0_pkg'"). They
  come from the include-context check. For a define-only header the scope
  makes no difference, so these are noise on every real UVM testbench.
  A candidate follow-up: skip the check for files that declare no
  symbols.

**S1 -- File identity -- done 2026-11-07 (schema v17).** A compile's
result is reused only while everything it was made from is unchanged.
Before, only the primary text counted (S0 F1).
- `contentHash` (`src/compiler/content_hash.h`): SHA-256, written out
  (about 80 lines) instead of vendoring XXH3, since no copy was available
  offline and SHA-256 has test vectors to pin it. `hashContent` uses it.
  `statFile` / `nowNs` are in `file_utils.h`.
- The preprocessor reports each file it read once, as an `IncludeSite`
  carrying the file's identity: the hash of the text read, and size /
  mtime from a stat taken before reading, at `statNs`. The new
  `PreprocessorResult::includeDirectives` lists each distinct `include`
  (the name as written, the file it is written in, and what it resolved
  to, `""` when not found). `resolveInclude()` is the preprocessor's own
  search, exposed.
- `files` gained `size`, `mtime_ns`, `stat_ns` and `inputs_fp`; the new
  table `include_directives` holds each unit's directives.
  - Every included file's row now gets its real hash, not `""`.
  - A primary file gets stat data only when the compiled text is the
    file's own; an unsaved buffer gets `size = -1`.
  - `inputs_fp` (primary files only) is the SHA-256 of:
    - the inputs key: the config's defines, `-y` / `-v` / `+libext+`, the
      mode, `collectDocs`, and which checks run;
    - the include context: scope, includer and line, and the includer's
      macros;
    - the primary text's hash;
    - each file read with its hash, by path.
  - `upsertFile` with a changed hash clears `inputs_fp`, and so does an
    includer's compile rewriting the file's rows (as the hash reset to
    `""` did before).
- `prepare`'s cache check (`inputsUnchanged`): every recorded directive
  still resolves to the same file, and the fingerprint recomputed from
  each read file's *current* hash matches. The current hash is the stored
  one when size and mtime match and the stat was not "racy" (taken within
  2 s of the mtime); otherwise the file is read and hashed.
- **Changed from the plan:** the include-dir list is *not* part of the key.
  Each directive is re-resolved instead. With the dirs in the key, the
  `gen` A -> B switch recompiled nearly every unit (43.8 s), because
  variant B adds one agent include dir and drops another, as real
  branches do. Re-resolving costs a few stats per directive, and it
  closes the "shadowing" gap the plan disclosed: a new file earlier in
  the path now misses the cache. A missing include is reused while the
  file is still missing. Other include failures (a cycle, the depth
  limit, an unreadable file) are never reused.
- Found by a test and fixed: a file the unit no longer includes, and no
  other unit does, kept the rows the unit's last compile wrote
  (`clearFileRows`). Its `files` row stays; deleting rows of files that
  are gone is S2's.
- `file_includes` now lists every file the compile read, including a file
  holding only `include`s (UVM's `uvm_tlm.svh`). Before, it listed only
  files with records, errors or macros, so an edit to such a wrapper never
  reached `includersOf`.
- Tests:
  - unit 1100 -> **1118**: SHA-256 vectors and the block edges;
    `statFile`; the identity carried by each site; directives;
    `resolveInclude`;
  - 10 controller cases `[file-identity]`: unchanged; an edited included
    file; an edited wrapper; a missing include appearing; a define
    change; include dirs added with the same resolution (still a hit);
    a shadowing dir; identities recorded; racy re-hash; the trusted stat
    shortcut;
  - the v17 migration, and a `--build-db` rerun after an `.svh` edit.

  With the old cache key put back, 7 of the new cases fail. Emacs
  329/329, corpus 1563 / 31, `make test-integration-uvm` 15/15 (release),
  `make perf-check` on `small` / `uvm` / `gen_tb` / `uvm_src`: no
  regression.
- `refresh_perf` after S1 (baselines refreshed):

  | step | `uvm` before -> after | `gen` before -> after |
  |---|---|---|
  | no change | 0.1 s -> 0.1 s, correct | 0.5 -> 0.2 s, correct |
  | edit one included file | 0.0 s **stale** -> 105.8 s, correct | 0.6 s **stale** -> 2.4 s, correct |
  | revert it | 0.0 -> 106.7 s, correct | 0.6 -> 2.3 s, correct |
  | switch A -> B | 0.0 s **stale** -> 99.0 s, correct | 7.0 s **stale** -> 5.3 s, stale: only the removed agent's leftover rows (S2) |
  | switch B -> A | 0.0 s -> 101.7 s, correct except one bare `files` row of a B-only file | 5.0 s **stale** -> 6.6 s, the same leftovers (S2) |

  UVM is one unit, so a correct refresh there is a full recompile
  (S0 F3). `gen` recompiles only the changed units: a 29-file switch
  takes 5.3 s against a 52 s full build, much of it still fsync
  (S0 F2).

**S2 -- The refresh primitive (`ProjectRefresher`, `svlsp_db`) -- done 2026-11-07 (schema v18).**
`plan(config, sdb) -> RefreshPlan`, then `apply(plan, controller)`.
- *File set:* the config's files, the library-resolved files and every
  include on record. Stat each one; hash only those whose stat changed
  (plus the racy ones). The result is the sets `changed`, `added` and
  `removed`.
- *Affected units:* units whose primary file is changed or added, and units
  whose include closure (`file_includes`) touches anything changed or
  removed.
- *Removed files:* a new `SymbolDatabase::removeFile` (cascades through
  `ON DELETE CASCADE`; checks `macros`, `include_sites` and `symbol_docs`).
  Their includers recompile.
- *Config change:* the config is reparsed and its fingerprint compared with
  the stored one (a new `project_info` table: config path, config
  fingerprint, svlsp version). A changed fingerprint makes every unit
  affected. A changed file list only adds and removes files.
  `LibraryResolver::resolve` runs again after the recompiles, because a new
  `-y` file can resolve an instantiation.
- *Cross-file diagnostics (D3):* `commit` also stores the unit's type refs
  and call records in `unit_checks`. `apply` compares each recompiled
  unit's declared (scope, name, kind) set before and after. When any set
  changed, or a file was removed, it re-runs the declared-type and
  missing-argument checks over every unit from `unit_checks`, and the
  server republishes the files whose diagnostics changed.
  - Tests: removing a class from one file flags its uses in an unchanged
    file (fails on the old code); restoring the class clears the flag; a
    callee that gains a required argument flags an unchanged caller; a
    refresh that changes no declaration runs no checks.
- `--build-db` becomes plan + apply, so the version check and per-file
  reuse go through the same code the server uses.
- Tests:
  - the plan on fixtures: touch one `.svh`, then exactly its includers are
    affected;
  - a removed file's rows are gone and its includers have an include
    error;
  - a define change makes every unit affected;
  - a stat-only touch with the same content recompiles nothing.

*Outcome -- done 2026-11-07 (schema v18).* `ProjectRefresher`
(`src/db/project_refresher.h`) has `plan` and `apply`. `apply` also comes
in steps (`begin`, `unitCompiled`, `finish`), so the server can run each
unit's compile as a queue job (S4).
- New tables:
  - `project_info`: by config path, the config fingerprint and the svlsp
    build;
  - `project_units`: the units of the last refresh, `config` or `library`;
  - `unit_checks`: per unit, its `TypeRefRecord`s and `CallRecord`s,
    serialized one per line, each call with whether its callee resolved.
- *The plan:*
  - Every file of the project's units is stat'ed. A file whose stat changed,
    or was racy, is read. When the content is the same, only the new stat
    data is recorded; that is the plan's only write.
  - A unit is compiled when it is new, or when
    `CompilationController::isUpToDate` says it would miss the cache. That
    is prepare's own check, so "affected" means exactly "would recompile".
  - **Changed from the plan:** the config fingerprint is S1's inputs key
    (`configFingerprint`). A change in it marks every unit. The file list
    and include dirs don't count: they count per unit, as in S1.
- *Removed* (gone from the config, or from disk):
  - `SymbolDatabase::removeFile` deletes the `files` row; `ON DELETE
    CASCADE` takes every table along (`macros`, `include_sites`,
    `symbol_docs` included).
  - Whoever included a removed file recompiles, forced.
  - A file one unit stopped including, that no other unit includes and that
    has no compile of its own, is removed by that unit's commit. That fixes
    S1's leftover bare `files` rows.
- *Library units:*
  - Library resolution reruns after the compiles.
  - A library unit whose files changed is recompiled.
  - A library unit nothing instantiates any more is removed, the way a
    fresh build wouldn't have it.
- *Cross-file checks (D3):* **narrower than the plan** -- re-running both
  checks over every unit cost 4.9 s on `gen` (calls 3.1 s, types 0.9 s,
  more than half the build). `apply` instead records the declared names a
  refresh *added* and *changed*:
  - *changed* means a removed declaration's name and its scope's last
    segment, and the function of a port added or removed;
  - a new unit only adds names.

  `recheckUnits` then re-runs, from the stored records:
  - a call whose name changed, or which was unresolved and whose name was
    added;
  - a declared-type reference whose name changed. Added names clear
    warnings at their own commit already (`refreshTypeRefDiagnostics`).

  The re-run rows are replaced one by one; the other checks' rows stay. On
  a first load nothing changed, so only the unresolved calls to new names
  re-run: 6 ms on `gen`. The missing-argument diagnostics have their own
  source now, `call`.
- `--build-db` is `loadProject`, which is a refresh. Its summary line says
  how many files it removed, and how long the checks took when they re-ran.
- Include errors are not diagnostics (they never were; planned in §6.35). An includer of a
  removed file recompiles, and its unresolved `include is recorded, so it
  recompiles again once the file is back.
- Tests:
  - unit 1118 -> 1133: 10 `[refresh]` cases and the v18 migration. The
    cases cover:
    - a first load, then an unchanged one, with nothing read;
    - one `.svh` touched: exactly its includers;
    - a stat-only touch: nothing recompiled, the stat recorded;
    - a define change: all units;
    - a file dropped from the config;
    - a deleted include, and its return;
    - D3: a class removed and restored; a callee that gains a required
      argument; no checks when no declaration changed;
    - a config file that is now only `include`d.
  - Emacs 329/329, corpus 1563 / 31.

**S4 -- The initial load and compiles leave the message thread -- done 2026-11-07.**
- `ProjectRegistry::configFor` stops compiling. It parses the config,
  attaches the library DBs and returns. The project's files go to a new
  **background compile queue**, one worker thread on top of
  `compileCurrent`'s prepare / parse / commit, so each commit is a short
  lock.
- *Priorities:*
  1. the opened file's unit;
  2. files of open buffers;
  3. the units that declare what the open unit imports or extends;
  4. the rest, in config order.

  Rank 3 needs a name-to-file map before anything is parsed. A cheap text
  pre-scan of `package` / `class` / `module` / `interface` headers can
  supply it (it only orders the queue, so being wrong costs time, not
  correctness).
- didOpen stores the text and enqueues at the top rank. didSave enqueues
  too (its `includersOf` cascade already goes to the second debouncer).
  `ChangeDebouncer` stays for didChange and feeds the same queue.
- A library DB that `libraryDbSources` still has to build is built as a
  queue job, before the project's files. The project's own units can start
  meanwhile, with those library symbols missing for now.
- *Progress:* `window/workDoneProgress/create` + `$/progress` ("svlsp:
  indexing 340/1200"); lsp-mode shows these in the mode line.
- *No false diagnostics while indexing.* Until the initial load (or a
  refresh) finishes, the server holds back diagnostics that depend on other
  units:
  - declared-type 'reference' warnings;
  - missing-argument diagnostics;
  - unresolved instantiations.

  When the load finishes it runs those checks once and publishes them.
  Parse errors are published immediately. While indexing, completion
  answers `isIncomplete: true`, so the client asks again.
- Tests:
  - a unit case with a gated walker: hover on the opened file answers while
    the rest of the project is still parsing;
  - the queue order;
  - no 'reference' warning is published before the load ends;
  - an Emacs test on a project with a slow fixture: hover answers before
    the progress ends.

*Outcome -- done 2026-11-07.* Every compile runs on one background thread,
`CompileQueue` (`src/lsp/compile_queue.h`). The jobs:
- didOpen, the debounced didChange, didSave, and didSave's includers
  (forced; the old second debouncer is gone);
- a project's load: a `LoadProject` prologue, one `Unit` job per unit of
  its refresh plan, and a `FinishProject`.

A job pushed twice runs once: the better rank wins, and the flags merge.
- `ProjectRegistry::deferLoading`: in the server, `configFor` only parses a
  new config and queues its load.
- *The prologue:*
  - It builds missing `libraryDbSources` without the data mutex.
    **Changed from the plan:** before the project's units, not beside them.
    A unit compiled without its libraries' include dirs would need a
    recompile, and its macros would be missing, giving false parse errors.
  - It attaches the libraries, plans (S2), and does the removals.
  - It ranks the units with a text pre-scan (`src/lsp/load_order.h`):
    1. includers of an open document;
    2. open documents;
    3. declarers of a name an open document imports, extends or
       qualifies;
    4. the rest.
- *Held back while indexing:* the 'reference', 'call' and 'library'
  diagnostics. During a load, published diagnostics come from the DB with
  those sources filtered out. `FinishProject` runs the rest of the refresh
  (library resolution, the checks), then publishes every open document and
  every changed file that was published before.
  - A load's units publish only open files and files published before, so
    a load doesn't flood the client.
  - Completion answers `isIncomplete: true` while indexing.
  - Work-done progress shows "k/N units". An end that comes before the
    client has acknowledged the token is sent after the begin.
- **Added:** a request on a document waits for that document's own compile
  since didOpen or didSave. Without that, every Emacs test that opens a
  file and asks at once got an empty answer (128 failures): the old
  synchronous didOpen used to guarantee it. It waits for that one compile,
  not the load, so `gen_tb`'s during-load requests are answered after the
  opened unit, not after the project.
- **Added:** `workspace/executeCommand svlsp.waitForIndexing`. It is
  asynchronous, so it is not on the message thread, and it answers once no
  load is queued or running. `svlsp-test/wait-for-lsp` (Emacs) calls it, so
  the integration tests keep the old "whole project loaded" contract. Two
  tests that need other units (`-y` resolution, a cross-file kind
  tiebreak) depend on that. The early answers themselves are tested at
  the unit level and in `lsp_perf`'s during-load rows.
- Not done: library resolution (`-y` / `-v`) still runs under the data
  mutex at the end of a load, as `loadProject` did.
- Tests:
  - the queue: order, and merging;
  - the pre-scan;
  - a server case with a gated walker: the open file is published first,
    without the cross-file warning; hover answers while another unit is
    still parsing; the warning arrives with the load's end; progress goes
    begin ... end.

**S3 -- A file-backed project DB -- done 2026-11-07.**
- *Where:* a `"database"` key in `.svlsp.json`, a `-svlsp_db <path>`
  switch in `.f`, and `initializationOptions.svlsp.database` (it wins over
  the config). With no setting, the server keeps today's `:memory:` (D1).
  S3b, later, makes the XDG cache path the default.
- **One DB per server, not per project.** `m_db` is a single connection
  today. The first project's configured DB becomes the server's DB. A
  second project with a different DB setting falls back to sharing it
  (logged), until per-project DBs are needed.
- WAL journal mode (§6.20 item 2), `synchronous=NORMAL`.
- *One writer at a time:* `flock` on `<db>.lock`, held for the writer's
  whole life (a server or a `--build-db`).
  - The server finds a `--build-db` running: it opens the DB read-only and
    serves from it. When the lock is released, it takes the lock and runs a
    refresh. That is how "start the compile before the editor" gets early
    answers even mid-build.
  - `--build-db` finds a server holding the lock: it exits 0 with
    "svlsp pid N has it open; it refreshes itself", or waits with
    `--wait`.
  - A second server that finds another server holding the lock copies
    the DB into its own `:memory:` DB (online backup API), refreshes
    against disk and never writes the file (D2). Test: two servers on one
    DB; the second answers hover before its refresh ends, and the file's
    content is unchanged afterwards.
- *Startup:* open the DB. On a schema or version mismatch, or a mismatch in
  `project_info`, reset it. Then refresh (S2) in the background (S4) and
  serve meanwhile. With a fresh prebuilt DB, the refresh is a stat pass and
  the answers are complete at once.
- Unsaved buffer text is committed as today. Its hash differs from the
  file on disk, so the next start's refresh recompiles that unit.
  §6.20 readers see the buffer's state; document that.
- `--build-db <project config> --output <db>` already compiles a project.
  The new part is that the server opens that file as its own DB, instead of
  attaching it as a library.
- Tests:
  - the server restarts on a built DB and compiles nothing (counted with
    the controller's log stream);
  - the lock hand-over: a server sees the DB read-only during a build, then
    becomes the writer;
  - a version mismatch resets the DB;
  - an Emacs test: `--build-db` a fixture project, start, get a hover with
    no compile.

*Outcome -- done 2026-11-07.*
- *The setting:* `"database"` (`.svlsp.json`), `-svlsp_db` (`.f`) and
  `initializationOptions.svlsp.database`. Relative paths are resolved
  against the config, and `":memory:"` opts out.
- *The server's DB:* the first one chosen, while nothing has been compiled
  into memory yet. Otherwise it keeps memory and logs why.
- *Modes:*
  - **Writer:** holds `DbLock` (`src/db/db_lock.h`: `flock` on
    `<db>.lock`, which says "server <pid>" or "build-db <pid>").
  - **Waiting:** a `--build-db` holds the lock. The file is opened
    read-only and served. Before its next job, the queue waits for the lock
    and then reopens the file as the writer.
  - **Copy (D2):** another server holds the lock. The file is copied into
    `:memory:` with `sqlite3_backup` and never written.
  - A DB that can't be used falls back to memory.
- WAL and `synchronous=NORMAL` for file DBs, in the server and in
  `--build-db`. A `--build-db` switches back to `journal_mode=DELETE` at
  its end, so the file is self-contained for attaching, copying and
  archiving.
- *Version:* `LanguageServer::setVersion(SVLSP_GIT_VERSION)`. The string is
  the same one `--build-db` records ("(no doc comments)" appended without
  docs). A mismatch resets the DB.
- `--build-db` takes the lock. When a server holds it, it exits 0 ("svlsp
  pid N has it open; it refreshes it itself"). When another build holds it,
  it exits 1. `--wait` waits in both cases.
- Tests:
  - `DbLock`; `Database` copy, WAL and read-only;
  - four server cases:
    - a restart on a built DB compiles nothing;
    - another build's DB is reset;
    - the lock hand-over: hover served read-only while a build holds the
      lock, then a refresh as the writer that is written to the file;
    - D2: a second server refreshes in memory and leaves the file's rows
      alone.
  - Emacs `test_54_project_db.sh`: a `--build-db`, a fresh workspace, a
    hover, and no compile.

**S3b -- The XDG cache becomes the default DB (D1) -- done 2026-11-07.** A project with
no DB setting gets `$XDG_CACHE_HOME/svlsp/<hash of the config's absolute
path>.db`; `"database": ":memory:"` opts out. Tests: a project without the
key gets that path; two configs get two DBs; the opt-out keeps
`:memory:`.

*Outcome -- done 2026-11-07.*
- `ProjectRegistry::defaultDatabasePath`:
  `$XDG_CACHE_HOME/svlsp/<first 16 hex digits of the SHA-256 of the
  config's absolute path>.db`. It uses `~/.cache` when the variable is
  unset, and gives no path when `HOME` isn't set either.
- The server uses it for a project whose config names no `database`.
  `":memory:"` opts out. `initializationOptions.svlsp.database` still wins.
- Test runs never touch the user's cache:
  - the unit tests set `XDG_CACHE_HOME` to a directory of the run's own (a
    Catch2 listener in `tests/unit/main_test.cpp`);
  - so do `emacs-test-daemon.sh` (removed on exit) and `lsp_perf.py` (the
    workspace's `.xdg-cache`).
- The shared Emacs server now runs on a file DB, with requests going
  through the S5 reader, for the whole suite.
- Tests: two configs give two paths under the cache; a project without the
  key gets its file; `":memory:"` writes none. Unit 1146/1146, Emacs
  335/335. `perf-check` (small / uvm / gen_tb / uvm_src, now on file DBs
  by default): no regression. `gen_tb` gives 1.8 s to first diagnostics
  and 10.3 s to indexed; `uvm_src` 100.4 s.

**S5 -- The commit stops blocking requests -- done 2026-11-07.** This is what remains of
handoff "next step 1".
- One transaction per `commit`. The inner `BEGIN`/`COMMIT` pairs become
  `SAVEPOINT`s. Then a reader never sees half a unit.
- With a file-backed DB, requests use a **second, read-only connection**
  (with the same library DBs attached). WAL gives it the last committed
  snapshot, so `m_dataMutex` no longer guards DB reads, only the store and
  the registry. The commit can then take as long as it takes without
  stalling anything. Caveat: a request's queries must run in one read
  transaction, or two of its queries can see different commits.
- `:memory:` can't have a second connection that sees the same data, short
  of shared-cache mode with its table locks. There, split a commit into a
  few lock-released chunks only if S0 shows the 300 ms still matters.
- Measure with C9's 350 ms/char typing scenario: the max completion round
  trip (302 ms, a keystroke landing in a commit) should drop to the
  median.

*Outcome -- done 2026-11-07.*
- `Database::Transaction` (a named `SAVEPOINT`) wraps each `commit`, a
  refresh's removals (`begin`) and its `finish`. `SymbolDatabase`'s own
  `BEGIN` / `COMMIT` pairs became savepoints, so they nest inside.
- With the server as **Writer** of a DB file, requests go through a second,
  read-only connection (`m_readDb`). `LanguageServer::Request` picks
  the connection:
  - with the reader, it takes the request log's mutex (`m_readMutex`) and
    runs the request in one read transaction, so all of its queries see one
    commit;
  - otherwise, `m_dataMutex` and the writer, as before.
- The reader syncs itself when `m_commitGeneration` moved: it attaches what
  the writer attached, then clears its caches. Every commit and every
  removal step bumps the generation.
- Requests read `m_store` without a lock in reader mode: only the message
  thread writes it.
- `TimedLock` writes its log line under a mutex of its own.
- `:memory:` (the default) keeps `m_dataMutex`: a chunked commit was not
  needed (see the numbers).
- Measured with the new `tests/perf/uvm_src_db.json` (`uvm_src` with
  `"database"`): typing max 14.2 ms, against 13.8 ms in memory. At this
  scenario's typing pace no keystroke lands in a commit, so C9's 302 ms
  max doesn't show up in either case. The gain is in the design (a request
  never takes the writer's mutex); this scenario can't show it.
- Test: a reader on another connection sees a commit whole (nested
  savepoints included) or not at all. The S3 server cases already run
  their requests through the reader.

**S6 -- Noticing branch switches -- done 2026-11-07.**
- *`workspace/didChangeWatchedFiles`:* register it dynamically at
  `initialized` for `**/*.{sv,svh,v,vh,svi,f}` and the config file names.
  The many events of one checkout are coalesced (debounce about 500 ms)
  into **one** refresh. lsp-mode supports it through file-notify; large
  trees hit `lsp-file-watch-threshold` / inotify limits, which belongs in
  `docs/usage.md`.
- *`workspace/executeCommand svlsp.refresh`,* plus a `--rehash` variant
  that ignores stat data. It is also the manual fallback.
- Not built (D4): the server watching `.git/HEAD` itself. It is added only
  if a client lacks file watchers. `docs/usage.md` documents a
  `post-checkout` hook that runs `svlsp --build-db` for refreshing with no
  editor open (it defers to a running server, S3).
- Events for files the editor has open are ignored: the buffer is the
  truth. lsp-mode reverts the buffer on a checkout, which sends didChange.
- Tests: an Emacs test that swaps a fixture file on disk, sends the
  notification, and checks that definition moved and diagnostics changed;
  a unit case where 50 events give one refresh.

*Outcome -- done 2026-11-07.*
- At `initialized`, when the client supports dynamic registration, the
  server registers `workspace/didChangeWatchedFiles` for
  `**/*.{sv,svh,v,vh,svi,f}`, `**/.svlsp.json` and `**/svlsp.json`.
- Events on open documents are ignored. The others restart a 500 ms
  debouncer, which queues one `Refresh` per loaded project.
- A `Refresh` job:
  - rereads the config;
  - then runs the load's own steps (prologue, units, finish);
  - is pushed again after a load or refresh still in progress.
- `svlsp.refresh` refreshes every loaded project. With `"--rehash"`, the
  plan reads every file. A file whose content changed behind unchanged stat
  data loses its stat data, so the cache check reads it too.
- `docs/usage.md` covers background indexing, the project DB, file
  watching, lsp-mode's watch threshold and inotify, `svlsp.refresh`, and a
  `post-checkout` hook.
- Tests:
  - a server case: 50 events give one refresh that compiles only the
    changed file; an event on the open document gives none; `svlsp.refresh`
    refreshes and compiles nothing;
  - Emacs `test_55_watched_files.sh`: a file changed on disk and the
    notification; definition follows the moved declaration; the removed
    declaration's use gets its warning.
- Numbers after S2-S6 (release, AC; baselines refreshed: `gen_tb`,
  `uvm_src_db` new, `refresh_gen`, `refresh_uvm`):

  | | before (S0 / S1) | after |
  |---|---|---|
  | `gen_tb` open -> first diagnostics | 8.4 s | **1.8 s** |
  | `gen_tb` during-load documentSymbol | 8.4 s | 1.7 s (hover / completion on other units: answered, empty) |
  | `gen_tb` open -> indexed | 8.4 s | 10.9 s (see below) |
  | `uvm_src` open -> first diagnostics | 99.5 s | 99.2 s (one unit: the opened file's unit is all of it, F3) |
  | `gen` `--build-db` full build, disk | 59.0 s | **8.4 s** (WAL, one transaction per commit) |
  | `gen` switch A -> B | 7.0 s, stale | 5.0 s, same as a fresh build |
  | `gen` edit one included file | 0.6 s, stale | 1.9 s, same as a fresh build |
  | `uvm` every step | stale or 100 s | correct; 96-98 s (one unit) |

  `make perf-check` on `small` / `uvm` / `gen_tb` / `uvm_src`: no
  regression. **Open:** the whole `gen_tb` load takes 10.9 s against 8.4 s
  before S4: the queue's per-unit work (two `declarationsOfUnit` per unit,
  the pre-scan, held-back republishing) costs about 20 %. It is a candidate
  for S8.

**S7 -- Stale library DBs (closes §6.19's open question) -- done 2026-11-07.**
- `--build-db` records S1's per-file stat data and hashes in the library
  DB too.
- On attach and on every refresh, stat the library's files (UVM: 166, a few
  ms) and compare.
- *A `libraryDbSources` entry* (svlsp owns the cache): rebuild it in the
  background into `<cache>.tmp`, rename it into place, and re-attach under
  the writer. The rebuild is incremental, reusing the old file's rows
  through S2.
- *A `libraryDbs` entry* (someone else's archive): never rebuilt. Warn
  once, with `window/showMessage` and the log ("uvm.db is stale: 3 of 166
  files changed since it was built"), and add `svlsp --build-db --check`
  for CI.
- This is §6.19's "combination" shape: automatic where svlsp owns the
  cache, explicit where it doesn't.
- Tests: touch a library source, then the warning or rebuild happens; an
  attach-time check on an unchanged library reads no file contents.

*Outcome -- done 2026-11-07.*
- `checkLibraryDb` (`src/db/library_check.h`) checks a library DB against
  its sources:
  - Every file the DB recorded is stat'ed, read-only. A file is read and
    hashed only when its stat data changed or was racy.
  - It reports changed and missing files, and `describe()` gives "3 of
    166 files changed since it was built, e.g. ...".
  - A DB older than v17 has no stat data: its files are `unknown`, never
    stale.
- `--build-db` already recorded what it needs: since S1 its `files` rows
  carry the stat data and hashes.
- *A `libraryDbSources` cache* (owned by svlsp) is checked whenever it is
  resolved, which means every load and refresh, and every `--build-db`
  that depends on it. A stale cache is rebuilt:
  - under the cache's `DbLock`;
  - from a copy, `<cache>.tmp`, so it is incremental through S2;
  - then renamed into place.

  The server then re-attaches it (`SymbolDatabase::reattachLibraryDb`), on
  the writer and on the reader (S5).
- *A `libraryDbs` archive* is never rebuilt. A stale one gets one
  `window/showMessage` warning per session, and a stderr line.
- `svlsp --build-db <config> --output <db> --check`: exit 0 when up to
  date, 1 when stale, 2 on an error. It counts as stale when:
  - the DB is missing, of another schema or of another svlsp build;
  - a library it uses is stale;
  - a refresh would compile or remove anything.

  The refresh plan runs in a transaction that is rolled back, so nothing is
  written.
- `svlsp.waitForIndexing` now also waits for documents opened or saved and
  not yet compiled. A file outside any project has no load to wait for,
  which left a race in Emacs `test_10`.
- Tests:
  - an unchanged library reads no file; an edit, a same-text touch and a
    deletion each behave right;
  - a stale owned cache is rebuilt in place;
  - `--check`: up to date, another build, an edit, no writes, a missing DB;
  - a server case: a stale archive is reported once.

  The "existing cache is reused" case now builds its cache for real, since
  a fake one records a file that doesn't exist. Unit 1145/1145, Emacs
  335/335, corpus 1563 / 31, `test-integration-uvm` 15/15.

**S8 -- Later, if S0's numbers ask for it -- measured 2026-11-07.**
- *Several parse workers for the initial load.* Commits stay one at a time;
  parses run in parallel. Memory is the limit: about 3 GB peak for a
  UVM-sized unit, which matters on the shared server with a memory cap per
  user (§6.33).
- *A content-addressed unit cache* keyed by `inputs_fp`, so switching
  A -> B -> A recompiles nothing the second time. The rows live in shared
  tables, so this needs per-unit row sets that can be swapped in.
  Considerably larger.

*Outcome -- 2026-11-07: measured. Parallel parsing is built, opt-in; the
content-addressed cache is not built.*
- **Parallel parsing** (`ProjectRefresher::apply(..., jobs)`, `--build-db
  --jobs N`):
  - Up to N units are prepared in plan order and parsed on other threads
    (`CompilationController::parseBuffered`, with its log lines buffered
    and written at commit).
  - They are committed one at a time, in plan order.
  - Before each commit, `parseStillValid` compares the unit's inputs key
    now with the one it was parsed with. When an earlier commit gave the
    unit an include context, it is prepared and parsed again, so the
    result never depends on the overlap.
  - A test checks that 4 jobs commit exactly the rows of 1. On `gen` the
    two DBs are row-for-row identical.
- **The numbers ask for less than expected.** `gen` (122 units, release,
  tmpfs) spends 4.2 s parsing and **4.8 s committing**. The commit is
  mostly the per-unit cross-file checks; S2 measured them at 3.1 s for
  calls and 0.9 s for types. Results:

  | `--jobs` | wall | user | peak |
  |---|---|---|---|
  | 1 | 8.4 s | 8.3 s | 92 MB |
  | 2 | 8.5 s | 9.7 s | 142 MB |
  | 3 | 7.7 s | 13.2 s | 198 MB |
  | 4 | 7.4 s | 13.8 s | 239 MB |
  | 8 | 9.8 s | -- | 296 MB |

  The parses slow each other down: user time grows faster than the
  overlap pays. So the default stays 1, and `--jobs` is there for
  experiments. The server's load still parses one unit at a time, in its
  parse worker.
- **The real lever is the commit's checks.** In a first load they run
  against a partial DB anyway, and S2's selective recheck catches what
  they missed. Deferring them to the load's end, and running them on
  several read-only connections (S5's reader shape), would take the 4 s
  off the serial path. That is the next step if load time matters again.
- **The content-addressed unit cache is not built.** It would let A -> B
  -> A recompile nothing the second time. On `gen` a switch costs 5.0 s;
  on UVM, a single unit, it would save the 97 s, but there the answer is a
  library DB (S0 F3, S7). It needs per-unit row sets that can be swapped
  in and out of shared tables, which is far larger than the gain.
- **Still open from S4:** the server's whole `gen_tb` load is about 20 %
  slower than before S4 (10.3-10.9 s against 8.4 s). Each unit also runs
  two `declarationsOfUnit` queries, the pre-scan, and the held-back
  republishing. Profile it before changing it.

#### Decisions (made 2026-11-07, the user took the recommendations)

- **D1 -- The default DB location: opt-in first, the XDG cache later.**
  In S3 a file-backed DB exists only when a project configures one
  (`"database"`, `-svlsp_db`, `initializationOptions.svlsp.database`);
  with none, the server keeps `:memory:`. Once S3 has been used for a
  while, a follow-up (S3b) makes the default
  `$XDG_CACHE_HOME/svlsp/<hash of the config's absolute path>.db`
  (`~/.cache` when the variable is unset). Nothing appears in the user's
  tree, and two checkouts of one repo get two DBs because their paths
  differ. `.svlsp/` beside the config was rejected because it puts a file
  in the tree that users would have to gitignore.
- **D2 -- Two servers on one DB: the second one copies it and never writes
  it.** The server that can't get the writer lock copies the file into its
  own `:memory:` DB with SQLite's online backup API
  (`sqlite3_backup_*`; WAL lets that run beside the writer). It then
  refreshes against disk (S2) and works exactly as today's in-memory
  server does. That gives it a warm start without two writers. This
  states the recommendation exactly: attaching the file read-only next to
  a `:memory:` DB the second server writes into would give every file
  both servers compile two sets of rows. A shared daemon (§6.5) stays out
  of scope.
- **D3 -- Cross-file diagnostics after a refresh: store the inputs and
  re-run the checks; the name index comes later.** Each unit's type refs
  (`TypeRefRecord`) and call records (`CallRecord`) go into a new table
  (`unit_checks`, file_id + kind + the record's fields, cascade-deleted
  with the file). After any refresh that changed declarations, the
  declared-type check and the missing-argument check run over **every**
  unit, from those stored records, without re-parsing anything. A refresh
  "changed declarations" when the (scope, name, kind) set of a recompiled
  unit differs before and after. The declared-type check costs 294 ms on
  all of UVM; S0 measures both checks on `uvm_src`. Targeting only the
  units that name a changed declaration (the §6.4 name index, §6.21
  "Open") is a later step. Leaving unchanged units' diagnostics stale was
  rejected: a branch switch changes far more than an edit, and the
  staleness would show. The same stored records serve S4's "run the held
  back checks once the load ends".
- **D4 -- The branch-switch signal: `workspace/didChangeWatchedFiles` plus
  `svlsp.refresh`.** The server's own `.git/HEAD` watch is not built. It
  is added only if a client turns out to lack file watchers. A
  `post-checkout` hook running `svlsp --build-db` stays a documented
  option for users who want the DB refreshed with no editor open (it
  defers to a running server, S3).

#### What other work must know

After S1:
- A compile's cache key is `files.inputs_fp`, not the primary's
  `content_hash`. Anything that rewrites a file's rows outside a compile
  of it must clear that file's `inputs_fp` (`upsertFile` with another
  hash does), or its next compile reuses a result that no longer matches
  the DB.
- Something new that a compile's result depends on must go into the
  inputs key (`configKey` / `addContext` in `compilation_controller.cpp`).
  The include dirs are deliberately not in it: they count through
  `include_directives`.
- `file_includes` holds every file a unit read, not only those with rows.
- `IncludeSite` is once per file now (the first `include of it), carrying
  its identity. `PreprocessorResult` has a sixth member,
  `includeDirectives`; the tests' structured bindings name it `dirs_`.
- Store a content hash only through `contentHash` (SHA-256 hex).

After S2-S6:
- **Every compile in the server goes through `CompileQueue`**
  (`enqueueCompile`). Nothing may compile on the message thread. A job
  that needs the data mutex takes it only for prepare and commit.
- A project load or refresh is a `ProjectRefresher` plan whose units are
  queue jobs. Something new that a unit's compile changes must be
  recorded through `ProjectRefresher::unitCompiled`.
- **While indexing (`indexing()`), diagnostics with source 'reference',
  'call' or 'library' are not published.** A new cross-file diagnostic
  must use a source of its own and be added to that list. Missing-argument
  diagnostics are 'call' now, no longer 'compile'.
- A check that reads other units must store its inputs in `unit_checks`
  and re-run from them in `recheckUnits`, or a refresh leaves it stale.
- With a file DB, requests read `m_readDb` (another connection), not
  `m_symbolDb`. Use `Request` in a handler; never `m_symbolDb` directly.
  `DocumentStore` locks itself and returns copies.
- A write outside `commit` that a reader must see whole goes in a
  `Database::Transaction`. `ATTACH` can't run inside one.

### 6.35 Include Errors as Diagnostics

**Status:** done 2026-11-08 (P0-P4; see each "outcome"). Started
the same day, at the user's request.
Decisions I1-I4 taken 2026-11-08: the user took the recommendations. The
`` `include `MACRO `` form is a separate item, §6.36. Found in §6.34 S2: a file
that `include`s a removed or misspelled file shows nothing wrong. Only
the symbols the include would have given are missing.

**What the code does today (read 2026-11-08, at b24503c):**
- `SvPreprocessor` puts every problem into `PreprocessorResult::errors`.
  These are plain strings, with no file, line or column. Nothing turns them
  into diagnostics; the only reader is S1's `includeFailed`, which uses
  them to skip caching a unit whose include failed.
- The include errors (`processInclude` and the `include branch of
  `processSource`, `src/compiler/sv_preprocessor.cpp`):
  - not found: `` `include: cannot find "x.svh" `` (`kIncludeNotFound`);
  - a cycle: `` `include: cycle detected for "..." ``;
  - nesting deeper than 16: `` `include: depth limit exceeded (cycle?) ``;
  - an unreadable file: `` `include: cannot open "..." ``;
  - a malformed directive, `` `include: missing or malformed filename ``.
    This covers `` `include `MACRO ``, which is not supported.
- `processInclude` already knows where the directive is: `currentFile`,
  `includer` and `line`, the same data `IncludeSite` records.
  `IncludeDirective` (S1) records the name, the file it is written in and
  the resolution, but not the line.
- The other preprocessor errors (undefined macro, wrong argument count,
  `` `else `` without `` `ifdef ``, ...) are dropped the same way. They are
  out of scope here; see I3.
- S1 / S2 handle a missing include correctly. The unit is reused while the
  file stays missing. When it appears, the directive re-resolves and the
  unit recompiles. A refresh that removes a file recompiles its includers.
  So once the error is a stored diagnostic, it appears and disappears at
  the right times without new invalidation logic.

**Decisions (taken 2026-11-08, the recommendations):**
- **I1 -- Severity** (malformed changed to Error by §6.36, 2026-11-08):
  Error for not found, cycle, depth and unreadable
  (recommended). The unit really is compiled without that text, as
  simulators treat it (VCS, Xcelium and Verilator all stop). The
  alternative, Warning, understates a compile that is missing code.
  Malformed directives: Warning. Until §6.36 lands that includes
  `` `include `MACRO ``, which svlsp doesn't support yet; the code itself
  isn't wrong.
- **I2 -- Files outside any project:** not reported (recommended). Such a
  file has no include dirs, so every `` `include "uvm_macros.svh" `` would be
  an error, on every UVM file opened on its own. Only units compiled under
  a project config (`Prepared::checkTypes`, the same condition as the
  declared-type check) report them. The alternative is a Hint ("svlsp
  can't find x.svh; add it to a project's includeDirs"); it is noisier, but
  it tells a user without a config why symbols are missing.
- **I3 -- The other preprocessor errors:** later, as a stage of their own
  (P4), after P0 has counted them on the corpus (recommended). "Undefined
  macro" in particular depends on defines the config may not list, and on
  macros from library DBs, so it needs its own noise check.
- **I4 -- Where it sits:** on the `include line of the file that holds
  the directive. That may be an included file, not the unit's primary. The
  range runs from the backtick to the end of the file name (recommended),
  so the squiggle covers the directive, not the whole line.

**Stages:**

**P0 -- Count first.** Before changing anything, log every preprocessor
error with its kind:
- the UVM corpus, as a project (`uvm.sv`, `includeDirs .`);
- the generated `gen` project (variants A and B);
- the Emacs fixtures under a config (`full_project`, `multifile_project`,
  `kind_tiebreak`, ...);
- the UVM fixture of `test-integration-uvm`.

The expectation is zero include errors on UVM and `gen`. Anything else is
either a real finding or a resolution bug, to fix before P2. Record the
numbers here.

**P0 outcome (2026-11-08, at 1d71838, release):** no include errors
anywhere. Counted with a temporary, uncommitted stderr dump of
`preprocessed.errors` in `commit`, under `--build-db`:

| Input | Units | Include errors | Other errors |
|---|---|---|---|
| UVM corpus, `.svlsp.json` (`uvm.sv`, `includeDirs .`, `UVM_NO_DPI`) | 1 (167 files) | 0 | 19 |
| UVM corpus, `+incdir+` `.f`, no defines | 1 | 0 | 19 (the same) |
| `gen` variant A / B (`tools/gen_perf_project.py`, UVM library DB) | 380 / 380 | 0 / 0 | 0 / 0 |
| Emacs fixtures `full_project`, `kind_tiebreak`, `multifile_project`, `typeref_proj` | 6, 3, 2, 2 | 0 | 0 |
| `test-integration-uvm`'s `uvm_tb.sv` (library DB) | 1 | 0 | 0 |

A two-line file with a missing and a `` `include `FOO `` gave both
expected messages, so the dump does see include errors. P2 shows nothing
new on any of these inputs.

The 19 other errors are all one known gap (§"Preprocessor" in
handoff.md): a conditional inside a `` `define `` body is not evaluated.
Its directives reach the expansion as text and are reported as undefined
macros: 9 `` `endif ``, 8 `` `ifndef ``, 1 `` `ifdef ``, 1 `` `else ``, from
`m_uvm_field_begin`, `m_uvm_field_op_begin` and
`m_warn_if_no_positive_ops` (`macros/uvm_object_defines.svh`). Reproduced
with a three-line macro. **For P4:** an "undefined macro" diagnostic
would flag these 19 sites on clean UVM. That gap has to be fixed first,
or the compiler-directive names must be excluded from the check. Apart
from that gap, UVM has no undefined-macro, argument or unbalanced-
conditional errors.

**P1 -- Positions for preprocessor errors.**
- A new `struct PreprocessorError { std::string message; std::string file;
  int line; int column; int endColumn; Kind kind; }`. `file` is "" for the
  compiled file, as `ParseRecord::file`. `Kind` is IncludeNotFound,
  IncludeCycle, IncludeDepth, IncludeUnreadable, IncludeMalformed, or Other.
- `PreprocessorResult::errors` becomes a vector of these. Its 33 uses in
  `test_sv_preprocessor.cpp` and `includeFailed` change with it: the kind
  replaces the string-prefix tests, and `kIncludeErrorPrefix` /
  `kIncludeNotFound` go.
- Each include error gets the directive's file and line (`mapFile`,
  `lineNo`, as `IncludeSite`). The columns come from the line's text: the
  backtick, and the closing quote or `>`. The cycle and depth errors point
  at the directive that would have recursed, in the file that holds it.
- The other errors get the position of the line they are found on where
  `processSource` has it, else line 1. P1 only records them.
- **Guarded headers that include each other are not a cycle.** Today
  `processInclude` refuses any file already on the include stack, before
  reading it. Guarded `a.svh` <-> `b.svh` is fine in a simulator (the
  second visit's `` `ifndef `` is false), but svlsp reports a cycle. Once P2
  publishes these, that is a false Error. Fix: a file may be on the stack
  twice. Only a third entry is a cycle, because it means the second visit
  reached the same `` `include `` with nothing guarding it. The unguarded
  self-include and the unguarded pair still give one cycle error each, at
  the directive of the second visit.
- Tests: the `[include-errors]` cases in `test_sv_preprocessor.cpp`
  (written 2026-11-08, before P1). They pin each kind's message and show
  that the rest of the unit is still processed:
  - missing, also inside an included file;
  - self and mutual cycle;
  - a plain re-include is no error;
  - the depth limit (17 levels are read);
  - unreadable (mode 000);
  - six malformed shapes, `` `include `MACRO `` among them;
  - several errors, in order.

  P1 adds each error's file, line and range to them, and removes
  `[!shouldfail]` from "guarded headers that include each other are not a
  cycle". The S1 `[file-identity]` cases still pass: the cache still never
  reuses a failed include other than not-found.

**P1 outcome (2026-11-08):**
- `PreprocessorError` / `PreprocessorResult::errors` are as planned.
  Messages are unchanged.
- Positions: `kIncludeErrorPrefix` / `kIncludeNotFound` are gone, and
  `includeFailed` tests the kind with the same rule as before: any include
  error but not-found. The macro-expansion helpers still collect plain
  messages (`Ctx::pending`); `processSource` gives them the line they came
  from (`pendingAt`): kind Other, columns 0 to the line's end.
- The conditional errors cover their directive. "unterminated `ifdef" is
  at the outermost block left open: `CondEntry` records where each block
  opens.
- Cycles: a file may be on the include stack twice, and a third entry is
  the cycle.
- Tests: the 12 `[include-errors]` cases have kind, file, line and range.
  New cases cover an indented `<...>` directive with a trailing comment,
  and the Other errors' lines. The guarded mutual include passes, so
  `[!shouldfail]` is gone.
- No output changes on any input: P0 found no cycle there, and positions
  are not stored. No corpus rerun was needed.
- Verified: unit 1159/1159, release 0 warnings, Emacs 335/335.
  `test_37` (an included file's diagnostics) failed 2 of 3 full runs and
  passed alone and in a 00-37 run; HEAD passed its one full run. It looks
  like a timing flake. Recheck it with P2, which adds diagnostics on
  included files.

**P2 -- Include errors are diagnostics.**
- `commit` writes them with a new source, `'include'`, on the file each
  belongs to (I4). Only under a project config (I2), and with the I1
  severities. The primary's rows join `commit`'s return value, as the
  'call' rows do.
- They are not held back while indexing (§6.34 S4): they depend only on
  the unit's own files and the include dirs, and the library DBs' include
  dirs are merged in before any unit compiles (the S4 prologue). Not in
  the held-back list.
- A cache hit returns them from the DB like any other row. Every case of
  "the include appears / disappears" is already a recompile (S1 / S2), and
  a recompile replaces them.
- An included file whose rows another unit's compile wrote gets that
  unit's include errors. That is the same rule as every other row of an
  included file (the last compile wins).
- Tests (unit, through `CompilationController` and `ProjectRefresher`):
  - a missing include under a config is an Error at its line and range;
    without a config, nothing;
  - creating the file and refreshing (S2) clears it; deleting it and
    refreshing brings it back. This is the §6.34 S2 case that motivated
    the plan;
  - a missing include in an included `.svh` lands on the `.svh`;
  - a cycle, and the depth limit;
  - a malformed directive is a Warning;
  - a cache hit still reports it.

**P2 outcome (2026-11-08):**
- `commit` writes the include errors as `'include'` rows: severity 2 for
  IncludeMalformed, 1 for the rest. Only under a config
  (`parsed.checkTypes`). The rows are replaced on the primary and on every
  file the unit read that had or has some, and such a file joins
  `includedFiles`, so the server republishes it even when it has no other
  rows (a wrapper of `include's whose error goes).
- The primary's rows join `commit`'s return value. A cache hit returns
  them from the DB with their range.
- **Range: schema v19**, `diagnostics.end_col` (0 = one character, as
  before), `ParseError::endColumn` (encoded by the worker) and
  `DiagnosticRow::endCol`. `buildDiagnostic` ends the range there, and
  `diagnosticsDigest` covers it, so a refresh reports a changed range. No
  comment may sit between `severity` and `end_col` in the DDL: SQLite's
  `DROP COLUMN` rewrites that text, and the migration test drops it.
- Tests: new `tests/unit/db/test_include_diagnostics.cpp` (9 cases: the
  range, no config, a Warning, in an included file, a wrapper file
  cleared, cycle and depth, a cache hit, refresh appear / disappear), the
  v19 migration, `buildDiagnostic`'s range, the worker round trip with a
  set `endColumn`, and the refresher's deleted-include case, which now
  checks the diagnostic.
- No change on real inputs: UVM `--build-db` has 18737 symbols and no
  diagnostic rows; `gen` A has 9439 symbols and 18 `'context'` rows, the
  same as P0's v18 builds.
- Verified: unit 1169/1169, release 0 warnings, Emacs 335/335 (`test_37`
  passed), `test-integration-uvm` 15/15 (`SVLSP_BIN` must be absolute),
  corpus 1563 / 31 (log `build/release/corpus_2026-11-08.log`), `make
  perf-check` small / uvm no regression.

**P3 -- Editor round trip.** An Emacs test in its own workspace, like
`test_55`:
- a project whose file includes `missing.svh`: the diagnostic shows at the
  directive;
- write `missing.svh` and send the watched-file event: the diagnostic goes,
  and its symbols resolve;
- delete it again: the diagnostic is back.

Also `docs/usage.md`: what the diagnostics say, and that files outside a
project don't get them (I2).

**P3 outcome (2026-11-08):** new `tests/integration/test_56_include_errors.sh`,
in its own workspace:
- the missing include is an Error over 2..27 on line 1;
- writing the file (a watched-file "created") clears it, and `ie_c`
  resolves into the new file;
- deleting it brings the Error back.

A trap for such tests: `(lsp-diagnostics t)` returns the current
buffer's workspace's diagnostics, so call it from inside the file's
buffer. `docs/usage.md` has a new "Include errors" section: the five
messages and their severities, and that files outside a project get none
(I2). Emacs **338/338**. §6.35's core is done; P4 remains.

**P4 -- The other preprocessor errors (I3), and the conditional-in-
`define` gap.** Decided 2026-11-08 (the user): P4 fixes the gap P0 found.
Today a `` `ifdef `` / `` `ifndef `` / `` `elsif `` / `` `else `` /
`` `endif `` inside a `` `define `` body is not evaluated. Both branches
are concatenated, and the directives reach the output as text and are
reported as undefined macros: 19 sites on UVM (`m_uvm_field_begin`,
`m_uvm_field_op_begin`, `m_warn_if_no_positive_ops`).
- **First, the gap:** expanding a body evaluates its conditionals against
  the macros defined at the expansion point, as simulators do. Only the
  active branch is kept, and nesting works. The expansion's line count and
  column shifts must still map back to the invocation. Unit cases: each
  directive, nesting, a condition that depends on a define made after the
  `` `define `` but before the use, and the three UVM macros' shapes. On
  UVM the 19 errors go to 0, and the corpus symbol / diagnostic pins move
  only where the dropped branch held declarations (to be checked against
  a simulator's reading).
- **Then the errors:** the same positions as P1 and a source of their own,
  `'preprocess'`: undefined macro, argument errors, and unbalanced
  `` `ifdef `` / `` `else `` / `` `endif ``. With the gap fixed P0 counts 0
  of these on UVM, so "undefined macro" no longer fires on clean UVM. A
  noise check on the other inputs is still due: some macros are defined
  only for certain tools, and the corpus config defines `UVM_NO_DPI`. A
  Warning may fit better than an Error; decide that with the recount.

**P4 outcome (2026-11-08):**
- **The gap is fixed.** `evalConditionals` (`sv_preprocessor.cpp`) runs
  on every expanded body: after a function-like macro's parameters are
  substituted, before token-pasting and the rescan. It keeps the active
  branches of `` `ifdef `` / `` `ifndef `` / `` `elsif `` / `` `else `` /
  `` `endif ``, against the macros defined at that use. String literals
  are text, `` `" `` markers pass through, and each directive becomes one
  space. A body is one line, so the source map and line count are
  unchanged.
- **Unbalanced conditionals in a body** are errors "... in the body of
  macro `` `M ``", at the line of the use.
- **Strings, found on the way:** `expandStr` expanded macros inside
  ordinary string literals, which IEEE 1800-2017 22.5.1 forbids. It no
  longer does.
- **UVM:** 19 errors -> 0. One phantom Signal is gone, the corpus symbol
  pin moves 18737 -> 18736 (`test_hover_uvm.cpp`), and the other differing
  rows are the same names with shifted anonymous-block ids, all on one
  expanded line (`uvm_reg_mem_hdl_paths_seq.svh:67`). The phantom was
  `behavior` of type `UVM_LEGACY_FIELD_MACRO_SEMANTICS`, from
  `` `ifdef UVM_LEGACY_FIELD_MACRO_SEMANTICS behavior = ... `` once the
  directive was dropped. It is very likely §6.21 step 2's "one
  macro-expanded phantom".
- **The other errors** are `'preprocess'` diagnostics, under the same
  rules as `'include'`: project only, on the file each is in, and not held
  back. All are Errors, an undefined macro (new kind `MacroUndefined`)
  too. The first version made it a Warning, because the config may lack a
  define the build passes; the user decided on Error (2026-11-08), as
  simulators do. A message-only error covers its line from the first non-blank
  character to the end of its code. A conditional directive's error covers
  the directive.
- **Range bug fixed:** P1 took offsets from `stripLineComment`, which
  trims, so an indented directive with a trailing comment got a short
  range. `codeOf` is the untrimmed cut.
- **Recount:** 0 preprocessor errors of any kind on UVM, `gen` A / B, the
  four fixture projects and `uvm_tb.sv`. So no Warning or Error appears on
  any of them.
- **Tests:**
  - 11 `[define-cond]` preprocessor cases: each directive, `elsif`
    chains, nesting, evaluation at the use, nested macros, strings, the
    three UVM shapes, the source map, unbalanced bodies, a macro in a
    string;
  - kinds and ranges;
  - 5 `[preprocess-diags]` controller cases;
  - `test_56` gained "an undefined macro is an Error over its line".
- **Verified:** unit 1187/1187, release 0 warnings, Emacs 339/339,
  `test-integration-uvm` 15/15, corpus 1563 / 31 (log
  `build/release/corpus_2026-11-08b.log`), `perf-check` small / uvm no
  regression.

**What other work must know:**
- Diagnostics have one more source, `'include'`. It is not cross-file, so
  it is not held back while indexing.
- A new preprocessor error needs a `Kind` and a position, or it is never
  shown. `'preprocess'` is the source of the non-include ones (P4).
- Macro bodies are run through `evalConditionals` at each expansion;
  string literals are never macro-expanded.
- A diagnostic can have a range (schema v19 `end_col`,
  `ParseError::endColumn`); other sources may now use one too (§6.21's
  open "name-length ranges").

### 6.36 `` `include `` Through a Macro (`` `include `FILE ``)

**Status:** done 2026-11-08 (see "Outcome" at the end of this section).
Planned the same day at the user's request, as an item separate from
§6.35.

**Why.** IEEE 1800-2017 22.4 allows the file name of an `` `include `` to
come from a macro: `` `define HDR "agent_cfg.svh" `` then
`` `include `HDR ``. Testbenches use it to pick a configuration header per
build. Today `processSource` only takes a name that starts with `"` or
`<`. Anything else is `` `include: missing or malformed filename ``, the
file is skipped, and its symbols are missing.

**What the code does today (read 2026-11-08):** the `include branch of
`processSource` (`src/compiler/sv_preprocessor.cpp`) trims the rest of
the line and reads a quoted or angle-bracketed name. Macro expansion
(`expandStr`) runs only on code lines, never on a directive's argument.

**Plan:**
- *Expansion:* when the argument starts with a backtick, expand it with
  the macros defined at that point. That is `ctx.macros`, so the result
  depends on the order of `` `define `` and `` `include ``, as it does for
  a simulator. The result must be one quoted or angle-bracketed name;
  anything else is malformed. Function-like macros with arguments
  (`` `include `PATH(agent) ``) work the same way, through `expandStr`.
- *Errors* (§6.35's kinds and positions):
  - an undefined macro is an Error, "`include: macro `HDR is not defined";
  - an expansion that is not a file name is a malformed directive, Error.
    §6.35 I1's Warning applies only to forms svlsp doesn't support, and
    this one will be supported.
  - The range covers the macro reference.
- *File identity (§6.34 S1):* `IncludeDirective::name` records the
  expanded name, so the cache check re-resolves what was actually
  included. A macro that changes is covered by the inputs already:
  - defined in the config, it is in the inputs key;
  - in the primary or an included file, it is in that file's hash;
  - in an includer's unit (an include context), it is in `addContext`'s
    macros.
- *Load order (§6.34 S4):* the text pre-scan doesn't expand macros, so an
  include through a macro is not seen there. That only costs ordering, not
  correctness. Note it in `load_order.h`.
- *Navigation, optional:* definition on `` `HDR `` in the directive already
  goes to the macro (§6.29). Definition on the directive itself, opening
  the resolved file, would be new for both forms; it is left for later.
- *Tests:*
  - `` `include `HDR `` with `HDR` defined in the file, in an included
    header, and in the config's defines;
  - a function-like macro;
  - `HDR` redefined between two includes;
  - undefined, and expanding to something that is not a file name;
  - the S1 cache: changing the define recompiles, an unchanged one is a
    hit;
  - an Emacs fixture: a symbol from the macro-included header resolves.

**Order:** after §6.35 P1, which gives the errors their positions and
kinds; it is independent of P2-P4.

**Outcome (2026-11-08):**
- **The include branch of `processSource`:** an argument starting with a
  backtick is expanded by `expandStr` with `ctx.macros`. The result must
  be exactly one `"name"` or `<name>` (a shared `quoted` helper). Then it
  goes through `processInclude` like a written name, so
  `IncludeDirective::name` records the expanded name.
- **Errors**, kind IncludeMalformed, over the macro reference (backtick to
  the end of the code):
  - "`include: macro `HDR is not defined";
  - "`include: `HDR does not expand to a file name (got: ... | the
    expansion's own error)".

  A not-found expanded name is a not-found error over the whole directive.
- **Severity:** with `` `include `MACRO `` supported, §6.35 I1's Warning
  for a malformed directive no longer has a reason. Every include error is
  an Error now.
- **Cache:** the plan's analysis held. A config define is in the inputs
  key, and a define in an included header is in that file's hash. Both
  are tested: the config change recompiles and an unchanged one is a hit;
  a header change recompiles through a refresh.
- **Load order:** `load_order.h` notes that the pre-scan doesn't see
  macro includes.
- **Tests:**
  - 8 `[include-macro]` preprocessor cases: in the file, angle brackets
    with an indent and a comment, from a header, from the config,
    function-like with stringification and pasting, redefinition, not
    found, undefined, four bad expansions;
  - 3 controller cases;
  - `test_56` gained "a class from a header included through a macro
    resolves";
  - the old "`include `MACRO is malformed" case is gone, and the malformed
    severity checks are now 1.
- **Real inputs:** UVM and `gen` have no `include `MACRO; their builds are
  identical row for row.
- **Verified:** unit 1198/1198, release 0 warnings, Emacs 340/340,
  `test-integration-uvm` 15/15, corpus 1563 / 31 (log
  `build/release/corpus_2026-11-08c.log`), `perf-check` small / uvm no
  regression.
- **Left for later**, as planned: definition on the directive itself
  (opening the resolved file).

### 6.37 The Import Check (`import p::x` of a Name `p` Doesn't Have)

**Status:** done 2026-11-14 (see "Outcome").

**Why.** Found on the user's `policy` project (2026-11-14): a typedef
written the wrong way round (`typedef policy_queue_t policy_bases[$];`)
declared `policy_bases`, not `policy_queue_t`. The §6.21 check flagged each
use of `policy_queue_t`, but not `import policy_api_pkg::policy_queue_t;`
itself, which is where a simulator stops and where the user looked.

**Decisions (2026-11-14):**
- `import p::x;` / `export p::x;` whose package doesn't provide `x` is a
  Warning (as §6.21's: a gap in what svlsp records must not turn into an
  Error), "'x' is not declared in package 'p'", "(declared in q, ...)"
  added when other packages declare it. Over the name.
- `import p::...` of a package no DB declares: "unknown package 'p'", over
  the package name. `std` is never flagged.
- "Provides": `p` declares `x` (any row in scope `p`, library DBs
  included), or exports it: `export q::x`, `export q::*` of a `q` that
  provides it, or `export *::*` (taken to cover anything).
- Source `'import'`, subject `"p::x"`, only under a project config and
  only with a TypeChecker set (it rides §6.21's switch); held back while
  indexing.

**Outcome (2026-11-14):**
- **Walker:** `ImportRecord` gained `column` (the item's; a wildcard's is
  the package's) and `pkgColumn`, in the worker encoding too. `export *::*`
  is recorded as an export of package `*` (it was dropped);
  `findSymbolsVisibleAt` finds nothing in scope `*`, so visibility is
  unchanged.
- **Rows the check needed** (probed first: an `import` of each would have
  been a false Warning): new leaf kinds `Sequence`, `Property`, `Let`,
  `Checker` (document symbol / completion kinds Function or Module; not
  Value, Callable or TypeLike); `nettype T name;` is a `Typedef` with
  detail T, and its data type a type reference.
- **Check:** `importProblem` (compilation_controller.cpp) over
  `SymbolDatabase::packageKnown` / `packageProvides`. Run at commit after
  the §6.21 check (`runImportCheck`); `refreshImportDiagnostics` re-checks
  other files' rows after every commit and replaces or deletes them (a
  row's message tells whether it is over the package). Stored as
  `unit_checks` kind `"imports"`, so `recheckUnits` re-checks an import
  whose package or name a refresh changed. `SubjectDiagnosticRow` gained
  the message. The inputs key's `types` field became `types+imports`, so
  units cached before the check are recompiled once.
- **Tests:** 3 listener cases (columns, `export *::*`, the new kinds), 10
  `[importcheck]` controller cases, 1 refresher case, `test_57` (Emacs:
  the Warning's range and message, cleared by an edit). Two §6.21 cases
  now also get an import Warning; their fixture counts only 'reference'
  ones.
- **Real inputs:** UVM `--build-db` 0 diagnostics, 18736 symbols (no
  sequences, properties, lets, checkers or nettypes). `policy`: with the
  original typedef, `policy_mixin.sv:16` is flagged; it also reports
  `type_wrapper_pkg` unknown (its file isn't in the config's `files`).
- **Verified:** unit 1212/1212, release 0 warnings, Emacs 342/342,
  `test-integration-uvm` 15/15, corpus 1563 / 31 (log
  `build/release/corpus_2026-11-14.log`), `perf-check` small ok. `uvm`
  flagged edit -> diagnostics (server 34.7 -> ~48 ms) and typing p90
  against its 2026-10-26 baseline, but HEAD (e6a3ae6, built in a
  worktree) measures the same, alternated twice: edit server 49.1 / 41.6
  ms (HEAD) vs 47.4 / 40.1 (this change). The baseline predates later
  work; refresh it with `make perf-baseline SCENARIO=uvm`.
- **Exports are followed into library DBs** too
  (`SymbolDatabase::exportsOfPackage`, every schema), unlike
  `findSymbolsVisibleAt`'s chain: a library package re-exporting another
  would otherwise be a false Warning. Tested.
- **Left open**, as for §6.21: an edit removing a name re-flags importers
  only at a refresh or their recompile, not at once (§6.4 name index).

---

### 6.38 A Unix-Socket Server: svlsp Outliving the Editor

**Status:** done 2026-11-15 (the Unix socket; TCP investigated, not
done -- D1). Asked for by the user: besides stdin/stdout, run svlsp as a
server the editor reaches through a port, on shared machines. The outcome
is at the end of this section.

**What exists (read 2026-11-14):**
- `LanguageServer` already takes any `lsp::io::Stream&`; `main.cpp` passes
  `lsp::io::standardIO()`. The transport is one line to swap.
- lsp-framework ships `lsp::io::Socket` / `SocketListener`
  (`third_party/lsp-framework/lsp/io/socket.{h,cpp}`). As it is, it:
  - binds only `127.0.0.1` (hard-coded `INADDR_LOOPBACK`);
  - never sets `TCP_NODELAY` (see the measurements: it matters);
  - `send`s without `MSG_NOSIGNAL`, and svlsp doesn't ignore SIGPIPE, so a
    client that disconnects while a compile publishes kills the server;
  - is read one byte per `recv` for headers (`Connection::InputReader`):
    ~25 syscalls a message, a few µs, no buffering.
- A failed read or EOF throws, so `LanguageServer::run` ends on a dropped
  connection exactly as on stdin EOF.
- lsp-mode (20260512) has `lsp-tcp-connection` (it starts the server with
  a free port and connects to `localhost`) and `lsp-tcp-server-command`
  (Emacs listens, the server connects). Both start the server process
  themselves; attaching to an already running server needs a custom
  `:connect`. Eglot can attach to `("host" port)` directly. Emacs 32 cannot
  set `TCP_NODELAY` on a network process (`:nodelay` is not a socket
  option it knows), and `localhost` resolves to `::1` first here.

**Measured (2026-11-14, this laptop, loopback, Python ping-pong with
LSP framing, byte-wise header reads):**

| Round trip | pipe | TCP | TCP + fix |
|---|---|---|---|
| 300 B request, 300 B reply | 29 µs | 34 µs | 34 µs |
| 300 B request, 46 KB reply (completion) | 50 µs | 50 µs | 46 µs |
| 8 KB request, 2 KB + 200 B replies back to back (didChange: diagnostics, then the response) | 32 µs | **44 ms** | 49 µs (p90 371 µs), `TCP_NODELAY` |
| client writes a notification then a request back to back (Emacs: didChange, then completion) | -- | **44 ms** | 75 µs (p90 428 µs), server `TCP_QUICKACK` |

A Unix socket, measured the same way: 28 µs, 45 µs and 25 µs for the
first three rows -- the pipe's numbers, and no Nagle stall (there is no
Nagle on a local socket).

Transport cost itself is noise against server times (2 ms point requests,
~300 ms edit -> diagnostics with the debounce) and Emacs's own (~20 ms
completion). The 44 ms rows are Nagle's algorithm meeting delayed ACKs:
the second of two small writes waits for the first's ACK. Without the
fixes, every edit and every completion while typing would pay ~40 ms.
Both sides need it: svlsp sets `TCP_NODELAY` on its socket, and re-arms
`TCP_QUICKACK` before each read so Emacs's unfixable side is ACKed at once
(Linux; elsewhere the option is skipped).

**Other effects:**
- CPU / memory: none extra; an idle connection blocks in `recv` (0 CPU).
- A remote editor (another host, through an `ssh -L` tunnel) adds one
  network RTT per request, and svlsp reads every file by its path on its
  own filesystem: the paths in the editor's URIs must exist there (shared
  NFS home, or the same checkout path). Not a goal; documented only.
- Security, the real cost on a shared machine: a loopback port is open to
  **every local user**. LSP has no authentication; a connection can read
  any file svlsp can (definition/hover of a project path, didOpen of any
  path, `svlsp.refresh`). Stdio has no such exposure.

**A Unix socket instead of TCP (checked 2026-11-14, at the user's
question).** It closes the security gap and is as fast as a pipe:
- Access is the file system's: the socket file's mode and its directory.
  `$XDG_RUNTIME_DIR` (`/run/user/1001`, mode 0700, tmpfs) is private to the
  user. The kernel also gives the peer's uid (`SO_PEERCRED`; tested: the
  connecting Emacs's pid and uid came back), so the same-user check is
  one `getsockopt`, not a `/proc/net/tcp` lookup.
- No Nagle, no `TCP_NODELAY` / `TCP_QUICKACK`, no port to pick or collide.
- Emacs 32 connects (`make-network-process :family 'local :service PATH`,
  tested against a framed reply).

Its costs, none blocking:
- **The umask.** A socket file gets 0777 minus the umask: here (002) it
  was created **0775**, so group members could connect. svlsp must create
  it 0600 (`fchmod` before `bind`, or `umask(077)` around it) and check
  the peer uid anyway.
- **Stale files.** A crashed server leaves the file; the next `bind` fails
  (EADDRINUSE). On start: try to connect; refused means stale, so unlink
  and bind; accepted means another svlsp owns it, so stop with an error.
- **Path length.** `sun_path` is 108 bytes; a socket in a deep project
  directory may not fit. Default to `$XDG_RUNTIME_DIR/svlsp/<hash>.sock`
  (the same hash as the §6.34 cache DB), error clearly on a too-long path.
- **`$XDG_RUNTIME_DIR` lifetime.** systemd removes it when the user's last
  session ends (unless lingering is on): a persistent server (T2) in a
  detached tmux then loses its socket. Fall back to `$XDG_CACHE_HOME` or
  `/tmp/svlsp-$UID/` (created 0700, owner checked).
- **NFS homes.** A socket file is host-local even on NFS; two hosts with
  the same home could see each other's stale file. The runtime dir is
  local, so the default avoids it.
- **Editors.** lsp-mode has no Unix-socket connection: ~15 lines of
  elisp (`:connect` with `make-network-process :family 'local`, retrying
  until the file appears, as `lsp--open-network-stream` does for a port).
  Eglot takes a function returning the process. VS Code-style clients
  support a pipe path natively. Windows has AF_UNIX since Windows 10, not
  a target here.
- **Not remote.** By design; `ssh -L local.sock:remote.sock` (OpenSSH
  6.7+) forwards one if ever needed, with the path caveat above.

**What a socket gains over stdio at all.** When the editor starts svlsp
itself (lsp-mode's normal way), stdio is already private to the user and
as fast; a socket adds nothing there. A socket is worth it only for a
server that outlives the editor or that the editor attaches to (T2).

**Recommendation (2026-11-14):** do the Unix socket, not TCP: `svlsp
--socket [PATH]` with T2's persistent mode, plus the Emacs `:connect`
helper in docs/usage.md (and tests/integration's init). Keep TCP out
unless a client that can only do TCP shows up; if it does, T1 below
with every fix listed.

**The modes (user, 2026-11-15; D1: Unix socket only, no TCP).**
- `svlsp` (no `--socket`): stdio, as today, unchanged.
- `svlsp --socket [--root DIR] [PATH]`, started by the editor: connect to
  the project's server; if none is listening, start one (detached), then
  connect. The process the editor started is a **relay**: it copies
  stdin -> socket and socket -> stdout, and exits when either side
  closes. The editor still talks stdio, so lsp-mode needs no elisp:
  only the command line changes. Cost: one extra local hop (~30 µs, see
  the table), an idle relay blocks in `poll` (0 CPU).
- `svlsp --daemon [--root DIR] [PATH]`: the server itself, in the
  foreground (what the relay starts with `setsid`, stdio on /dev/null,
  stderr to a log beside the socket; also what a user puts in tmux or a
  systemd user unit).

The server (T2 below, for the socket):
- one project: DIR defaults to the current directory (the relay: the
  editor's working directory, or `--root`); it loads the project at once;
- one editor at a time; a second connection is refused (an LSP error
  reply to its `initialize`, then close) while one is attached;
- the editor's `shutdown`/`exit`, or a dropped connection, ends the
  session, not the process: open-document state is dropped, the index and
  the parse worker stay, the next `initialize` is answered at once;
- an `initialize` whose rootUri isn't the server's project is refused
  with a message naming the project the server serves;
- **idle exit:** with no editor attached for `--idle-timeout` (default
  **24 h**, user 2026-11-15; 0 = never), it exits. Counted from the last
  detach, or from the start if no editor ever attached: close the editor
  after a work day and attach the next morning to a warm server; start
  one before leaving and attach hours later. Auto-started servers still
  don't pile up for ever on a shared machine. Units: `30m`, `24h`, `2d`.
  Idle memory is small (perf baselines): a project on the UVM library
  DB ~45 MB in all; the UVM source as the project peaks at ~3 GB (the
  parse worker) and drops to ~50 MB 60 s after going idle, when the
  over-limit worker is replaced (§6.33). The log says when the server
  goes idle and when it will exit;
- **the socket must outlive a logout** (the 24 h case spans one), so the
  default directory is **`/tmp/svlsp-$UID/`** (created 0700, owner and
  mode checked, refused otherwise), not `$XDG_RUNTIME_DIR`, which systemd
  removes at the last logout and would orphan the server (D3, 2026-11-15).
  Socket: `/tmp/svlsp-$UID/<hash>.sock` (the §6.34 project hash);
- **orphan check:** every minute the server `stat`s its socket path; if
  the file is gone or another inode (tmp cleaning, a removed directory),
  it exits -- otherwise the next relay would start a second server on the
  same project DB;
- stopped by SIGTERM / SIGINT too; always removes its socket file.
- **Start race:** two editors opening the same project at once. The relay
  takes `flock` on `PATH.lock`, connects again under the lock, starts the
  server only if still refused, then waits (up to 10 s) for the socket to
  accept. The server binds only while holding the same lock.
- `svlsp --socket-path [DIR]` prints the default path, for scripts.

**Plan (TCP, if it is ever wanted):**
- **T1 -- `svlsp --port N` (listen) and `svlsp --connect host:port`.**
  One client, then exit, as with stdio. `--port` matches
  `lsp-tcp-connection`, `--connect` `lsp-tcp-server-command`; `--port 0`
  picks a free port and prints it on stderr (for scripts).
  - Own `TcpStream` (`src/lsp/tcp_stream.{h,cpp}`, an `lsp::io::Stream`)
    instead of patching the vendored socket: `TCP_NODELAY`,
    `TCP_QUICKACK` before each read, `MSG_NOSIGNAL`, a 64 KB read buffer,
    bound to `127.0.0.1` and `::1` (Emacs tries `::1` first).
  - Accept only the server's own user (decision D1): on Linux, find the
    peer's socket in `/proc/net/tcp{,6}` and compare its uid; refuse and
    keep listening otherwise.
  - `signal(SIGPIPE, SIG_IGN)` in every server mode (stdio too: an editor
    that dies mid-publish shouldn't SIGPIPE-kill the process, it should
    end it through the write error).
  - `main.cpp`: the flags (mutually exclusive with `--build-db`), the
    stream chosen before `LanguageServer` is built. ~40 lines; TcpStream
    ~200.
- **T2 (optional) -- `--port N --persistent`:** after a client disconnects
  (or sends `exit`), accept the next one with a fresh `LanguageServer`.
  The index stays warm on disk (the §6.34 project DB) and the parse
  worker can stay alive; a reconnect then costs a refresh, not a load.
  Needs: `exit` ends the session, not the process; the DB lock (`DbLock`)
  released between sessions; one client at a time (a second gets refused
  until the first leaves).
- **Not planned -- several editors on one live server at once.** Per
  client: document store, publishing, initialize state, progress tokens,
  and who a compile's diagnostics go to. Large, and §6.34 D2 already lets
  a second server share a project DB (as a memory copy).

**Tests:**
- unit: `TcpStream` over a loopback pair -- framing of split and joined
  messages, EOF ends `run`, the options are set (`getsockopt`), a write
  to a closed peer is an error and not a signal, another uid refused (a
  fake `/proc/net/tcp` reader);
- `lsp_perf.py --tcp`: every scenario over TCP; `perf-check small uvm`
  must match stdio within noise (in particular edit -> diagnostics and
  typing completion, the rows Nagle would hit);
- Emacs: `test_58` through `lsp-tcp-connection` (hover and a diagnostic
  round trip), and a typing-completion timing against stdio.

**Decisions (user, 2026-11-15):**
- **D1:** Unix socket only; no TCP.
- **D2:** a socket server is persistent; the editor reaches it through
  `svlsp --socket` (a relay that starts one if none runs), and plain
  `svlsp` stays stdio.
- **D3:** `/tmp/svlsp-$UID/<hash>.sock` (outlives a logout), idle
  timeout 24 h.

**Outcome (2026-11-15, 602e419).**
- `src/lsp/unix_socket.{h,cpp}`: the default directory and path (the
  root's hash), `ensurePrivateDirectory` (0700, owner, mode, no symlink),
  `FdStream` (64 KB buffered reads, `MSG_NOSIGNAL` writes), `peerOf`
  (`SO_PEERCRED`), `StartLock` (`flock` on `PATH.lock`), `Listener` (stale
  file replaced, live one refused, file 0600 under any umask, `stillOurs`
  by device and inode), `parseDuration`.
- `src/lsp/socket_daemon.{h,cpp}`: `SocketDaemon` -- an acceptor thread
  (uid check, idle and orphan checks every poll), sessions on the calling
  thread, a signal thread (`sigtimedwait`; the stop signals are blocked
  in `main` before any thread starts, and unblocked again in the parse
  worker and the preload child, since the mask survives `exec`). A
  connection while a session runs waits up to `busyGrace` (5 s) for it to
  end -- found by the tests: an editor that restarts reconnects while its
  old session is still being torn down -- then gets a `RequestFailed`
  reply to its first request. The preload is a `--build-db` child, so its
  parse memory goes with it.
- `src/lsp/socket_relay.{h,cpp}`: `runRelay` reads the first message
  (the `initialize`) for its root (`rootFromInitialize`: rootUri, rootPath,
  first workspace folder; else `--root`, else the cwd), connects, or under
  the start lock starts `svlsp --daemon PATH --root ROOT --no-preload`
  (double fork + `setsid`, stdio on /dev/null, stderr to `<socket>.log`,
  cwd /) and waits up to 10 s for it; then forwards the buffered bytes
  and copies both ways (`poll`). The editor closing stdin half-closes the
  socket: the server ends the session and closes it, and the relay exits.
- `LanguageServer`: `setRequiredRoot` (an `initialize` for another root
  is refused, one with no root served), `initializeRoot`; a lost
  connection logs "connection closed" instead of "fatal error". A fresh
  `LanguageServer` per session; the `ParseWorker` lives in `main` and
  carries over. `main.cpp`: `--socket [PATH]`, `--daemon [PATH]`,
  `--root`, `--idle-timeout`, `--no-preload`, `--socket-path [DIR]`;
  SIGPIPE ignored in every server mode (stdio too); the flags a relay
  passes on (`--log-files`, `--log-requests` made absolute, the parse
  worker's, `--idle-timeout`, `--in-process-parse`).
  `ProjectRegistry::discoverConfigPath` is public (the preload's config).
- Tests: `tests/unit/lsp/test_unix_socket.cpp` (18 cases: durations, the
  path, the directory, the listener's mode / stale / live / long path /
  removed file, the stream's framing and gone peer, the root of an
  initialize, sessions one after another, a second editor refused, a
  reconnect during teardown served, idle exit from start and from a
  detach, orphan exit, `stop()` during a session, a second daemon refused,
  the relay both ways, the required root through a real LanguageServer);
  15 repeated random-order runs clean. Emacs `test_58_socket.sh`:
  `--socket-path`, hover through a relay-started server, the server
  outliving the session, a second session on the same server.
- Unit 1230/1230, Emacs 346/346. Not run: the UVM corpus and
  `--build-db` (no parsing or DB change) and perf-check (the stdio path
  only gained the SIGPIPE ignore and the catch in `run()`).
- Measured by hand: the relay's first `initialize` (server start
  included) 73 ms on the debug build, a reattach 26 ms.

---

### 6.39 False Diagnostics on a Clean Project: ibex

**Status:** done 2026-11-19 (see "Outcome"). ibex: 333 diagnostics -> 6
Warnings, the editor's load 155 -> 73 s, `--build-db` 149 -> 63 s.

**Why.** The user saw svlsp at 100% CPU on a big project. To find out
why, it was tested (2026-11-18) on lowRISC ibex, a RISC-V core with a
UVM testbench that simulators compile cleanly. The config,
`~/src/ibex/.svlsp.json`, was taken from `dv/uvm/core_ibex/ibex_dv.f`:
113 files, 18 include dirs, the compile script's defines, and
`libraryDbs` set to a fresh `uvm-core/src/uvm-v19.db`.
- **CPU:** the parse worker runs at ~100% for the whole load (155 s,
  release build, empty cache), then the server and the worker sit at 0%.
  Peak RSS is 935 MB, almost all of it the worker. The user's 100% is the
  project load.
- **Diagnostics:** 333, nearly all false. Every bug below has a minimal
  repro (in the session's scratchpad, rewritten as unit tests in the
  work). Each count is the number of ibex rows that bug causes,
  cascades included.
- **Slowest units:** `push_pull_agent_pkg` 25 s, `core_ibex_test_pkg`
  13.4 s, `dv_base_reg_pkg` 10.6 s, `prim_count` 7.8 s,
  `csr_utils_pkg` 7.1 s. Most have parse errors, which push ANTLR from
  SLL to the full-LL second stage (§6.33 C2), so the fixes should also
  shorten the load. That is to be measured, not assumed.

**P -- preprocessor** (`src/compiler/sv_preprocessor.cpp`):
- **P1. Backticks inside `/* */` comments are expanded** (24 rows): ``/*
  ... `cheriot_enable_i ... */`` gives "undefined macro". The
  preprocessor works line by line and knows only `//` comments
  (`splitLineComment`); it has no block-comment state. Fix: track
  "inside `/* */`" across lines in `processSource`, and copy comment
  text through unexpanded. This includes a directive-looking line inside a
  block comment (`` `define `` written in a comment must not define
  anything). Also, `splitLineComment` must skip `//` inside string
  literals (`"http://..."`).
- **P2. A `//` comment inside a multi-line macro call swallows the rest
  of the call** (39 rows: `core_ibex_vseq.sv`, `core_ibex_new_seq_lib.sv`,
  `push_pull_driver_lib.sv` "undefined macro `` `undef ``" with its
  cascades into `push_pull_monitor.sv` and `core_ibex_test_pkg.sv`).
  `mergeInvocationContinuation` appends the following lines raw and
  without a separator, so the first `//` in the merged text comments out
  everything after it, and two lines' tokens can glue together. Fix:
  remove each continuation line's `//` comment (and any `/* */` text,
  per P1) before appending it, and join with a space.
- **P3. A `//` comment inside a backslash-continued `` `define `` body
  swallows the rest of the body** (`prim_assert_standard_macros.svh`
  `ASSERT_INIT_NET`, which gives "mismatched 'endmodule'" in
  `prim_count.sv`). IEEE 1800-2017 22.5.1: a one-line comment in macro
  text is not part of the substituted text. Fix: drop each body line's
  `//` comment when the continuation lines are spliced.
- **P4. An empty argument does not take the parameter's default** (11
  rows: `` `downcast(blk, x, , , msg) `` gives "undefined macro
  `` `dv_ ``" in `csr_utils_pkg.sv` and `csr_excl_item.sv`). 22.5.1: an
  empty actual argument takes the default if there is one, and is
  otherwise empty text. Fix in `expandMacroCall`: an empty `args[k]` with a
  default becomes the default.
- **P5. A default value that is a string containing `,` or `)` is
  "malformed"** (`DV_GET_QUEUE_PLUSARG(..., DELIMITER_ = ",", ...)`).
  The default's scan in `parseMacroDefinition` counts only parentheses.
  Fix: skip string literals, and nest `{}` / `[]` as well as `()`.

**G -- grammar** (`grammar/Sv.g4`):
- **G1. A `bins` item in a cross body needs two semicolons** (167 rows:
  every cross with bins in `core_ibex_fcov_if.sv` and
  `core_ibex_pmp_fcov_if.sv`, plus their cascades). `cross_body : '{'
  (cross_body_item ';')* '}'` with `cross_body_item : ...
  bins_selection_or_option ';'` copies a known erratum in the IEEE BNF.
  Fix: `'{' cross_body_item* '}'`. The function_declaration alternative
  ends in `endfunction`, not a `;`.
- **G2. `[a:$]`, a queue slice up to the last element, fails** (51 rows:
  `tokens[1:$]` in `dv_utils_pkg.sv`; its cascade is also the "unknown
  type 'BUS_DW' in 'bus_params_pkg'", which is not a separate bug). Fix:
  allow `$` as a range bound in `part_select_range` (a queue, 7.10.1).
  Check that `$` doesn't become a general primary where SLL would then
  go ambiguous.
- **G3. A top-level `bind` fails** (2 rows: `core_ibex_fcov_bind.sv`).
  Any port list fails, `.*` or named. `description` lists
  `bind_directive`, so the cause is still to be found (the
  `bind_target_scope` / `bind_target_instance` overlap is the first
  suspect).
- **G4. Whitespace between a number's base and its value** (2 rows:
  `1'b 0` in `prim_fifo_sync.sv`; also `8'h FF`). 5.7.1 makes size, base
  and value separate tokens. Fix in the lexer: allow `[ \t]*` after the
  base, and after the size before the `'`.
- **G5. `foreach (a[i][j])`** (4 rows: `core_ibex_test_lib.sv`). IEEE's
  form is `a[i, j]`, but VCS, Questa and Xcelium all accept `[i][j]`,
  and ibex and OpenTitan use it. See D1.

**S -- checks:**
- **S1. `C#(...)::type_id::create("x")` flagged "missing required
  argument 'parent'"** (`push_pull_driver_lib.sv:42`).
  `push_device_driver` uses `` `uvm_object_param_utils ``, and the object
  registry's `create` defaults `parent = null`. svlsp checked the call
  against the component registry's `create`. The suspect is that the
  parameterized prefix `C#(...)::` doesn't resolve and the lookup falls
  back to the enclosing class's `type_id` (`push_pull_driver` is a
  component). Fix: resolve through the specialization's class, or fail
  closed (no diagnostic) when the prefix doesn't resolve, as §6.26 does.
- **S2. "`include'd in N different scopes" for define-only headers** (24
  Information rows: `uvm_macros.svh`, `dv_macros.svh`, ...). Including
  a macro header in every package is normal practice, and the scope a
  file is included in matters only for what it declares. Fix: no such
  diagnostic for a file that declares no symbols. See D2.
- **S3. Unresolved instantiation inside a generate branch** (6 rows:
  `prim_secded_inv_hamming_22_16_enc`, which exists on disk but is not
  in `ibex_dv.f`; ibex's own filelist compiles because that branch is
  never elaborated). svlsp doesn't evaluate generate conditions. See D3.

**Decisions (the user, 2026-11-19: "continue on fixing all of these",
with the recommendations):**
- **D1.** Accept `foreach (a[i][j])` (not IEEE, accepted by every
  major simulator), with no diagnostic. Recommended: yes.
- **D2.** Drop the "different scopes" Information for headers that
  declare nothing (macros only). Recommended: yes.
- **D3.** An unresolved instantiation inside an `if`/`case` generate
  branch becomes a Warning instead of an Error ("may be in a branch
  that is not elaborated"). Recommended: yes. Outside a conditional
  branch it stays an Error.

**Order of work.** First P1 to P5: they are the root of most cascades,
and P2 changes what reaches the parser. Then G1 to G5, regenerating the
parser once. Then S1 to S3.
- Each fix gets a unit test first, from its repro:
  `test_sv_preprocessor.cpp`, `test_sv_parser.cpp` (G4 also in the
  listener: the number keeps its value),
  `test_compilation_controller.cpp`, `test_library_resolver.cpp`.
- No new LSP feature, so no new Emacs test. The existing suites must
  stay green.
- Once the batch is done, run with no edits in flight: unit, Emacs, UVM
  corpus, UVM `--build-db` (must stay at 0 diagnostics),
  `test-integration-uvm`, `perf-check`.
- Then re-run ibex (`--build-db` and the load measurement) and record
  in the Outcome: diagnostics against 333, load time against 155 s,
  peak RSS against 935 MB.

**Not in this section:**
- Making the load itself cheaper (parallel parse workers, a lower
  priority for the worker): only if the re-run shows the time is not
  mostly error recovery.
- The core-v-verif testbench (OpenHW) as a second test project.

**Outcome (2026-11-19):**
- **Preprocessor** (`sv_preprocessor.cpp`): one comment scanner,
  `lineCommentPos` (skips string literals and `/* */`, tracks a block
  comment across lines), behind `codeOf` / `stripLineComment` /
  `splitLineComment`. P1: `processSource` keeps "inside `/* */`" across
  lines (comment lines are copied through; code after `*/` is expanded,
  never a directive; tracked in inactive regions too), and `expandStr`
  copies `/* */` text. P2: a call's continuation lines are joined with a
  space, each without its `//` comment (the first line's too);
  `hasUnterminatedInvocation` skips strings and comments. P3: a continued
  `` `define `` line loses its `//` comment before the next is spliced on.
  P4: an empty argument takes the default. P5: a default value skips
  string literals and nests `{}` / `[]`.
- **Grammar** (each commented "plan.md §6.39" in Sv.g4): G1 `cross_body`
  with one `;` per bins item, and a hierarchical name allowed as a
  `cross_item` and in `binsof()` (ibex crosses `u_core.sig`; not IEEE).
  G2 `part_select_range` is `expression ':' expression` (`$` is a
  primary there; `$` in `constant_primary` was tried first and made
  `int q[$]` a fixed dimension). G3 `bind_directive` lost its own `;`
  (the instantiation has one: the same kind of erratum as G1). G4
  `NUM_BLANK` between size, base and value. G5 `loop_variables` takes
  `][` as a separator.
- **SLL** (found measuring the load, not in the plan): an untyped port
  (`input clk_i,`) failed SLL -- `data_type_or_implicit` took `clk_i` as
  a type -- so every RTL module with one was parsed twice; `net_port_type`
  now has the implicit type as its own first alternative. Then a cold
  profile of all 113 ibex units (`tools/grammar_profile.sh --input`, 208711
  preprocessed lines) showed prediction time, not error recovery:
  `generate_item` (three overlapping unions, up to 8573 tokens of
  lookahead) and `continuous_assign` (two forms identical without a
  strength or delay) were rewritten without overlap: cold SLL 70 -> 44 s.
  `walk_dump` of all of UVM and all of ibex is identical before and after
  those two. Tried and reverted (no gain): one argument list for
  `system_tf_call`, `conditional_statement` without the `else if` loop --
  their lookahead comes from the optional `(` / dangling `else` and the
  global FOLLOW, not from the overlap.
- **Checks:** S2 `contextDiagnostics` returns nothing for a file with no
  symbols. S3: `InstantiationRecord::conditional` (the walker counts
  if/case generate constructs; worker encoding; schema **v20**
  `instantiations.conditional`), and `unresolvedInstantiationDiagnostic`
  (symbol_database.h), used by `LibraryResolver` and
  `refreshLibraryDiagnostics`: a Warning, "... It is in a conditional
  generate branch, which may not be elaborated." S1 needed no fix: the
  `create` diagnostic was a cascade of P2 and went with it; its test
  stays (a forward-declared parameterized object created from a
  component).
- **Also:** `tools/grammar_profile/` builds again (`pp_dump` prints
  `e.message`; file_utils / content_hash added).
- **Tests:** 12 preprocessor cases (`[comments]`, `[macro-args]`), 7
  parser cases (`[ibex]`, SLL ports, generate items and assigns), 1
  include-scope, 1 `[generate-branch]` resolver case (severities kept
  through a recompile), 1 controller call-args case, 1 v20 migration
  case.
- **Verified:** unit 1251/1251, Emacs 346/346, corpus 1563 / 31 (log
  `build/release/corpus_2026-11-19.log`), UVM `--build-db` 0 diagnostics
  and the same 18736 symbols as `uvm-v19.db` (101 s / 3.0 GB),
  `test-integration-uvm` 15/15 (against the v20 UVM DB), `perf-check` no
  regression.
- **ibex** (release, fresh cache): diagnostics 333 -> **6** (Warnings,
  `prim_ram_1p_adv.sv`'s ECC modules that `ibex_dv.f` leaves out); the
  editor's load (`svlsp.waitForIndexing`) 155 -> **73 s**, peak RSS 935
  -> 659 MB, 0% CPU after; `--build-db` 149 -> 63 s, 930 -> 749 MB.
  Slowest units now: core_ibex_test_pkg 8.4 s, push_pull_agent_pkg 6.9
  s (was 25.1), dv_base_reg_pkg 4.4 s, prim_count 4.3 s (was 7.8).
- **SLL and cycle delays** (follow-up): SLL read `##1 a && !b |=> c` as
  `##(1a) && ...` -- `time_literal` was `DECIMAL_NUMBER time_unit` with
  any identifier for the unit, and §6.33 C2 had put it first in
  `primary_literal` -- so prim_lfsr was parsed twice. A time literal is
  one token now, `TIME_LITERAL`, with the unit right after the number
  (IEEE 1800-2017 5.8). SLL: 0 errors on all of ibex and UVM. walk_dump:
  UVM identical; ibex the same records minus 5 bogus calls to `ps`/`us`
  (`#1ps;` was `1` and a call `ps`). `grammar_profile --tree` prints the
  parse tree, to compare an SLL and an LL parse of a small input.
- **Dotted names** (follow-up, cold prediction): `hierarchical_identifier`'s
  `.` loop was 21% of a cold SLL parse of ibex (10.0 s, lookahead up to
  1094 tokens, through to the next covergroup). SLL merges every caller's
  follow, and five rules let `.IDENTIFIER` follow a name, so `a.b` was
  both the dotted name and `a` then `.b` until the end of the statement:
  `select`/`nonrange_select`'s leading `.member` chain, `primary '.'
  method_call_body`, net_lvalue's `constant_select`,
  `hierarchical_btf_identifier`'s `hierarchical_identifier '.'`, and the
  unused `sequence_method_call` (an uninvoked rule still adds its follow
  under SLL). The dots are now `hierarchical_identifier`'s alone (its
  indices are expressions, for `q[$].x`); a new `name_tail` takes call
  parens + `with` + method chain, a bare `with`, or the keyword methods
  `.unique/.and/.or/.xor`; every other primary that had a `.method`
  through `primary '.'` carries its own chain: tf_call, system_tf_call,
  literals (`"abc".len()`), concatenations, assignment patterns,
  streaming concatenations, casts, `( ... )`, a part select
  (`q[0:1].size()`) and a `with` (`q.find_first with (...).size()`). The
  first cut dropped those six forms; UVM, ibex and sv-tests don't use
  them, a targeted check found them. Cold SLL parse, paired runs: ibex
  49.4 -> 40.0 s, UVM 103.4 -> 72.3 s; ibex `--build-db` 63 -> 55 s, 749
  -> 675 MB (both follow-ups). walk_dump identical on UVM and ibex;
  `q[$].x = 3;` parses now. Index after a method chain (`o.f(1).a[0]`)
  still doesn't, as before.
- **System calls and `##`** (follow-up, cold prediction):
  `system_tf_call`'s optional `(` was 18% of a cold ibex parse (SLL read
  each `$cast(...)` to the end of its block): its three IEEE alternatives
  all began `$name (`, and `cycle_delay_range : '##' constant_primary`
  let a `(` follow any `$x` or `N` (`##N (a ##1 b)`). One argument list
  now (`system_tf_argument`: expression, data_type, clocking_event or
  named), and `##` takes a number, a package-scoped name or `( ... )`, as
  `cycle_delay` does. Cold SLL parse, paired: ibex 37.9 -> 26.4 s, UVM
  71.3 -> 58.8 s; ibex `--build-db` 38 s / 640 MB. walk_dump identical,
  sv-tests 0 regressions, unit 1254/1254, corpus 1563 / 31, Emacs 346/346
  (one run 345: a flake, two reruns clean).
- **Dangling `else`** (follow-up, cold prediction): two decisions in
  `conditional_statement` were 22% of a cold ibex parse. `else if (c) s`
  was both a turn of the else-if loop and `else` + a nested if (loop
  dropped: the nested if covers it); and `action_block`'s own `else`
  (`assert (a) s; else t;`) kept the reading "this else is the enclosing
  assertion's" alive beside "it's this if's" -- different rules, so SLL
  never merged them and read every else branch to its end. Both now use
  one rule, `statement_else : statement_or_null ('else'
  statement_or_null)?` (greedy: an else binds to the nearest if or
  assertion, 12.4). SLL also misparsed `assert (a) x <= 1; else x <=
  2;` before (LL fallback); not now. Cold SLL parse, paired: ibex 27.4 ->
  19.7 s, UVM 57.7 -> 48.5 s; ibex `--build-db` 29.6 s / 544 MB.
  walk_dump identical, sv-tests 0 regressions, unit 1255/1255, corpus,
  Emacs 346/346.
- **`#` after a data type** (follow-up, cold prediction): `class_type`
  (15%) and `data_type` (7%) on ibex -- `class_type`'s lookahead up to
  49082 tokens, through the rest of a package. net_declaration's
  `data_type_or_implicit delay3?` let a `#` follow every data_type, so
  in `C #(T) x;` and `virtual ifc #(N) vif;` SLL kept "a type, then a net
  delay" alive. Nets get `net_data_type_or_implicit` (data_type less
  class types, virtual interfaces, string, chandle, event -- a net can't
  have them, 6.7.1); the walker reads a net's `[scope::]type_identifier`
  from it, recording the same detail and type reference (new listener
  test). Cold SLL parse, paired: ibex 20.8 -> 13.6 s, **UVM 48.8 -> 7.2
  s, 2.6 GB -> 348 MB**; ibex `--build-db` 22.6 s / 272 MB. walk_dump
  identical, sv-tests 0 regressions, unit 1257/1257, corpus, Emacs
  346/346. This was also the `data_type` item of the investigation list.
- **`primary`** (follow-up, cold prediction): 27% of a cold ibex parse.
  Every call was both a `tf_call` and a name with call parens (1295
  ambiguities on ibex, SLL reading each call to its closing paren), and a
  cast's `restricted_constant_primary '(...)` took dotted, selected names,
  so every name was read to its end to rule out a following quote. Now a
  name (`scoped_name`) takes call parens only when dotted -- `f(...)`,
  `pkg::f(...)`, `C::f(...)` stay `tf_call`, which the walker records --
  and a cast is a `cast_tail` on what it casts by (keyword types, named
  types/parameters, literals, calls, concatenations, `( ... )`,
  `type(...)`); `restricted_constant_primary` and the duplicate
  `implicit_class_handle '.' method_call_body` are gone. Cold SLL parse,
  paired: ibex 15.1 -> 5.9 s, UVM 7.5 -> 2.9 s; ibex `--build-db` 22.6 ->
  10.9 s / 198 MB. walk_dump identical, sv-tests 0 regressions, unit
  1258/1258, corpus, Emacs 346/346. `mintypmax_expression` fell from 1.0
  to 0.3 s with it (no change of its own needed).
- **Block items and mintypmax** (follow-up, cold prediction):
  `data_declaration` took an implicit type without `var`, so a block's
  `x = 1;` and `t;` were also declarations (the walker's
  isMisparsedAssignment / parenLessCallName worked around it) and SLL read
  on through the statements; now an implicit type needs `var` (A.2.1.3,
  footnote 11) and the typed form is `data_type` -- `x = 1;` is a
  statement and `t;` a paren_less_tf_call, recorded as the same call.
  `mintypmax_expression` shares its first expression. The walker reads a
  declaration's type from either form (`declaredDataType`); the first
  cut read only the `var` form, which unit tests missed and walk_dump
  (type details gone), Emacs (20 failures) and the corpus caught -- new
  listener test for a declaration's type in every position. Cold SLL
  parse, paired: ibex 6.0 -> 4.9 s, UVM 2.9 -> 2.3 s; ibex `--build-db`
  9.6 s / 164 MB, the same 6 Warnings and 14864 symbols. walk_dump
  identical, sv-tests 0 regressions, unit 1260/1260, corpus, Emacs
  346/346.
- **Investigation: `data_type` and `property_expr`** (2026-11-20, ibex,
  cold SLL parse 4.4 s, of which prediction 4.1 s; warm re-parse 0.50 s):
  - `data_type` (was 1.4 s, 62 calls, lookahead up to 8484): the same
    cause as `class_type` -- `virtual ifc #(N) vif;` with a `#` that could
    be a net delay. Fixed by the net data type rule above; it is no longer
    in the profile.
  - `property_expr` (326 ms, 663 calls, ~0.5 ms each, lookahead avg 12,
    max 209) and `sequence_expr` (154 ms, 504 calls): about 12% of
    prediction on ibex. Two causes. (1) `sequence_expr` and `sequence_expr
    '|->' / '|=>' / '#=#' property_expr` are separate alternatives, so
    SLL reads each antecedent to its end to look for the operator.
    Measured: factored as `sequence_expr (('|->' | '|=>' | '#-#' | '#=#')
    property_expr)?`, `property_expr` drops 326 -> 94 ms (ibex total 4.40
    -> 4.33 s); the grammar also lacks IEEE's `#-#`, which this adds. Applied,
    see the next bullet. (2) `( ... )` is a parenthesized property, a
    parenthesized sequence and a parenthesized expression at once
    (longest case: `($onehot({...}))`); and `sequence_expr`'s
    `expression_or_dist` and `sequence_instance` both match a name or a
    call. These need a restructuring like `primary`'s; untried.
  - Cost scales with assertion count: ~0.5 ms per assertion on a cold
    parse, nothing on a warm one. An SVA-heavy (formal) code base would
    see it; ibex, UVM and sv-tests barely do.
  - Also in the profile, cold only: `method_call_body` 277 ms over 411
    calls and `randomize_call` 160 ms over 28 (constraint blocks after
    `with`); `randomize_call`'s semantic predicate does not stop DFA
    caching -- neither appears in the warm run.
  - Where it stands: the top decision is ~0.36 s of a 4.1 s prediction
    total (`constant_expression`, `primary`, `property_expr`,
    `statement_item`, ~6-9% each). From here a rewrite buys ~0.1-0.3 s
    on ibex. Since §6.39 began: ibex cold parse 49.4 -> 4.4 s, UVM 103.4
    -> 2.3 s, ibex `--build-db` 63 -> 9.6 s (749 -> 164 MB).
- **`property_expr` implications and formal port types** (2026-11-20):
  a bare sequence and `sequence_expr '|->' / '|=>' / '#=#' property_expr`
  share one alternative, `sequence_expr (('|->' | '|=>' | '#-#' | '#=#')
  property_expr)?`, which also adds IEEE's `#-#` (16.12.9). The new
  parser test found an older SLL failure: `property p(x); @(posedge clk)
  ...` read `x` as a type, because `sequence_formal_type` /
  `let_formal_type` went through `data_type_or_implicit`, which can be
  empty, so SLL reached its end and took every caller's follow (`)`
  included). The formal types are now never empty (`data_type | signing
  packed_dimension* | packed_dimension+ | ...`) and the property,
  sequence, checker and let port items make them optional. Every file
  with an untyped SVA port before a clocking event used to fall back to
  LL. Paired cold SLL: ibex 4.78 -> 4.17 s, UVM 2.31 -> 2.19 s; ibex
  `--build-db` 8.8 s / 151 MB. Walk dumps identical on UVM and ibex;
  sv-tests 1007 / 13 / 0 regressions; units, Emacs 346/346, corpus green.
  Still untried: the `( ... )` property/sequence/expression overlap and
  `expression_or_dist` vs `sequence_instance`.
- **sv-tests** (github.com/chipsalliance/sv-tests, ~/src/sv-tests):
  `tools/sv_tests_compare.sh` preprocesses its 1028 tests (UVM on the
  include path) and parses each with grammar/Sv.g4 at HEAD and as edited
  (`grammar_profile --list`); a file that flips from pass to fail is a
  regression. This change: 1020 parsed, 1007 pass both, 13 fail both, 0
  regressions. Not sufficient alone (the six forms above aren't in it),
  so each grammar change also gets a targeted parser test. Parser gaps it
  shows, all older: escaped identifiers (5.6.1), `type(a) == type(b)`
  (6.23), `` `begin_keywords `` (5.6.4), two macro corner cases.
- **Left open** (updated 2026-12-20: the earlier list here --
  `system_tf_call`'s optional `(`, `primary`, the dangling `else`,
  `class_type` -- was done by the follow-ups above): the SVA overlaps
  from the investigation (`( ... )` as property / sequence / expression;
  `expression_or_dist` vs `sequence_instance`; ~0.5 ms per assertion on
  a cold parse, ~0.1-0.3 s on ibex) and the sv-tests parser gaps above.
  None scheduled. (§6.42's LL type-or-value ties: done 2026-12-20, §6.75.)

### 6.40 Debugging: Seeing What the Server Did, and Not Freezing the Editor

**Status:** planned 2026-11-20. Asked for by the user after setting up
svlsp on another machine (a conda GCC 14 on CentOS 7, a big project with
a `uvm.db`). The questions there had no answer in svlsp's output: was
the library DB found, which config is in use, why does Emacs hang after
a save. Each point below is its own change, with a unit test and an
Emacs test.

**D1. Report library DB attaches, and never create an empty one -- done
2026-11-20.**
- Now (read 2026-11-20): `SymbolDatabase::attachLibraryDbs` runs
  `ATTACH DATABASE ?` on the read-write project connection. For a path
  whose directory exists but whose file doesn't, SQLite creates an empty
  file there and attaches it (checked with Python's sqlite3) -- silently,
  so every UVM name stays unresolved with nothing said. A missing
  directory throws `unable to open database`, seen only on stderr.
  `checkLibraryDb` reports an unopenable DB as `total 0`, which is not
  stale, so no warning either. Nothing confirms a good attach.
- Change: check the file exists (and attach it read-only, `file:...?mode=ro`
  URI) before `ATTACH`; on a missing file, an unopenable one, one with no
  files or symbols, or a schema version this build can't read, send a
  `window/showMessage` warning and a stderr line naming the config that
  listed it. On success, a stderr / `window/logMessage` line: `attached
  <path> (N files, M symbols) for <config>`.
- Also report include dirs the library DB recorded at build time
  (`mergeIncludeDirsFromLibraryDbs`) that don't exist on this machine --
  a DB built elsewhere makes `` `include "uvm_macros.svh" `` fail with no
  hint why.
- Done: `inspectLibraryDb` / `libraryDbProblems` / `libraryDbSummary`
  (`src/db/library_check`): a read-only look (never creates the file) at
  existence, readability, schema, file and symbol counts and missing
  recorded include dirs. `attachLibraryDbs` skips a DB that doesn't
  exist or can't be read -- a missing one was created empty, and a file
  that isn't a database was attached and failed every query after (a
  `--build-db` died with "file is not a database"; one in a missing
  directory, "unable to open database"). The server reports each DB once
  per session at project load: `window/logMessage` "attached library DB
  <path> (N files, M symbols) for <config>", `window/showMessage`
  warnings "library DB <path> (listed in <config>) <problem>"; both also
  on stderr. `--build-db` prints the warnings (`Result::libraryWarnings`).
  The ATTACH stays read-write: the connections don't take URI filenames,
  and the pre-check makes `mode=ro` unnecessary. Tests: unit `[d1]`
  (inspection of a built, missing, foreign and empty DB and of missing
  include dirs; attach skipping a missing file -- fails on the old code;
  `--build-db` with three bad entries; the server's messages), Emacs
  test_61 (the warning in `*Messages*`, the attach line in `*lsp-log*`;
  fails on the old binary). docs/usage.md "Checking that it was
  attached".

**D2. A timeout for requests waiting on a didSave compile (release the
editor, keep compiling) -- done 2026-11-20.**
- Now: after `didSave` (and `didOpen`) the document is in `m_awaiting`;
  a request on it waits in `waitForDocument` until its compile has run
  (§6.34 S4). The wait is off the message thread, but lsp-mode's
  completion-at-point, find-definition and find-references are
  synchronous, so Emacs freezes for the whole compile (up to
  `lsp-response-timeout`, 10 s) -- long on a cold parse worker or behind
  a running project-load unit.
- Change: `waitForDocument` waits at most a timeout (default ~1 s;
  `initializationOptions.saveWaitTimeoutMs`, 0 = don't wait), then the
  request is answered from the previous compile's state with the current
  text, as during typing. The compile is not cancelled; its diagnostics
  publish when it finishes. Completion answered this way is marked
  `isIncomplete`, so lsp-mode asks again.
- Decided: `didOpen` keeps the full wait (a document opened for the
  first time may have nothing to answer from). A save while an open's
  wait is pending keeps the full wait.
- Done as planned: `m_awaiting` maps a path to "only a save waits";
  `waitForDocument` waits until `saveWaitTimeoutMs`
  (`ServerState::saveWaitTimeoutMs`, default 1000, 0 = no wait) and
  returns whether the compile came in time; `answer()` passes that to a
  body taking a bool (completion: `isIncomplete`). `--log-requests`
  logs every wait (`compile-wait <path> N ms`, `(timed out: ...)`).
  Tests: unit `[d2]` (the option; a gated save compile: documentSymbol
  answered from the previous compile after >= the timeout, completion
  incomplete, the compile publishing after; a gated open compile still
  waited for in full -- the save test fails on the old code), Emacs
  test_60 (timeout 0: `M-.` right after a save answers from the
  previous compile, then the new class resolves; fails on the old
  binary). docs/usage.md `saveWaitTimeoutMs`.
- Found writing test_60 (see D7): on a file with thousands of symbols,
  the freeze after an edit is lsp-mode reading its own documentSymbol
  reply, not a compile wait.
- `--log-requests` notes a request answered after a timeout (`wait
  1000 ms (timed out)`), so a hang can be told apart from a slow answer.
- Tests: unit test with a compile held back (the queue's test hooks), a
  request returning within the timeout from the old state, then the new
  diagnostics; Emacs test that `M-.` after a save returns before the
  compile ends.

**D3. A status command: what the server thinks this file's project is.**
- `workspace/executeCommand` `svlsp.status` (and an Emacs command around
  it), for the current file: the config path discovery chose (and the
  candidates it passed over), the files / include dirs / defines it
  resolved, attached library DBs with their counts (D1), the project DB
  path, the queue (job running, jobs pending, indexing or not), and the
  parse worker (running, RSS, last restart).
- Answers "which config is in use" without reading the discovery order
  (`ProjectRegistry::discoverConfigPath`) by hand.

**D4. `tools/find-cxx20.sh`: show why a compiler failed the probe.**
- Now it prints only the first line containing "error". The CentOS 7
  case showed `'timespec_get' has not been declared in '::'`, which
  hides the cause: the conda env's sysroot (`.../sysroot/usr/include/
  time.h`, glibc 2.12) ahead of the system's. Print the last ~15 lines
  of the probe log, and for a header error the header path the compiler
  picked (`-H`), so a foreign sysroot is visible at once.

**D5. An `include whose file has errors says so at the directive -- done
2026-11-20.**
- Outcome: `CompilationController::compile` adds one Information row
  (source 'include', severity 3) per `include in the compiled file that
  reads a file with include or preprocessor errors -- the outermost
  directive when nested (`IncludeSite` now keeps the directive's columns):
  "this `include reads a file with an error: deep.svh:2: `include: cannot
  find \"x.svh\"", or "reads files with N errors: <two named>; and K
  more", include errors named first. Only under a project config, as the
  errors themselves. Tests: unit `[include-note]` (nested, counted, one per
  directive, none outside a project, cleared when fixed), Emacs
  test_62_include_note.sh (fails on the old binary).
- Found 2026-11-20 helping a user: `tb.sv` includes `common.svh`, which
  includes `uvm_macros.svh`. When the inner include fails, the only error
  about it is on `common.svh`'s own directive; `tb.sv` shows "undefined
  macro `uvm_info`" and the syntax errors that follow, and Emacs shows a
  file's diagnostics only while it is open -- the cause stays hidden.
- Change: a compile that reads an included file with include or
  preprocessor errors adds one Information diagnostic on the including
  directive in the unit's own file: "`common.svh` has errors: line 3:
  `include: cannot find \"uvm_macros.svh\"" (the first one or two, and a
  count). Nested: the outermost directive in the unit's file carries it.
- Tests: unit (a nested missing include: the note on the outer directive,
  naming the inner file and line; cleared when fixed), Emacs (the note
  shows in the opened file).

**D8. A pre-include option: headers read before every unit -- done
2026-11-20.**
- Outcome: `ProjectConfig::preincludes` (both parsers; a name found
  beside the config becomes its path, any other stays as written).
  `SvPreprocessor::preinclude` reads each one through `processInclude`
  before the unit's text (IncludeSite line 0), so its macros are
  defined, its records are the header's own, and the include-site
  machinery recompiles the units when it changes. The list is part of
  the inputs key (only when non-empty, so existing caches stay valid). A
  missing one is an unresolved IncludeDirective (its appearing
  recompiles) and no error in the unit; the server reports each once
  (found: logMessage; not found: showMessage Warning), `--build-db`
  warns. D5's note skips pre-include sites. Tests: unit `[preinclude]`,
  `[d8]`; Emacs test_63_preinclude.sh (fails on the old binary).
- Simulators compile a filelist as one compilation unit: a `define in an
  earlier file (often `uvm_macros.svh` listed first) is visible in every
  later one, and some projects rely on that and never include the
  macros where they use them. svlsp preprocesses each unit on its own
  (seeded only with the config's defines, and an included file with its
  includer's macros, §6.39), so such a file shows "undefined macro".
- Change: `-svlsp_preinclude <file>` in a `.f` (repeatable), `"preincludes":
  [...]` in `.svlsp.json`: each named header is preprocessed before
  every unit's own text, like `gcc -include` -- its macros defined, its
  records not repeated per unit. Resolved against the config's directory,
  then the include dirs. Simulator-style carry-over in filelist order was
  the alternative; rejected: each file's result would depend on the
  files before it, and an opened file's on the whole list.
- Tests: unit (parser for both config forms; a unit using a macro only
  the pre-include defines compiles clean; the header's own records
  stored once), Emacs (a file using `uvm_info` without including the
  macros, clean with the option).

**D7. documentSymbol on a large file freezes Emacs after every edit.**
- Measured 2026-11-20 (test_60's first version, a proxy timing each
  message): lsp-mode sends `textDocument/documentSymbol` after each edit
  (the headerline breadcrumb / imenu), and for a 4000-class package the
  reply is 3.25 MB (16000 symbols: class, field, function, argument).
  svlsp answers in ~0.1 s; Emacs then takes ~5 s to read and process it,
  and every request behind it (`M-.`, completion) waits. Not a compile
  wait -- D2 doesn't help.
- To look at: the reply's size per symbol (`detail`, both ranges,
  empty `children`), leaving out locals/arguments (lsp-mode's
  breadcrumb needs only the scopes), and how lsp-mode caches it. Ask the
  user whether their big files show it: a proxy log, or
  `(setq lsp-headerline-breadcrumb-enable nil)` as a test.

**D6. One name per file: symlinks resolved inside svlsp -- done
2026-11-20.**
- Found from a user report: an `include'd class file showed "undefined
  macro `uvm_info`" although its package included `uvm_macros.svh`
  first. svlsp compared paths as strings. When the config (or an include
  dir) reached the package through a symlink and Emacs opened the class
  file by its real path, or the other way round, the include site was
  recorded under one name and looked up under the other: no includer,
  so the file compiled on its own, without the package's macros (also
  duplicate rows for one file under two names). §6.33 C8 had kept
  client paths as sent and left "a file reached by two names is still
  two files".
- Fix: `pathnames::canonical` (`src/compiler/path_names.{h,cpp}`,
  `weakly_canonical`) names every file inside svlsp: client URIs at each
  `textDocument/*` handler and watched-file event (`toInternal`), config
  paths (`.f` and JSON), include dirs, resolved `include targets, `-y`
  matches, config discovery results and project keys. The client's name
  is recorded (`fromClient`: the file, and each directory above it whose
  canonical name differs); every URI sent back -- diagnostics,
  definition, references, rename, workspace symbols -- maps back through
  `clientUri` / `toClient` (the file's recorded name, else the deepest
  recorded directory). Config discovery walks up from the client's
  directory first, then the canonical one. `pathToUri` stays for the
  server's own keys.
- Tests: unit `[path_names]` (canonical, client-name mapping), server
  `[symlink]` "an included file reached through a symlink keeps its
  includer's macros, under the client's path" (both directions; fails on
  the old code), Emacs test_59.
- Library DBs built before this keep the paths they recorded; a project
  DB is reset by the version check (`checkDbVersion`) anyway.

**D9. A commit re-checked every cross-file warning in the project -- done
2026-11-24.**
- Outcome: `commit` collects the names the unit declares
  (`DeclaredNames`, every record's name; `all` when the unit has an
  `export`) and `refreshTypeRefDiagnostics` / `refreshImportDiagnostics`
  re-check only the rows naming one (a type row by its last segment, an
  import row by package or item). `commit(..., deferRefresh)`: the
  server's load jobs and `ProjectRefresher::apply` skip the re-check and
  add their names to `m_deferred`; `ProjectRefresher::finish` runs
  `refreshDeferred()` once. A compile of an open document during a load
  still refreshes at once. A generated project of N packages, each with 5
  unresolved types: `--build-db` N=200 47.4 -> 0.56 s, N=400 161.8 ->
  1.29 s, diagnostics identical to the old binary's row for row. Tests:
  unit `[d9]` (a commit checks only the matching warning -- 1 ref, not 3;
  an `export` re-checks all; a deferred commit clears nothing until
  `refreshDeferred`; a load of 8 units checks 30 refs, each commit
  re-checking all was > 100). Verified: unit 1288/1288, Emacs 355/355,
  corpus 1563 / 31, `test-integration-uvm` 15/15, UVM `--build-db`
  symbols (18772) and diagnostics (0) identical to the old binary's,
  `perf-check` no regression.
- Found 2026-11-24 with `tools/svlsp-sample.sh` on the user's big project:
  svlsp at 100% of a core for 12 h, the compile queue thread in
  `CompilationController::commit` -> `refreshTypeRefDiagnostics` ->
  `checkTypeRefs` -> `findSymbolsVisibleAt` (7.5 h of CPU in 9.7 h), the
  message thread waiting on the data mutex the commit holds.
- Cause: after each commit, `refreshTypeRefDiagnostics` re-resolves every
  `'reference'` row of every other file, and `refreshImportDiagnostics`
  every `'import'` row -- a project load is units x warnings lookups, and
  every edit one full pass.
- Change 1: re-check only the rows a commit can clear -- those whose name
  (the type name; the package or the item for an import) the unit
  declares. A unit with an `export` re-checks them all (`export q::*`
  makes names visible without declaring them).
- Change 2: a project load (the background queue's load jobs, and
  `--build-db`) defers the re-check to the end of the load and runs it
  once, over the names the whole load declared.

### 6.41 Protected (Encrypted) Code: `` `pragma protect ``

**Status:** done 2026-11-24 (P1-P4; see "Outcome"). Asked for by the
user (a big project with vendor IP). P-D1 decided 2026-11-24: an
Information note, with an option to turn it off. Encrypted code changes
rarely, so it will often live in a library DB built ahead (the user's
intent for a later step): regions are recorded there and read across the
attached DBs.

**Now** (checked 2026-11-24 on a two-file project): an IEEE 1800 §34
envelope -- `` `pragma protect begin_protected `` ... `` `pragma protect
key_block `` / `data_block` + base64 lines ... `` `pragma protect
end_protected `` -- is not recognised. `` `pragma `` lines pass the
preprocessor, and the base64 lines are a syntax error ("no viable
alternative at input 'aGVs...'"), so the file also takes the LL
re-parse (C2's two-stage fallback; slow on a big encrypted file). Every
name declared inside the envelope is unknown: a use of it in another file
is an `'reference'` Warning ("unknown type 'hidden_t'"), and an
instantiation of an encrypted module an unresolved-instantiation one.

**P1. The preprocessor skips protected envelopes.**
- `` `pragma protect begin_protected `` through `` `pragma protect
  end_protected `` is blanked (newlines kept, so positions map), and
  recorded as a `ProtectedRegion` (file, first and last line). A missing
  `end_protected` ends the region at the end of the file, with a
  `'preprocess'` Warning at the begin.
- `` `pragma protect begin `` / `end` (plaintext marked for encryption,
  §34.5.1) is ordinary code: parsed as before.
- Every other `` `pragma `` is dropped silently (§22.11: unknown pragmas
  are ignored by tools).
- Tests: unit (an envelope blanked, no parse error, the region recorded;
  a missing end; `begin`/`end` kept), and no `'compile'` diagnostic on the
  fixture above.

**P2. Where a region is: its scope (schema v21).**
- The walker gives each region the scope open at its first line (as an
  include site's scope, §6.30 / v16): `""` at file level, `ip_pkg`,
  `ip_pkg::C`, `m` for one inside a module. New table
  `protected_regions(file_id, line, end_line, scope)`, written by commit,
  also in library DBs (an IP library is the usual case). A whole-file
  envelope is a region at `""`.

**P3. Unresolved names with protected code in scope.**
- A name that doesn't resolve may be declared in a region the lookup
  could have reached: one whose scope is on the reference's scope chain,
  is a package it imports (wildcard, or `p::x` for `p`), or is `""` (the
  compilation unit: modules, packages, classes, typedefs).
- For such a name, instead of the Warning: an Information diagnostic
  "'hidden_t' is not declared in visible code; it may be declared in
  protected code (ip_pkg.sv:3)" -- or nothing. **Decision for the user**
  (P-D1): Information (recommended: says why a name gets no hover or
  definition) or suppressed.
- Applies to: type references (§6.21), the import check (§6.37: an
  item of a package with a region), unresolved instantiations (a region at
  `""`, or in a `-v` / `-y` library file), and the callee check (already
  fails closed). Qualified names (`ip_pkg::hidden_t`) look only at that
  package's regions.
- A region at `""` covers every unresolved type in the project; a
  project with whole-file encrypted IP then reports no unknown types at all.
  The note names the region, so that is visible.
- Hover / definition on such a name: "may be declared in protected code
  (file:line)" instead of nothing.
- Tests: unit (each check, each region scope: file, package, class,
  module; a region out of scope still flags), Emacs (the note in the
  opened file, hover text).

**P4. Performance.** A protected region costs nothing to parse once P1
blanks it; the D9 re-check already re-runs only for names a unit declares,
and a region declares none it can see, so P3 adds one region lookup per
otherwise-unresolved name.

**Outcome (2026-11-24).**
- P1: `CompilerDirectiveStripper` (pass 1, every file) blanks an envelope
  and returns it in `StripResult::protectedRegions`; VCS's `` `protected ``
  ... `` `endprotected `` too. The preprocessor collects included files'
  (`PreprocessorResult::protectedRegions`, once per file); the controller
  adds the primary's. An envelope with no end is an **Error**
  (`'preprocess'`, "protected envelope has no end"), not the planned
  Warning: every preprocessor error is an Error (§6.35 P4).
- P2: schema **v21**, `protected_regions`. The scope comes from the DB in
  `commit` (`scopeAtPosition(file, {line, 0}, false)`, once symbols and
  include sites are stored) rather than from the walker -- the walker
  never sees the blanked lines, and this needs no parse-worker encoding.
  `SymbolDatabase::protectedRegions()` reads this DB and every attached
  library DB (one built before v21 has none).
- P3: `SymbolDatabase::protectedRegionReaching(regions, reach, path,
  pos, qualifier)` with `ProtectedReach::{Type, Package, PackageItem,
  Design}`; `markProtected` appends "; it may be declared in protected
  code (file:line)" and sets severity 3, or drops the diagnostic when
  `protectedNotes` is off. Used by the type check (`runTypeCheck`,
  `recheckUnits`, `refreshTypeRefDiagnostics` -- which also turns a
  standing Warning into a note), the import check (`importDiagnostic`,
  all three paths) and unresolved instantiations (`LibraryResolver`,
  `refreshLibraryDiagnostics`). A unit with a region re-checks every
  other file's warning (D9's `all`): the Warnings written before it was
  compiled become notes. The callee check needed nothing (fails closed).
- Option: `initializationOptions.svlsp.protectedNotes` (server) and
  `--build-db --no-protected-notes` (`LibraryDbBuilder::setProtectedNotes`,
  process-wide). Off is part of the inputs key (`configKey`), so switching
  recompiles; the default key is unchanged.
- Dropped: hover / definition text on such a name. The note is a
  diagnostic at the same position, which the editor already shows there.
- Not covered: a `-v` file that is encrypted as a whole is never compiled
  (it is only scanned for module names), so its region isn't recorded;
  a `-y` file named after the module is compiled, and its region is.
- Tests: unit `[protected]` (stripper: envelope, VCS form, unclosed,
  begin/end kept; DB: v21 migration; controller: scopes file / package /
  class / module and their removal, unclosed error, unqualified types by
  chain / import / unit level, qualified into a package with and without
  a region, unknown package, imports and instantiations, a Warning that
  becomes a note when the protected unit comes later, notes off, a
  library DB built from protected code), Emacs test_64_protected.sh.

### 6.42 LL Cost on Files With a Syntax Error: Ties the Parse Already Broke

**Status:** done 2026-11-25 (6d6ef4a). handoff's "Optional, LL cost"
item. A file with a syntax error is parsed twice (C2's two-stage parse:
SLL up to the error, then LL over the whole file), and while typing the
file usually has one, so each compile of a big unit pays LL.

**Measured first** (2026-11-25, release, all of UVM preprocessed): SLL
2.0 s cold / 0.29 s warm, LL 8.6 / 7.8 s -- LL's full-context
predictions are not cached, so a warm parse is no faster. One typo
(`int svlsp_err = ;`) in the UVM unit, two-stage as svlsp parses
(walk_dump): 3.6 s -> 10.3 s (line 1000) / 12.2 s (line 80000). The
"1068 `primary`, 1103 `hierarchical_identifier`" of the old note were
C2's numbering; after §6.39 the LL table was:

| decision | share | cause (every LL fallback an ambiguity) |
|---|---|---|
| `subroutine_call` | 46% (3.6 s) | `f(...)`: `tf_call` and `(package_scope \| class_qualifier) hierarchical_identifier select name_tail?` with an empty qualifier; LL read to the call's `)` (up to 377 tokens) |
| `variable_decl_assignment` | 16% | `e, es;`: `variable_identifier` and `class_variable_identifier ('=' class_new)?` |
| `primary` | 12% | `uvm_pkg::UVM_NONE`: `package_scope scoped_name` and `class_scope? scoped_name` |

Each is a true ambiguity the parse already resolves to the lower
alternative (SLL and LL alike), so taking the overlapping inputs out of
the higher alternative leaves every tree as it was.

**Change** (`grammar/Sv.g4`; the walker reads none of these rules'
inner structure, `variable_decl_assignment`'s alternatives aside):
- `subroutine_call`, as `scoped_name` in `primary` (§6.39): a name takes
  call parens, or no tail, only when dotted (`dotted_identifier`) or after
  `local::` / `this.` (`call_name_tail`). An undotted name after an
  optional scope takes a non-empty select (`nonempty_select`) or a
  `plain_name_tail`. `implicit_class_handle '.' method_call_body ...` is
  only for a keyword-named method (`this.unique()`); `this.f(...)` is the
  name forms'.
- `variable_decl_assignment`: a dynamic array and a class variable need
  their `= new` (`v[] = new[n]`, `x = new(...)`); a bare `x` / `v[]` is a
  `variable_identifier`, which the parse chose before too (its
  `variable_dimension` tags `v[]` the same).
- `primary`: no `package_scope scoped_name`; `p::x` is the class_scope
  alternative's (a lone `p::` is a one-segment class_scope), and only
  `'$unit' '::' scoped_name` stays.
- No longer accepted: an undotted call with a `with` clause as a
  statement (`f(1) with (...)`) -- already rejected in an expression since
  §6.39; only array methods (dotted) and randomize take one (IEEE
  1800-2017 7.12).

**Outcome.** LL on all of UVM 8.0-8.75 -> **2.1 s** (warm); the typo
case 11.5 -> 4.4 s (line 1000), 12.7 -> 5.2 s (line 80000); SLL
unchanged (0 errors, 2.0 s cold). What LL still spends (2.6 s prediction)
is type-or-value ties on a bare name -- `data_type` (class_type /
type_identifier / covergroup: `uvm_hdl_data_t value`), `system_tf_argument`
and `param_expression` (`$bits(T)`, `#(T)`: a type or an expression) and
`expression` -- which syntax can't decide and whose alternatives the
walker reads (`data_type`); not attempted. *Done 2026-12-20 as §6.75*
(the `expression` share turned out to be operator precedence, not a
type-or-value tie; left open there).

**Verified:** unit `[ll-ambiguity]` (2 cases: every narrowed form parses
under LL and SLL, and LL finds no tie in `subroutine_call`,
`variable_decl_assignment`, `primary`; both fail on the old grammar);
walk_dump identical to the old grammar's on all of UVM (two-stage and
LL), on both typo files, and on all 113 ibex files (each preprocessed from
`.svlsp.json`, UVM on the include path; two-stage and LL);
`tools/sv_tests_compare.sh` 0 regressions under LL and SLL; unit
1303/1303 (release and debug), Emacs 357/357, corpus 1563 / 31 (log
`build/release/corpus_2026-11-25.log`), `test-integration-uvm` 15/15,
`perf-check` small / uvm no regression. Also fixed:
`tools/grammar_profile` hadn't built since §6.40 D6 (`pp_dump` lacked
`path_names.cpp`).

### 6.43 One Macro Scope for the Project: the Undefined-Macro Check vs. Definition

**Status:** done 2026-11-29 (schema v23). See "Outcome" at the end of this
section. Step 1 (confirming the reported case in the user's project) was
not done: their project isn't available here; the Emacs test reproduces it.

**Reported** (a big project): a file shows `` undefined macro `FOO` ``,
yet hover shows `FOO`'s doc and go-to-definition jumps to the right
`` `define ``. The defining file is not `` `include ``d by the reporting
file (directly or through its includes); it is an earlier file of the same
compile (filelist), so a simulator sees the macro.

**Why the two disagree** (read 2026-11-29):
- Definition / hover / signature help / references look a macro up
  **project-wide**: `SymbolDatabase::findMacros(name)` returns every
  `macros` row in the DB (project files plus attached library DBs), and
  `pickMacro` (`src/lsp/macro_resolution.cpp`) prefers a definition earlier
  in the same file, then **any other file**, then a later one in the same
  file. Order and include reachability play no part.
- The error comes from the **unit's own preprocessing**:
  `expandMacroCall` (`src/compiler/sv_preprocessor.cpp`) flags a name not in
  the unit's `MacroMap`. `CompilationController::prepare` seeds that map
  only with the config's `defines`, its `preincludes` (§6.40 D8), and, for
  an included file compiled alone, its includer's macros (§6.39,
  `macrosOfUnit`). Each file of `config.files` is its own unit; nothing
  carries over from the files before it.
- So the navigation features already treat the whole project as one macro
  scope, but the check doesn't. §6.40 D8 met this case
  (`uvm_macros.svh` listed first, never included) and added `preincludes`
  as the workaround. Carrying macros over in filelist order was rejected
  there because "each file's result would depend on the files before it,
  and an opened file's on the whole list". The user's view now: everything
  in a project is one compile scope, so this decision is reopened.

**What the standard says** (IEEE 1800-2017, the published text, read
2026-11-29):
- **Macros have no scope inside a compilation unit.** 22.5.1: "Once a
  text macro name has been defined, it can be used anywhere in the
  compilation unit where it is defined. There are no other scope
  restrictions once inside the compilation unit." Also: `define "can be used
  both inside and outside design elements". Package, module, interface
  and class boundaries don't apply. A `` `define `` inside
  `package ... endpackage` (or in a file a package includes) is still
  defined after `endpackage`, in the rest of that file and in every later
  file of the unit. Importing the package plays no part.
- **From the point it is read, in order.** 5.6.4: a directive "shall take
  effect as soon as the compiler reads the directive" and "remain in effect
  for the rest of the compilation unless a different compiler directive
  specifies otherwise. A compiler directive in one description file can,
  therefore, control compilation behavior in multiple description files.
  The effects of a compiler directive are limited to a compilation unit
  (see 3.12.1)". 22.2: the scope "extends from the point where it is
  processed, across all files processed in the current compilation unit,
  to the point where another compiler directive supersedes it or the
  processing of the compilation unit completes."
- **Redefinition:** 22.5.1 c) "the latest definition of a particular text
  macro read by the compiler prevails when the macro name is encountered".
  `` `undef `` (22.5.2) and `` `undefineall `` (22.5.3) undo defines "within
  the compilation unit". `` `resetall `` doesn't touch macros (22.3: "Not all
  compiler directives have a default value (e.g., `define and `include).
  Directives that do not have a default are not affected by `resetall.").
- **Which files form a unit is the tool's choice** (3.12.1): "The exact
  mechanism for defining which files constitute a compilation unit is
  tool-specific". Tools shall support both "a) All files on a given
  compilation command line make a single compilation unit" and "b) Each
  file is a separate compilation unit". Under b), "compiler directives from
  one separately compiled unit shall not affect other compilation units".
  Included files "become part of the compilation unit of the file within
  which they are included". svlsp takes a) (step 2): a project config is
  one compilation unit, in file order. 3.12.1 also extends a unit across
  files while a declaration is incomplete at a file's end (not needed
  here).
- The project config (`.svlsp.json`, `.f`) defines no compile scope today:
  `ProjectConfig` has `files`, `defines`, `includeDirs` and `preincludes`,
  but no unit or scope setting. Mode b) could be an opt-out later
  (`"macroScope": "file"`), not part of this section.

**Step 1 -- confirm the user's case first** (no code). Check that the
reporting file and the defining file belong to the same project config
(`ProjectRegistry`, the server log's `[parsed]` / `[context]` lines), that
the defining file is in `files` (or included by one), and where it comes in
the list. Also rule out the other two ways to get here: the reporting file
opened outside any config (no config means no defines and no pre-includes),
and a macro that only a library DB defines (definition finds library
macros, the check never sees them).

**Step 2 -- the scope: compile order, as a compiler has it** (decided with
the user 2026-11-29). A project config is one compile, and its file
order is the compile order. A macro exists from the point its `` `define ``
is read: in the rest of its own file, and in every file after it in the
order, until an `` `undef `` / `` `undefineall `` (not `` `resetall ``,
22.3). Before that point it
doesn't exist, for `` `ifdef `` / `` `ifndef `` / `` `elsif `` as much as for
expansion. Each unit therefore starts with the macro state the files
before it leave: the config's `defines` and `preincludes`, then each
earlier unit's net effect, in order.
- Include guards keep working. A header's own `` `ifndef FOO_SVH `` comes
  before its `` `define FOO_SVH ``, so the file that first reads it sees
  the guard undefined. A later unit that includes it again sees the guard
  defined and skips the body, as the compiler would (its records are
  already stored by the first reader).
- A file's result depends on the files before it. D8 rejected that, and the
  user accepts it: it is what the compiler sees. Navigation should follow
  the same state. `pickMacro`, for a use the unit doesn't define, should
  pick the definition in effect at that point in the compile order (the
  last earlier `define` not undone), not "any other file".
- Pass-through rules to settle:
  - A file opened outside any config, or not in `files`: no
    predecessors, as today.
  - A file `` `include ``d by a unit, compiled alone: its includer's state
    at the include site (§6.39 context), which now includes the
    includer's predecessors.
  - `-y` / `-v` library files resolved after the list: they come after the
    last listed file.
  - Library DBs: their macros come before the first file only if
    their sources were compiled as part of the same compile. Decide
    (probably not: a library DB is its own compile, and the config's
    `preincludes` covers macros meant for every file).
- Alternative kept for the record: a project-wide fallback, ignoring order,
  used only for expansion. Rejected: not what a compiler does, and it would
  hide a real error in the order.

**Step 3 -- what each unit records** (macro dependencies only; this has
nothing to do with package `import` / `export`, which macros ignore). Per
unit, after its preprocessing:
- **Macro effect**: its net macro effect, in order. These are the `define`s
  (name, body, params, defaults, file and line) and `undef`s / an
  `undefineall` still in effect at the end of the unit, including those of
  its included files. The next unit's starting state is the fold of the
  previous units' macro effects over the config's defines, read from the DB
  without reparsing. Stored in a new table, or derived from the `macros`
  rows plus new undef rows; decide when the schema is designed.
- **Macro reads**: each name the unit looked up in its **inherited** state
  (not one it defined itself first), with what it saw: defined (and a hash
  of the definition) or not defined. This covers `` `ifdef `` /
  `` `ifndef `` / `` `elsif `` tests, expansions, and `` `undef `` of an
  inherited name. A lookup that saw "not defined" is a macro read too: that
  is how a guard or a feature switch depends on the files before it.

**Step 4 -- recompiles.** When a unit's macro effect changes (an edit, a file
added, removed or moved in the order, a config define changed), each later
unit's inherited state is recomputed, which is a fold, not a parse. A later
unit recompiles only when one of its macro reads now gives a different answer
(defined vs. not, or a different definition). Units whose macro reads still
match stay cached. This handles the bad-but-real case that must work: several
files sharing one guard name (or one switch macro), so that changing the
compile order changes which file's body is taken. Reordering changes
the inherited state, the `` `ifndef `` read of the shared name no longer
matches, and the unit recompiles. Then:
- A recompiled unit's macro effect may change in turn, so the check walks on
  down the order until nothing changes (one pass in order, no fixpoint
  needed, since a unit only depends on earlier ones).
- The inherited state's fingerprint goes into the inputs key
  (`inputsKeyFor`), so the existing cache check covers it, but only over
  the names it read, so an unrelated `define` earlier in the order doesn't
  recompile everything.
- Load / `--build-db`: `ProjectRefresher` already compiles `config.files`
  sequentially, in list order (`project_refresher.cpp`), so the first build
  sees each unit's predecessors already compiled. The incremental refresh
  has to compile in order too (changed units, then those whose macro reads
  break), and pass each unit its inherited state.
- Editing a file while typing: the edited unit's macro effect changes on each
  keystroke that touches a `define`. The re-check of later units (closed
  files) should run in the background, as §6.40 D9's one cross-file
  re-check per load does, not on the edit's own path.
- Cost to measure: the fold per unit over the `uvm_src` / ibex lists, and
  the size of the macro-read and macro-effect rows (UVM defines thousands of
  macros; mostly the effect of one unit, `uvm_macros.svh`'s includer).

**Tests (to write before the change):**
- Unit: a two-file config where b.sv uses `` `FOO `` defined only in a.sv
  (listed first, never included): no undefined-macro error, and the macro
  expands (the parse sees its body). With b.sv listed first it is still an
  error.
- Unit: a `` `define `` inside `package p; ... endpackage` in a.sv (or in a
  file that package includes) is defined in b.sv, which doesn't import p,
  and in a.sv after `endpackage`.
- Unit: a header included by a.sv and again by b.sv: b.sv's copy is
  skipped by its guard, and a.sv's records are intact; a.sv's own guard
  isn't predefined.
- Unit: `` `undef FOO `` in a.sv after its define, and b.sv's use is an
  error again; `undefineall` likewise.
- Unit, shared guard: x.sv and y.sv both start `` `ifndef SHARED `define
  SHARED ``. With order x, y, x's body is taken and y's is skipped.
  Swap the order in the config, and both recompile and the other body is
  taken. Unrelated later units stay cached.
- Unit: editing a.sv's `define body recompiles b.sv (which expands it) but
  not c.sv (which doesn't use it). Removing the define makes b.sv's
  error come back. Adding a define clears an error.
- Unit: `pickMacro` picks the definition in effect at the use, when two
  earlier files define the name (the later one wins).
- Emacs: the reported case. Open b.sv: no diagnostic, and definition
  still jumps to a.sv's define.
- Corpus / `test-integration-uvm` / `perf-check` unchanged (UVM includes
  its own macros), plus an ibex run comparing diagnostics before and after
  (expected: only undefined-macro errors go away).

**Docs:** `docs/usage.md` "Headers read before every file: `preincludes`".
The claim there that "svlsp compiles each file on its own, so such a file
shows undefined macro" changes: macros carry over in file-list order.
Keep `preincludes` for headers in no file list, and say that order in
`files` / the `.f` now matters, as it does for the compiler.

**Outcome (2026-11-29).** Implemented as steps 2-4 decided.
- **Preprocessor.** `MacroMap` is a class. With inherited macros
  (`SvPreprocessor::inherit`), it notes each lookup of a name the compile
  hasn't defined, undefined or cleared itself. That covers
  `` `ifdef `` / `` `ifndef `` / `` `elsif ``, an expansion, a multi-line
  invocation check, and `` `include `MACRO ``. Each read records the
  name's fingerprint (`macroFingerprint`: form, params, defaults, body;
  "" = undefined) and where the inherited `define is. `macroScope()` gives
  the reads and the `MacroEffect`: `clearAll`, plus each name the compile
  left defined (its last `define record) or undefined. It sits beside
  `PreprocessorResult`, because ~20 tests unpack that struct. Pre-includes
  count as the compile's own text.
- **Inherited macros** (`CompilationController::inheritedMacros`): the
  config's `defines`, then each earlier listed file's stored effect
  (`unit_checks` 'macro_effect', parsed and cached per file id until that
  unit commits again), in order. One exception: the macros `path` defines
  itself are left out. Its own guard, defined by an earlier file that
  included it, would otherwise skip its text and wipe its records. (An
  included file compiled alone already worked that way.)
  - A listed file gets these instead of `define(name, value)` per config
    define, so an earlier `` `undef `` of a config define holds.
  - An included file compiled alone starts from its includer unit's
    inherited macros, then that unit's macros (the context, part of the
    key).
  - A file not in the list (`-y` / `-v`, or no config) is compiled as
    before.
- **Cache and recompiles.** For a listed file, the inputs key is the base
  key plus `|macro-order`, plus each name it read with what it means now.
  The stored fingerprint uses what it read then. So reordering the list,
  or an earlier `define changing, misses the cache only for the files that
  read the name.
  - `commit` stores the reads (`macro_reads`, schema **v23**: `file_id`,
    `name`, `seen`, `def_file`, `def_line`, indexed by name) and the effect.
    When the effect's meaning changes, the units that read a changed name
    go to `takeMacroDependents()`.
  - `ProjectRefresher::apply` inserts those dependents into its compile
    list, after the unit and in config order; the server queues them at
    `kRest`, not forced. `parseStillValid` re-checks a speculative parallel
    parse's reads against the macros as they are at commit.
  - `ProjectRefresher::plan` schedules the readers of a removed unit's
    macros, since a removal shows in no read.
- **Navigation.** `SymbolDatabase::inheritedMacroAt(path, name)` reads the
  location from the file's own reads, or its include context's unit.
  `pickMacro` prefers it after a same-file earlier define. Hover,
  definition and signature help use `pickMacro(db, name, path, line)`.
- **ibex** (113 files): diagnostics identical (6), +6 symbols, all correct.
  `prim_util_pkg.sv` and `ibex_ex_block.sv` test `` `ifdef INC_ASSERT ``
  without including `prim_assert.sv` (listed 2nd), and now see it as the
  simulator does. 63 units read inherited macros (2411 reads). `clk_rst_if.sv`
  leaves UVM's macros (228 KB effect). `--build-db` 8.2 s, vs 8.9 s before:
  guarded headers' text is skipped in later units.
- **Docs:** `docs/usage.md` has "Macros across files: one compilation unit,
  in file order"; `preincludes` is now for headers no listed file reads.

**Verified:** unit `[macro-scope]` (10 cases: earlier/later order, a
define in a package, a guarded header read twice, `undef` and
`undefineall`, a shared guard swapped by reordering with an unrelated unit
staying cached, an edited / removed / restored define recompiling only its
reader, the dependents of a compile on its own, a parallel build
(jobs 4), a config define undefined by an earlier file, definition opening
the define in effect) plus the v23 migration; Emacs test_65_macro_scope.sh
(clean use, definition to the earlier file, the file before the define
still an error); unit 1318/1318 (release and debug), Emacs 360/360,
corpus 1563 / 31 (log `build/release/corpus_2026-11-29b.log`), `make
perf-check` small / uvm no regression; ibex rebuilt and diffed as above.

---

### 6.44 Completion After `::` (`pkg::`, `Class::`, `uvm_factory::get().`)

**Status:** done 2026-11-30, S1-S6 (schema v24, v25; see each step's "outcome"). Asked for by the user: "is completion for
static variables, functions or package scope supported, aka
`uvm_factory::get()` or `pkg_a::helper()`". It isn't. Decisions taken
2026-11-30 (the user took the recommendations, with S5 and S6 required, not
optional): see "Decisions" below.

**What happens today** (read 2026-11-30):
- `CompletionProvider::getCompletion` (`src/lsp/completion.cpp`) has two
  paths. Dot completion (`dotCompletionContext`, `src/lsp/symbol_utils.cpp`)
  accepts only `.` as a separator. Everything else is bare-name completion.
- `pkg_a::he|` therefore takes the bare-name path with prefix `he`: every
  visible symbol and keyword matching `he`, not `pkg_a`'s items. The list
  is wrong, not empty. `pkg_a::|` (empty prefix) offers the whole visible
  set.
- `uvm_factory::get().|`: the dot walk stops at `get()` because a `:`, not
  a `.`, comes before it. Segment 0 is then the bare name `get`, resolved
  from the cursor's scope. It finds nothing, or a different `get`.
  plan.md §6.27 left this open ("Static/class-scoped calls ... as segment
  0 ... left as a follow-up").
- `completionProvider` declares no `triggerCharacters`
  (`src/lsp/server_state.cpp`). Neither `.` nor `::` opens the popup on its
  own; the client opens it only when an identifier character is typed or
  completion is requested by hand.
- §6.30 and §6.32 both note the gap: "there is no `::` scope completion yet
  (when there is, `C::` should apply the same rule)"; "`::` completion
  doesn't exist yet, so `p::` isn't covered".

**What exists to build on:** hover/definition already resolve
`A::B::name`. `Resolver::resolveQualifierScope`
(`src/lsp/symbol_resolution.cpp`) walks a qualifier: package first, then
a class resolved as a type from the context, `$unit`, nested classes, and a
nested typedef followed to its class (`C::type_id::`). It skips `#(...)`
on a segment. `memberInScope` / `classChainRows` cover inheritance;
`memberAccess` and `baseClassChain` give the `local` / `protected` rule dot
completion already applies (`candidatesForResolvedType`).

**What the standard says** (IEEE 1800-2017):
- 26.3: `p::x` names an item **declared** in package `p`. Imports into
  `p` are not reachable through `p::`. Exports (26.6) only matter for
  `import`. So `p::` offers `p`'s own declarations only, the same set as
  `memberInScope(p, ...)`.
- 8.23, the class scope resolution operator, allows:
  - from outside the class hierarchy, **static** public members
    (properties and methods);
  - from within a derived class, public or protected members of a
    superclass, static or not (`Base::method()` calls the base version);
  - from anywhere, the class's type declarations (typedefs, nested
    classes), enum named constants, parameters / localparams, and
    constraints.
- `local` members are never visible outside their own class (8.18),
  through `::` either.
- `function C::m` / `task C::m` (out-of-block body, 8.24): the name after
  `::` must be one of `C`'s own `extern` prototypes.
- `std::` is the built-in package (`randomize`, `process`, `semaphore`,
  `mailbox`). It has no DB rows.

**Missing data: `static` isn't recorded.** The walker reads
`class_item_qualifier` in `beginClassItem` (`src/compiler/sv_tree_walker.cpp`)
but keeps only `local` / `protected` (`m_itemAccess`, stored as
`symbols.access`). Without it, `C::` can't tell `uvm_factory::get`
(static) from an instance method. Only the class-item qualifier counts.
`function static int f` (a method's *lifetime*, `lifetime` in
`function_declaration`) is something else and must not set it.

#### Steps (each ships alone, in this order)

**S1 -- `::` context and member listing (no `static` filter yet).**
- `scopeCompletionContext(text, line, character)` in `symbol_utils`, next to
  `dotCompletionContext`. The typed prefix, then the `::`-separated
  qualifier segments to its left, as `resolveAt` step 1 collects them:
  whitespace allowed around `::`, `C#(...)::` with its parameters skipped.
  It returns nullopt for a single `:` (`a ? b : c`, `begin : lbl`,
  `[3:0]`).
- `getCompletion`: when that context is found, before the dot check:
  - `std` -> a small built-in table (`randomize`, `process`, `semaphore`,
    `mailbox`), like `sv_builtin_methods.h`.
  - `$unit` -> top-level rows (scope "").
  - Otherwise `resolveQualifierScope` (expose it, or a
    `resolveQualifier(db, path, text, segs, at)` wrapper next to
    `resolveReceiverType`). An unresolved qualifier -> null, never the bare
    list.
  - Package scope -> `findSymbolsInScope(p)`, through
    `candidatesFromRows`.
  - Class scope -> the class's and its ancestors' rows, minus `local` ones
    outside the class and `protected` ones outside the hierarchy (the
    `accessible` rule of `candidatesForResolvedType`, factored out and
    shared). No built-in methods (`randomize` etc. are instance methods)
    and no keywords.
- The left side is resolved as a type from the cursor's context, as
  hover does. With an imported `uvm_pkg::*`, `uvm_factory::` works without
  `uvm_pkg::`. A name that is both a package and a class resolves to the
  package (resolveQualifierScope's order).
- The prefix stays `wordBeforePosition`. `::` isn't an identifier
  character, so `pkg::he|` filters on `he`.

*S1 outcome (2026-11-30):* done as above.
- `scopeCompletionContext` (`symbol_utils`) reads the qualifier over the
  whole text, not one line: whitespace and line breaks around `::` are
  allowed, as in `resolveAt`. A call before `::` (`f(1)::`) is not a
  qualifier; only `C#(...)` is.
- `resolveQualifier` (`symbol_resolution.h`) wraps
  `resolveQualifierScope` and says whether the scope is a class.
- `accessibleClassMembers` (`completion.cpp`) is the access filter
  factored out of `candidatesForResolvedType`. `obj.` and `C::` share it.
- `candidatesForQualifier`: `std::` from `STD_PACKAGE_ITEMS`
  (`sv_builtin_methods.h`); `$unit::` is the top level minus
  Module/Interface/Program/Package rows; a package gives its own rows; a
  class gives its accessible members (no `randomize` family, no `new`). An
  unresolved qualifier, or one naming a non-class member (`p::v::`),
  returns null.
- Tests: unit +13 cases (`test_completion_scope.cpp`, 10;
  `scopeCompletionContext` in `test_symbol_utils.cpp`, 3); unit 1331/1331,
  Emacs 360/360 (one unidentified failure in the first full run, then 360/360
  twice). Emacs `test_66` and the UVM corpus wait for the later steps, per
  "Tests".

**S2 -- record `static`, apply 8.23.** Schema **v24**.
- `ParseRecord::isStatic` (true for a class property or method declared
  `static`), set in `beginClassItem` next to `m_itemAccess`, for the rows
  the item declares in the class scope only (as access is).
  Serialized by `parse_worker` (worker format bump) and the parse cache
  (key bump, so cached records are re-walked).
- `symbols.is_static INTEGER NOT NULL DEFAULT 0` (migration v23 -> v24) and
  `SymbolRow::isStatic`. The v22 views stay as they are unless
  `v_class_members` should show it. Decide when writing it; it is
  additive either way.
- `C::` from **outside** `C`'s hierarchy offers: static Signal / Function
  / Task rows, plus Typedef, Class, Parameter / LocalParam /
  TypeParameter, EnumLiteral and Constraint rows (always allowed).
  From **inside** `C` or a subclass (`enclosingClassScopesAt` holds `C`
  or a class whose `baseClassChain` holds `C`), everything that isn't
  `local` to another class.
- Attached library DBs built at an older schema have no `is_static`. Treat
  their class members as "unknown": offer them (S1 behaviour) rather than
  hide them. Rebuilding the library fixes it. Check how §6.34 S7 / the
  library check handle a schema mismatch before relying on this.

*S2 outcome (2026-11-30):* done, schema **v24**.
- Walker (`beginClassItem`): `static` from a `class_item_qualifier`
  (direct, or inside a property/method qualifier). For a property, also
  the data_declaration's own `lifetime`: `const static int x;` parses
  `static` there, and on a class property it means the same thing. A
  method's lifetime (`function static int f`) is not counted. A method's
  locals and arguments, and anything outside a class, are never static.
- `ParseRecord::isStatic`, carried by the parse worker's format and stored
  in `symbols.is_static` (migration v23 -> v24, with the column guard the
  other ADD COLUMN migrations use). `v_class_members.is_static` was added
  at the end of the view (docs/db-schema.md).
- An existing project DB reads 0 for every row until its files are
  recompiled. A new svlsp build already resets every file
  (`checkDbVersion`), so after an upgrade they are.
- **By name, not per row:** `SymbolDatabase::staticMembers(scope)`, like
  `memberAccess`. An out-of-class body (`function int C::f()`) never
  carries `static`, and completion keeps the first row of a name, which
  may be the body. A library DB built before v24 counts every member as
  static, so they are offered rather than hidden.
- Completion, `C::` from outside the hierarchy (the cursor's enclosing
  classes and their ancestors don't include `C`): Typedef, Class,
  Parameter, TypeParameter and EnumLiteral rows always; Signal / Function /
  Task rows only when static; nothing else (a Covergroup). From inside:
  everything accessible, as S1. The hierarchy set is shared with the
  protected rule (`cursorHierarchy`).
- Tests: unit +4 cases (walker, migration, `staticMembers` x2), the S1
  completion cases extended (static/`const static`/extern prototype in,
  instance/lifetime-static/`local static` out from outside; instance and
  protected in from a subclass), parse-worker round trip. Unit 1335/1335,
  Emacs 360/360, `make test-tools` OK.

**S3 -- trigger characters.** `completionProvider.triggerCharacters =
{".", ":"}`.
- With `context.triggerKind == TriggerCharacter`, return null unless the
  cursor is a member context: `::` (S1) or a dot chain
  (`dotCompletionContext`). Without that guard a single `:`, a named
  connection `.port(` or `1.5` would pop up the whole bare list.
- Check the Emacs test client and lsp-mode's company backend: `:` shouldn't
  produce visible noise, and the null comes back quickly. Measure with
  `test_completion_latency`.

*S3 outcome (2026-11-30):* done. `completionProvider.triggerCharacters =
{".", ":"}` (`server_state.cpp`). In `getCompletion`, a request with
`context.triggerKind == TriggerCharacter` gets the `::` branch or the dot
branch, and null instead of the bare-name list (`a ? b :`, `[3:`,
`begin :`, `1.`, `.port(`, the first `:` of `::`). An invoked or typed
request is unchanged. While indexing, the server still turns a null into
an empty `isIncomplete` list (§6.34 S4). Tests: unit +2 (the capability;
trigger cases in `test_completion_scope.cpp`). Unit 1337/1337, Emacs
360/360. Not checked by hand in an editor: whether lsp-mode/company shows
anything for the null after a single `:`. It shouldn't, and the Emacs
suite stays green.

**S4 -- a `::`-qualified head in a dot chain.**
`uvm_factory::get().|`, `pkg::cfg.|`, `C::s_inst.|`, `C::f().g.|`.
- `ChainSegment` gains `qualifier` (the `A::B` segments before segment 0,
  empty for a bare head). `dotCompletionContext` reads it when segment 0
  is preceded by `::`, with the same walk as S1.
- `Resolver::receiverType`: a qualified segment 0 resolves through
  `resolveQualifierScope` + `memberInScope(scope, name, Callable/Value)`
  instead of `lookupBare`. The rest of the chain is unchanged.
- Knock-on effect: `resolveAt` step 3 uses `dotCompletionContext`, so
  hover / definition / references / rename on
  `uvm_factory::get().create_object_by_name` become exact instead of
  falling back. Dotted signature help (§6.27) gets
  `uvm_factory::get().print(` too. References/rename counts can change.
  Check `test_references_uvm` on the corpus.
- A call whose return type is a class type parameter
  (`C::type_id::create(...).`) is S6.

*S4 outcome (2026-11-30):* done.
- `ChainSegment::qualifier` (segment 0 only). `dotCompletionContext`
  reads it with `qualifierBefore` (`symbol_utils.cpp`), the reader
  `scopeCompletionContext` now shares. A `::` before segment 0 that isn't
  a readable qualifier (`f(1)::g().`) fails closed.
- `Resolver::receiverType`: a qualified segment 0 resolves through
  `resolveQualifierScope` + `memberInScope` (Callable for a call, Value
  otherwise), never `lookupBare`. A name the scope lacks gives nullopt even
  when a same-named bare one is visible.
- Through the shared paths, hover / definition / references / rename on
  `C::f().m` are exact now, and so are dotted signature help
  (`uvm_factory::get().print(`) and `pkg::C::inst = new`.
- Tests: unit +4 (`dotCompletionContext` with a qualifier; completion
  through `C::f().`, `pkg::C::f().f().`, `C::inst.`, `pkg::v.`, with a
  trigger; nothing for a qualified head that names nothing; exact
  resolution). Unit 1341/1341, Emacs 360/360. The corpus
  (`test_references_uvm` counts) runs once after S6.

**S5 -- out-of-block bodies** (required; the user, 2026-11-30). The UVM
style keeps prototypes in the class and bodies after it:
`function void my_env::build_phase(uvm_phase phase);`,
`task my_drv::run_phase(...)`, `function my_seq::new(string name = "")`.
- Context: the `::` qualifier is preceded by `function` / `task` (after
  optional `extern`-less qualifiers: `virtual`, `static`, a lifetime) and
  an optional return type (a keyword type, a `pkg::`/`C::` type name,
  `#(...)`, packed dimensions). Detect it from the blanked text before the
  qualifier, the same way `resolveAt` reads backwards. Write a small token
  reader for it, not a regex. A return type like `pkg::T` must not be
  mistaken for the method's own qualifier: the method's qualifier is the
  *last* `A::B::` before the cursor, and `function` / `task` comes before
  the return type.
- Offer `C`'s **own** Function / Task rows (not ancestors': 8.24, the body
  defines a prototype of `C`), plus `new` when `C` declares an
  `extern function new`. Prefer prototypes that have no body yet: a
  Function/Task row of `C` whose out-of-block body isn't recorded
  (`scopeAtPosition` gives `p::C::m` inside a body, so the bodies are
  known). Sort them first rather than hide the others, since a body may be
  in another file not yet compiled.
- After the name is chosen nothing else changes: hover/definition there
  already resolve to the prototype.
- No `static` filter here (S2's rule is for references, not definitions).

*S5 outcome (2026-11-30):* done.
- `outOfBlockKeywordBefore` (`symbol_utils`) reads backwards from where
  the qualifier starts, over at most 16 tokens: identifiers (qualifiers,
  keyword types, a type name), `::`, `#(...)`, packed `[...]`, until it
  finds `function` / `task`. Any other character (`=`, `;`, `(`) means a
  statement, not a header. `ScopeCompletion::outOfBlock` carries the
  keyword.
- `candidatesForOutOfBlockBody` (`completion.cpp`): the class's own
  prototypes, meaning leaf rows (endLine 0) of kind Function (with `new`)
  after `function`, or Task after `task`. A name with only a body row is
  defined in the class and isn't offered. A prototype with no body row yet
  ranks first.
- `Candidate::rank`: sorts before the fuzzy score, and gets a `sortText`
  even with an empty prefix (clients sort by label otherwise).
- Not distinguished: a `pure virtual` prototype looks like an `extern` one
  (both leaf rows) and is offered. Telling them apart needs a recorded
  flag; not worth a schema change unless it shows up as noise.
- Tests: unit +4 (the header detector; function/task/subclass/packaged
  class lists and order; a statement's `C::` isn't a header). Unit
  1345/1345, Emacs 360/360.

**S6 -- a class type parameter as a return or member type: `C::type_id::
create(...)`** (required; the user, 2026-11-30: "a common pattern and needs
to be handled").
- The shape: `` `uvm_component_utils(my_comp) `` expands to `typedef
  uvm_component_registry #(my_comp, "my_comp") type_id;`, and
  `uvm_component_registry #(type T = uvm_component, string Tname = ...)`
  declares `static function T create(string name, uvm_component parent,
  ...)`. The same goes for `uvm_object_registry #(T, Tname)` (`create(string
  name = "", ...)`), and for `uvm_config_db #(T)` (`get(..., inout T
  value)`), `uvm_resource_db #(T)`, `uvm_tlm_fifo #(T)`, `uvm_sequencer
  #(REQ, RSP)`, `uvm_driver #(REQ)`. The type of `create(...)` is
  `my_comp`, not `T`.
- What breaks today: `T`'s Signal/Function detail is the text `T`.
  `resolveTypeName("T")` finds the TypeParameter and resolves its
  **default** (`uvm_component`), because §6.21 step 1 decided a visible
  type parameter is its default. So `my_comp::type_id::create("c",
  this).|` would complete `uvm_component`'s members, not `my_comp`'s. Wrong
  rather than empty. The same applies to `req.` inside a
  `uvm_driver #(my_item)` subclass (`REQ req;` declared in the base).
- **Data that's missing:** parameter values are dropped from every type
  detail. `classTypeName` / `dataTypeName` (`src/compiler/sv_tree_walker.cpp`)
  keep the name and qualifier only, and a Class row's `extends` detail is
  the bare parent name. Record the specialization:
  - typedef / Signal / Port / Function return type: the `#(...)` actuals
    as a list of type texts, by position or by `.T(x)` name. Values (not
    types) aren't needed for member lookup and can be skipped.
  - a class's `extends B #(X)`: the same, for the inherited-member case
    (`req` in a `uvm_driver #(my_item)` subclass).
  - Where to store it: a new detail suffix after a separator (as Port uses
    `\x1F`), or a small `type_args(symbol_id, pos, name, type)` table.
    Choose when writing it. A suffix keeps every reader that splits the
    detail compatible if they cut at the separator; check them all
    (`handoff.md` "Encodings in `symbols.detail`" lists them). Schema bump
    (v25, or folded into S2's v24 if done together).
- **Resolution:** a "binding" travels with a resolved class:
  `{class row, map<type param name, actual type text + the context it was
  written in>}`.
  - `resolveQualifierScope` / `classInScope` / `followTypedef` return the
    binding from `C#(X)::` text and from a typedef's recorded actuals
    (`type_id` -> `uvm_component_registry` with `T = my_comp`, the context
    being `my_comp`'s class body, where the macro expanded).
  - `typeOfRow` / `receiverType`: a member whose type text is one of the
    owner's type parameters resolves to the bound actual, resolved in *its*
    context, falling back to the default only when unbound. An inherited
    member uses the binding the `extends #(...)` chain gives.
  - Positional actuals map to the class's TypeParameter rows in
    declaration order (needs their order: line/col is enough). Named
    actuals by name. A value parameter in between keeps the positions
    aligned.
- What it enables, besides `create(...).`: completion on `req.` / `rsp.`
  in a driver / sequencer subclass; `uvm_config_db #(my_cfg)::get(..., cfg)`
  is unchanged (its value is an argument, not a return), but signature help
  can show `inout my_cfg value` instead of `inout T value`; hover on
  `create` can show `my_comp create(...)`.
- Limits: no substitution inside expressions (`T::some_static`) beyond
  the member-type rule; no deduction from arguments; nested bindings
  (`A #(B #(C))`) resolve one level at a time, recursively, depth-capped
  like `m_typeDepth`.

*S6 outcome (2026-11-30):* done, schema **v25**.
- **Data.** `ParseRecord::typeParams` (a Class's parameter port names in
  order, value and type parameters alike) and `typeArgs` (the `#(...)`
  actuals of a Typedef's / Signal's declared class type, or a Class's
  `extends`; each actual's source text with whitespace collapsed, a named
  one as `.N(text)`; `\x1F`-joined). Stored in `symbols.type_params` /
  `type_args` (migration v24 -> v25), carried by the parse worker. Not in
  `symbols.detail`, so no detail reader changes. Read lazily by position
  (`SymbolDatabase::typeArgsOf`, memoized per Resolver) rather than added to
  every `SymbolRow` query. A library DB before v25 has none: its
  specializations fall back to defaults.
- **Resolution.** `TypeBindings` (formal -> actual text + where it was
  written) on `ReceiverType`.
  - `followTypedef` binds a typedef's actuals to its class (`type_id`).
    `resolveTypeName` / `classInScope` / `resolveQualifierScope` pass that
    out through an optional parameter.
  - `bindArgs` maps positional actuals in port order, named ones by name.
    An actual that is itself an outer formal takes the outer binding.
  - `bindingsForScope` composes `extends B #(...)` up the chain, so a member
    declared in an ancestor sees the ancestor's formals as bound.
  - `typeOfRow` substitutes a bound formal (resolving the actual where it
    was written), resolves a `#(...)` written in a return type with the
    owner's bindings (`uvm_component_registry #(T, Tname) get()`), and
    binds a variable's declared `C #(...)`. `receiverType` threads all of
    it: a qualified head, `super`, a bare inherited member, each segment.
- **What works:** `C::type_id::create(...).` (component and object
  registries), `C::type_id::get().create(...).`, `req.` in a
  `uvm_driver #(item)` subclass and through an intermediate parameterized
  class, `fifo.peek().` / `fifo.last.` on `uvm_tlm_fifo #(.T(item))`.
  Hover/definition on a member after `create(...)` is exact.
- **Not done:** a qualifier's own `C #(X)::` actuals aren't kept
  (`qualifierBefore` drops them), so `uvm_config_db #(cfg)::` binds
  nothing. Its `get` returns `bit`, so only signature help would show it.
  Signature help and hover still show the formal (`T create(...)`), not
  the actual. An unbound formal whose default is another formal
  (`type RSP = REQ`) takes that default as declared, not as bound. A Port
  (function argument) of a specialized type isn't recorded.
- Tests: unit +8 (walker formals/actuals; migration; parse-worker round
  trip; `test_completion_specialization.cpp`, 5 cases). Unit 1352/1352,
  Emacs 360/360, `make test-integration-uvm` 15/15, UVM corpus 1563 / 31
  (log `build/release/corpus_2026-11-30.log`; references counts identical
  to `corpus_2026-11-29b.log`, which also covers S4), `make perf-check`
  no regression.

#### Decisions (taken 2026-11-30)
1. **`C::` from outside the hierarchy offers static members only (8.23)**,
   plus types, parameters, enum constants and constraints. Until S2 lands,
   S1 shows everything with access applied.
2. **Trigger characters `.` and `:`** (S3), with the guard.
3. **S5 is required**, not optional, and so is **S6** (`type_id::create`).
   Order: S1, S2, S3, S4, S5, S6. S6 needs S4 (a qualified head in a dot
   chain) to be reachable from `C::type_id::create(...).`.

#### Tests
- Unit, `tests/unit/lsp/test_completion.cpp`:
  - `pkg::` (own items only; an item `pkg` imports is absent);
  - `pkg::C::`; `C#(int)::`; `C::type_id::` (the typedef followed);
  - `$unit::`; `std::`;
  - an unknown qualifier -> null;
  - `pkg::he` filtered;
  - `a ? b :|` and `begin :|` -> not a scope context.
- Unit, `test_completion_visibility.cpp` (negatives):
  - outside the hierarchy: `local` and `protected` members absent from
    `C::`, instance members absent after S2;
  - inside a subclass: `Base::` offers protected and instance members,
    never `local` ones.
- Unit: `scopeCompletionContext` cases in the symbol_utils tests; the walker
  records `is_static` (`test_sv_listener.cpp`); the v23 -> v24 migration
  (`test_database.cpp`).
- Unit (S4): `resolveReceiverType` with a qualified head; hover/definition
  on `uvm_factory::get().x` exact.
- Unit (S5): `function void C::|` offers `C`'s own methods only (an
  ancestor's absent), a bodiless prototype first; `function pkg::T C::|`
  takes `C`, not `pkg`, as the qualifier; `task C::|`; `function C::|`
  offers `new` when it is declared `extern`.
- Unit (S6): the walker records `#(...)` actuals on a typedef, a variable
  and `extends`; `C::type_id::create("x").|` completes `C`'s members (not
  the registry default's); a positional and a named actual; an unbound
  parameter falls back to its default; `req.|` in a `uvm_driver #(item)`
  subclass completes `item`'s members; `A #(B #(C))` one level each.
- Emacs: `test_66_scope_completion.sh` (fixture `scope_completion.sv`):
  `pkg::`, `C::` static-only, `C::get().`, a `:`-triggered request that
  returns nothing, `function void C::|`, `C::type_id::create("c").|`.
  Written 2026-12-01: 6 cases, typed over `// @name` lines of the open
  buffer; Emacs 366/366.
- UVM corpus, once at the end (not per step): `uvm_factory::`,
  `uvm_config_db#(int)::`, `uvm_factory::get().`,
  `my_comp::type_id::create("c", this).` and `req.` in a driver, against
  UVM's own classes. Check `test_references_uvm` counts after S4 and S6.

### 6.45 Specialization Leftovers: `C #(X)::`, Bound Types in Hover and Signature Help

**Status:** done 2026-12-03 (S1-S5); the completion-item leftover done
2026-12-04 with §6.46; decisions taken 2026-12-01
(the user took the recommendations). These are the items §6.44 S6
left open ("S6 outcome", "Not done"), plus the library-DB fallback S6
relies on. Asked for by the user: "plan the S6 leftovers as §6.45".

**What happens today** (read 2026-12-01):
- **`type RSP = REQ` defaults.** `bindArgs` (`src/lsp/symbol_resolution.cpp`)
  binds only the formals an actual is written for. An unbound formal falls
  through to `resolveTypeName`, which resolves the TypeParameter row's
  default text (its detail) where the *class* declares it. For `RSP = REQ`
  that text is `REQ`, which resolves to the TypeParameter `REQ` and then to
  *its* default (`uvm_sequence_item`), not to the bound `REQ`. So `rsp.` in
  a `uvm_driver #(my_item)` subclass completes `uvm_sequence_item`, not
  `my_item`. That is wrong rather than empty. `uvm_driver`, `uvm_sequencer`,
  `uvm_sequence` and `uvm_seq_item_pull_port` all declare `RSP = REQ`.
- **A qualifier's own actuals.** `qualifierBefore` (`symbol_utils.cpp`)
  skips the `#(...)` after a segment, and so does `resolveQualifierScope`
  (resolveAt step 1). `uvm_config_db #(my_cfg)::get(` and
  `uvm_pool #(string, item)::get_global(...).` resolve against the unbound
  class, so every formal takes its default.
- **Hover and signature help show formals.** `HoverProvider::getHover`
  shows `displayDetail(best)` of the resolved row, and signature help
  builds its label from `portLabel` of `db.portsOf(scope)`. Neither knows
  the receiver it was reached through. `resolveSymbolAt` returns only
  `{row, exact}`; the bindings `receiverType` computed are dropped. So
  hover on `create` in `my_comp::type_id::create(` shows `T`, and
  `uvm_config_db #(my_cfg)::get(` shows `inout T value`.
- **Function arguments.** `enterTf_port_item` records a Port's type text
  but not its `#(...)` actuals (`setTypeArgs` is called for typedefs,
  Signals and `extends` only). In `function void f(uvm_tlm_fifo #(item) q);`
  `q.peek().` takes `T`'s default. A local variable (a Signal) already
  works.
- **Old library DBs.** A prebuilt library DB (`libraryDbs`, not one svlsp
  builds from `libraryDbSources`, which is rebuilt on a schema change)
  from before v24/v25 has no `is_static` / `type_params` / `type_args`.
  Static filtering is skipped for it and its specializations fall back to
  defaults. Nothing says so: `libraryDbProblems` (`db/library_check.cpp`)
  reports only a *newer* schema.

#### Steps (each ships alone, in this order)

**S1 -- a default that names another formal (`type RSP = REQ`).**
- In `bindArgs`, after the written actuals are bound: for each of `cls`'s
  formals still unbound whose TypeParameter default (the row's detail) is
  a bare identifier naming another formal of `cls` that *is* bound, bind
  it to the same actual. Repeat until nothing changes (`A = B, B = C`),
  capped at the formal count.
- Also when *no* actual is written at all (`extends uvm_driver`, or a bare
  `uvm_driver d;`): nothing is bound, so nothing changes. The defaults
  already chain correctly there.
- `bindingsForScope` gets it for free, since it composes through
  `bindArgs`.
- Only a bare formal name is substituted. A default such as
  `type RSP = my_rsp #(REQ)` is a written specialization: resolve it with
  `resolveSpecialized` with the current bindings as `outer`. That is the
  same rule `typeOfRow` already applies to a return type with `#`.
- Tests: `rsp.` in a `uvm_driver #(my_item)` subclass completes
  `my_item`; `rsp.` with `uvm_driver #(my_item, my_rsp)` completes
  `my_rsp`; a bare `extends uvm_driver` still gets the default; a chain of
  two defaults; a `#(REQ)` default. Extend the mini-UVM fixture in
  `test_completion_specialization.cpp`.

- **Done 2026-12-03.** `bindDefaults` (called by `bindArgs` once anything
  is bound): a bare-formal default takes that formal's binding, repeated
  to a fixed point; a `#(...)` default (`type W = fifo #(T)`) is bound to
  its text with the bindings in force carried along. For that,
  `TypeBinding` gained `outer` (a shared snapshot of the bindings its
  text's formals take), honoured where a binding is resolved
  (`resolveSpecialized`, `typeOfRow`). Two walker gaps found on the way
  and fixed: a TypeParameter's default lost its `#(...)` (now its
  `typeArgs`), and `C #(x) v;` at module level parses as a nettype with a
  delay, so the variable had no actuals (the delay's one expression is
  now its `typeArgs`; two or more actuals already went through
  `enterData_declaration`). UVM has both shapes (`uvm_in_order_comparator`'s
  `comp_type = uvm_built_in_comp #(T)`). Tests: completion `rsp.`
  (direct, through `mid_drv #(X)`, written RSP wins, no actual keeps the
  default), `C = B = A`, `W = uvm_tlm_fifo #(T)`; walker records both.

**S2 -- keep a qualifier's actuals (`C #(X)::`).**
- `qualifierBefore` keeps each segment as written (`uvm_config_db #(my_cfg)`),
  whitespace collapsed, instead of dropping the `#(...)`. The readers that
  only want the name (the S5 header detector, the `$unit`/`std` checks)
  cut at `#`.
- `resolveQualifierScope` splits each segment with `splitSpecialization`
  and binds a class segment's actuals with `bindArgs`, written at the
  cursor. A later segment that is a nested typedef (`C #(X)::type_id`) or
  a nested class takes those bindings as `outer`. It returns them through
  the optional `TypeBindings*` it already has.
- `QualifierScope` gains `bindings`. `receiverType`'s qualified head
  (§6.44 S4) passes them to `bindingsForScope` instead of `{}`. So
  `C #(X)::get().` and `C #(X)::inst.` complete with `X` bound.
- The member *list* after `C #(X)::` doesn't change (names don't depend on
  bindings), so `candidatesForQualifier` needs nothing. S3 uses the
  bindings.
- resolveAt step 1 (hover/definition on `C #(X)::m`) reads the same
  segments, so it binds too. References and rename are unaffected: they
  match rows, and the bindings don't change which row.
- Tests: `scopeCompletionContext` / `dotCompletionContext` keep `#(...)`
  in the qualifier (positional, named, nested `#(A #(B))`, across a line
  break); `pool #(item)::get_global().` completes `item`'s members; the
  §6.44 S1/S4 cases unchanged.

- **Done 2026-12-03.** As planned, with `whitespace collapsed` meaning
  no space after `(` or before `)` / `,`. Also: an actual that mentions an
  outer formal (`uvm_object_registry #(param_item #(P))` inside
  `param_item`) keeps the outer bindings (`TypeBinding::outer`), so
  `param_item #(my_comp)::type_id::create().payload.` completes
  `my_comp`; a nested class (`C #(X)::inner::`) takes the enclosing
  class's bindings (`classInScope` / `followTypedef` take `outer`). The
  `#(...)`-keeping change pinned two `test_symbol_utils` cases, updated.
  Tests: `uvm_pool #(string, item)::get_global().`, named actual,
  `get_global_pool().get_global().`, `uvm_config_db #(c)::last_value.`,
  the nested typedef and class, unspecialized default, the `::` member
  list unchanged.

**S3 -- hover and signature help show the bound types.**
- `ResolvedSymbol` gains `TypeBindings bindings`: the ones in force for
  the row's own scope (`bindingsForScope` of the owner, as
  `receiverType` already computes at each segment). It is empty for
  anything reached without a specialized owner, which is every case
  today.
- `substituteFormals(text, bindings)` (`symbol_resolution`): replaces each
  whole identifier in `text` that is a bound formal with its actual's
  text. It doesn't descend into strings, and leaves a `pkg::T` or `x.T`
  alone, since only a bare formal is the class's own.
- Hover: the detail line goes through it (`→ my_comp`, not `→ T`). When
  anything was substituted, a last line lists the bindings used
  (`with T = my_comp`), so the formal stays visible.
- Signature help: `resolveCallName` returns the `ResolvedSymbol` (with
  bindings) instead of a bare row, and each `portLabel` goes through
  `substituteFormals`. So `uvm_config_db #(my_cfg)::get(` shows
  `inout my_cfg value` (needs S2) and
  `my_comp::type_id::create(` shows `my_comp` in its documentation line.
  A `new(` of a specialized class (`f = new("f", this)` with
  `uvm_tlm_fifo #(item) f`) gets the bindings of the variable assigned.
- Completion item `detail` (dot and `::` completion) can show the same.
  Do it if the bindings reach `candidatesFromRows` without a new parameter
  chain through every caller. Otherwise leave it and say so.
- Tests: hover on `create` after `my_comp::type_id::` shows `my_comp`
  and `with T = my_comp`; hover on `req` in a driver subclass;
  signature help on `uvm_config_db #(my_cfg)::get(`; an unbound formal
  still shows `T` (no `with` line); a formal-named text in a string is
  left alone.

- **Done 2026-12-03.** `ResolvedSymbol::bindings`, filled by resolveAt's
  four shapes (qualifier: its segments now keep `#(...)`; receiver chain:
  `receiverType` instead of `resolveReceiver`; bare inherited member:
  the cursor class's bindings) and by `resolveNew` for `f = new(` of a
  specialized variable. `substituteFormals` / `bindingsNote`
  (`symbol_resolution.h`). Hover: detail substituted, last line `with T =
  my_comp`. Signature help: `resolveCallName` returns the
  `ResolvedSymbol`; port labels substituted; the documentation starts
  with `→ <return type>` when that was bound and ends with the `with`
  line. `parseCallHeader` now reads `C #(X)::f(` -- before, signature help
  gave nothing for `uvm_config_db #(cfg)::get(`. Completion item `detail`
  not done here: the bindings don't reach `candidatesFromRows` without a new
  parameter through every caller (done later with §6.46, 2026-12-04: see
  "§6.45 leftover" under §6.46 S3). Tests: hover on `create`, `req`, `rsp`,
  `fifo.last`, unbound `T` without a `with` line; signature help on
  `uvm_config_db #(my_comp)::get(`, `type_id::create(`, `fifo = new(`,
  unbound; `substituteFormals` (strings, `p::T`, `x.T`, `8'hT`).

**S4 -- record `#(...)` on function and task arguments.**
- `enterTf_port_item`: `setTypeArgs` on the Port record, with
  `dataTypeArgs` of its data type, as for a Signal. `typeOfRow` already
  binds a Port's `typeArgsOf` (its `else` branch reads them for any row
  kind but Instance). Check that the lookup by position finds a Port row
  (same path/line/col/name/kind key).
- Module / interface ports of a class type are rare. Same code, so do
  them too if the port rule goes through the same helper. Otherwise leave
  them.
- No schema change: the columns exist (v25). A project DB is re-walked on
  a new svlsp build (`checkDbVersion`). A library DB built by a v25 svlsp
  before this step has no Port actuals until rebuilt; S5's notice can't
  see that (same schema). Say so in the outcome.
- Tests: walker records a Port's actuals; `q.peek().` on
  `uvm_tlm_fifo #(item) q` as an argument completes `item`; a `ref` and an
  `input` port.
- **Done 2026-12-03** (not committed yet). `TfPort` carries `typeArgs`
  (`dataTypeArgs` of its own type, inherited with the type on the comma
  shorthand `C #(x) a, b`); `enterTf_port_item` sets it on the Port
  record. No resolver change: `portValueType` cuts the `#(...)` off the
  detail, and `typeOfRow`'s name branch binds `typeArgsOf(row)`, whose
  position lookup finds a Port row. A prototype's (`extern task`)
  arguments get it too (same rule). Module/interface ports not done:
  they go through `enterAnsi_port_declaration`, a different path, and a
  class-typed one is rare. A library DB built by a v25 svlsp before this
  has no argument actuals until rebuilt (same schema, so S5 can't tell).
  Tests: walker -- positional, named, `ref`, `input` + inherited, no `#`,
  a prototype; completion -- `q.peek().`, `q.last.`, `s1`/`s2`, a `ref`
  argument with a named actual, a bare `uvm_tlm_fifo u` stays empty. Both
  fail without the walker change. Unit 1354/1354 (debug).

**S5 -- say when a library DB is older than the reader.**
- `libraryDbProblems`: a library at a schema *older* than
  `SCHEMA_VERSION` gets a line saying which features its data lacks, e.g.
  "was built at schema 23: `C::` can't tell static members (v24) or bind
  `#(...)` parameters (v25); rebuild it with this svlsp's --build-db".
  The feature list is a small table keyed by the version that added each
  feature, so a later bump adds a row.
- It is a note, not an error: the DB still works. Check both callers
  (`server.cpp` shows each problem as a Warning; `library_db_builder.cpp`)
  before adding it to the same list. If a Warning popup per startup is too
  loud for a usable DB, return it separately and send it as a LogMessage.
  Decide when writing it.
- A DB svlsp builds itself from `libraryDbSources` is rebuilt on a schema
  change already (`library_db_builder.cpp`), so it never shows this.
- Tests: `test_library_check` (or wherever `libraryDbProblems` is tested):
  a v23 DB gets the note naming v24 and v25, a v24 DB names v25 only, a
  current DB gets none.

- **Done 2026-12-03.** `libraryDbNotes` (`db/library_check`), table
  `kLibraryFeatures` {24 static members, 25 `#(...)` binding}, separate
  from `libraryDbProblems`. The server logs each note (LogMessage Info and
  stderr, no popup); `--build-db` prints it as `svlsp: note:`
  (`Result::libraryNotes`). Tests: v23 names v24 and v25, v24 names v25,
  current none, missing file none.

- **Verified 2026-12-03 (S1-S5):** unit 1361/1361 (debug), Emacs
  368/368 (test_66 + `rsp.` and hover on `type_id::create`), corpus
  1563 / 31 unchanged (log `build/release/corpus_2026-12-03.log`),
  `make perf-check` no regression. The first perf run showed local-member
  hover / references / rename at ~2-6 ms against 0.5-2 ms: the bare-name
  path computed class bindings for every name. It now does so only when
  the declaring class has formals; back to baseline.

#### Not in this plan
- `pure virtual` vs `extern` prototypes in `function void C::` (§6.44 S5).
  Separate, and needs its own recorded flag.
- Substitution in expressions (`T::some_static`, `T'(x)`), deduction from
  arguments, and value parameters (`#(.WIDTH(8))`) in types: unchanged
  from §6.44 S6's limits.

#### Decisions (taken 2026-12-01: the recommendations)
1. **Hover shows the bound type, plus a `with T = my_comp` line**
   rather than only the formal or only the actual.
2. **An older library DB is a LogMessage note, not a Warning popup**,
   since the DB still works. S5 reads the callers first and says so if
   that doesn't fit.
3. **Order S1-S5 as above.** S1 is the smallest and fixes a wrong answer
   (`rsp.`); S3 needs S2 for `uvm_config_db`.

#### Tests
- Unit per step as listed; `test_completion_specialization.cpp` grows the
  mini-UVM fixture (`RSP = REQ`, `uvm_config_db`, `uvm_pool`).
- Emacs: extend `test_66_scope_completion.sh` with `rsp.` (S1) and a
  hover on `create` after `type_id::` (S3).
- UVM corpus, once at the end: `rsp.` in a driver, `uvm_config_db
  #(int)::get(` signature help, hover on `type_id::create`, against UVM's
  own classes. `test_references_uvm` counts unchanged (S2 touches the
  qualifier reader).

---

### 6.46 Function and Task Signatures in Hover, Completion and Document Symbols

**Status:** done 2026-12-04 (S1-S4, with the §6.45 leftover: bound types
in completion items); decisions taken 2026-12-01
(the user took the recommendations). Asked for by
the user: hover no longer seemed to show a function's arguments ("plan
1-3 plus hover. the information taken from the comments should still
also be showed").

**What happens today** (read 2026-12-01, Emacs probe on the debug build):
- **Hover never showed arguments.** It isn't a regression: no version of
  `src/lsp/hover.cpp` read the ports. A Function/Task row's detail is its
  return type only, so hover on `dcmt_add` (fixtures/doc_comments.sv) is
  ``**Function** `dcmt_add` → `int` `` + the doc + `in *dcmt_c*`.
  The arguments the user remembers come from signature help (eldoc inside
  a call's parentheses), which still works (test_12 16/16, test_42 4/4).
- **Only signature help reads the arguments**: `db.portsOf(scope + "::" +
  name)` and `portLabel` (`signature_help.cpp`), which renders a Port's
  detail as `<direction> <type> <name>[ = default]`.
- **Completion** sends `displayDetail(row)` (the return type) as `detail`;
  `completionItem/resolve` adds the doc only. **Document symbols** send
  the same return type as `detail`.
- Completion has no item cap, so an unprefixed list can hold thousands of
  functions (UVM). One `portsOf` query per item is not acceptable there.

#### Steps (each ships alone, in this order)

**S1 -- one signature helper.**
- Move `portLabel` from `signature_help.cpp` to `symbol_utils` (signature
  help keeps calling it).
- `callableSignature(row, ports)` (`symbol_utils`): for a Function/Task
  row and its ports (as `portsOf` returns them, in order) returns
  `{ret, params}` -- `ret` the displayed return type (empty for a task, a
  `void` function keeps `void`), `params` the `portLabel`s. Formatters on
  top: `signatureLine` (`int dcmt_add(int a, int b)`, `task run(uvm_phase
  phase)`), `paramList` (`(int a, int b)`). A constructor reads
  `new(string name, uvm_component parent)` with no return type.
- It takes the labels, not the rows, so §6.45 S3's `substituteFormals`
  can map them first, whichever plan ships second.
- `SymbolDatabase::portsOfScopes(scopes)`: one query
  (`kind = 'Port' AND scope IN (...)`, chunked under SQLite's variable
  limit) returning a scope -> ports map, with `portsOf`'s ordering and
  first-set de-duplication (prototype + out-of-block body record the
  ports twice). `portsOf` becomes a one-scope call of it.
- Tests (unit): labels with direction, default (`int width = 8`),
  unpacked dims (`ref C q[$]`), no ports, task, `new`; `portsOfScopes`
  matches `portsOf` per scope, including a prototype + `C::` body.

- **Done 2026-12-04.** `portLabel`, `CallableSignature`,
  `callableSignature`, `paramList`, `signatureLine(sig, taskKeyword)` and
  `signatureBlock` (one argument per line) in `symbol_utils`.
  `SymbolDatabase::portsOfScopes` and `firstPortSet` (public static, so
  document symbols can apply it to a file's own rows); both go through
  `rowsOfKindInScopes(kind, scopes)`, chunked so that (1 + scopes) binds
  per attached DB stay under 899. `portsOf` is a one-scope
  `portsOfScopes`. An `input` direction isn't recorded (the walker drops
  the default), so `task t(input bit go)` reads `(bit go)`; `output`,
  `inout`, `ref` are kept.

**S2 -- hover.**
- For a Function/Task: the header becomes the signature,
  ``**Function** `int dcmt_add(int a, int b)` ``, instead of
  ``**Function** `dcmt_add` → `int` ``. The doc comment and `in *scope*`
  lines stay, in the same order: signature, doc, scope.
- A signature longer than 80 characters goes in a fenced `systemverilog`
  block, one argument per line (UVM has many 5-8 argument methods); the
  doc and scope lines follow it unchanged. (Decision 1.)
- Other kinds unchanged. Module/interface ports in hover are not in this
  plan.
- Tests: update `test_doc_comment_providers.cpp:88` and
  `test_hover_uvm.cpp:76,91` to the new header; new cases: a documented
  function shows signature **and** doc; a call site and the declaration
  give the same text; a default value; a task; `new`; a long signature
  wraps; a prototype + out-of-block body shows the arguments once.

- **Done 2026-12-04.** `callableHeader` (`hover.cpp`). Inline:
  ``**Function** `int f(int a, int b = 8)` ``, a task without the
  `task` keyword (``**Task** `run(uvm_phase phase)` ``), `new(...)` with
  no return type. Past 80 characters: ``**Function** `name` `` then a
  fenced `systemverilog` block from `signatureBlock`. The return type
  and every argument go through `substituteFormals` with the resolved
  bindings, so the `with T = X` line covers them (hover on
  `my_comp::type_id::create` reads `my_comp create(string name,
  uvm_component parent)`; it used to read `` `create` → `my_comp` ``).
  Tests: new `tests/unit/lsp/test_signatures.cpp`; `test_doc_comment_providers`,
  `test_completion_specialization`, `test_hover_uvm` (2) and Emacs
  test_66 updated to the new header; a corpus case on
  `uvm_component::set_report_severity_id_action_hier` (wraps;
  `set_report_id_action` is 56 characters and doesn't).

**S3 -- completion.**
- The list: a Function/Task item gets `labelDetails.detail =
  "(int a, int b)"` and keeps `detail` = the return type. lsp-mode shows
  `dcmt_add(int a, int b)   int` (`lsp-completion-show-label-description`,
  on by default). Ports come from one `portsOfScopes` call over the items
  `buildCompletionItems` actually returns (after filtering), not every
  candidate. A list longer than ~60 characters is cut with `…`.
- `completionItem/resolve`: `detail` becomes the full signature line; the
  doc stays in `documentation` as now.
- Send `labelDetails` only when the client advertises
  `labelDetailsSupport`; otherwise put the signature in `detail`.
  (Check where the client capabilities are kept before choosing how to
  pass it down.)
- Performance: `make perf-check` (uvm, uvm_src typing completion). If the
  batched lookup costs more than a few ms on an unprefixed UVM list,
  leave the list without arguments and fill them in resolve only, and say
  so in the outcome. (Decision 2.)
- Tests: unit -- labelDetails on a function, none on a Signal/Class,
  resolve's detail + doc, a member reached by dot completion, the
  no-labelDetailsSupport fallback.

- **Done 2026-12-04.** `buildCompletionItems` takes the DB and
  `labelDetails`: one `portsOfScopes` over the Function/Task items kept
  after filtering; `labelDetails.detail` = `paramList`, cut at 60 bytes
  with `…)`; `detail` stays the return type. Without
  `labelDetailsSupport`, `detail` = `signatureLine`.
  `ServerState::labelDetailsSupported()` reads
  `textDocument.completion.completionItem.labelDetailsSupport`
  (lsp-mode sends it); `getCompletion(..., labelDetails = true)`.
  Resolve looks the row up again (`findSymbolsInScope(scope, name)` at
  the item's path/line/col) and sets `detail` = `signatureLine`.
  Decision 2 held: the arguments stay in the list. A/B on `uvm` (server
  time, against the change with ports and bindings both off): the
  unprefixed 1067-item list 5.1 -> 6.4 ms, dot on a member 4.4 -> 5.4 ms,
  typing about +1 ms.

**§6.45 leftover -- bound types in completion items (done 2026-12-04).**
§6.45 S3 left completion item `detail` showing formals (`T`, `REQ`),
because the bindings didn't reach `candidatesFromRows`. Now:
- `classMemberBindings(db, path, text, classScope, bindings)`
  (`symbol_resolution.h`): for each class on the `extends` chain, the
  bindings in force for the members it declares; one walk up the chain
  (`Resolver::memberBindingsOf`). `QualifierScope` gained `bindings` (the
  qualifier's written `#(...)`).
- Completion passes `buildCompletionItems` a `Binder` (a closure
  computing that map) from `::` (the qualifier's class and bindings),
  dot (the receiver's class and `ReceiverType::bindings`) and bare names
  inside a class (the cursor's class, unbound: its inherited members see
  their `extends ... #(...)` actuals). The item's detail, its
  `labelDetails` arguments and resolve's signature line are substituted.
  The formals used travel in `data.bindings` (formal -> actual) for
  resolve.
- **Lazy.** The first version computed the map on every completion:
  `uvm` A/B +2 ms per completion and +6 ms on typing (the chain walk
  resolves each parent). The `Binder` now runs only when an item kept
  after filtering is declared in a scope that has TypeParameter rows
  (`SymbolDatabase::scopesWithTypeParameters`, one indexed query), which
  `perf_peer.get_fu` (all unparameterized UVM bases) never is.
- Tests: `test_completion_specialization` -- `my_comp::type_id::` `create`
  detail `my_comp` + resolve line, `uvm_config_db #(my_comp)::`
  `last_value` and `get`'s `inout my_comp value`, `fifo.` `last`/`peek`,
  bare `req`/`rsp` in a driver and through `mid_drv #(X)`, unbound `T` /
  `REQ` kept.

**S4 -- document symbols.**
- A Function/Task's `detail` becomes `int (int a, int b)` (clangd's
  shape: the name is already the symbol's name); a task `(uvm_phase
  phase)`. Ports come from the file's own rows (`symbolsForFile` already
  returns the Port rows; group by scope), so no extra query. An
  out-of-block body whose ports are only on the prototype elsewhere falls
  back to `portsOfScopes` for those scopes, one call.
- Tests: unit -- detail of a function, a task, a no-argument function, a
  class's methods.

- **Done 2026-12-04.** `DocumentSymbolsProvider`: Port rows grouped by
  scope, `firstPortSet` per callable; callables with no ports in the
  file (no arguments, or a body whose ports live elsewhere) go to one
  `portsOfScopes`. Detail `int (int a, int b)`, `void ()`, a task
  `(bit go)`, `new` `(string name)`. Tests: unit, including a body
  compiled alone in its own file.

**Verified 2026-12-04 (S1-S4 + the §6.45 leftover):** unit 1380/1380
(debug), Emacs **373/373** (test_67 new, test_66 updated), corpus
**1565 / 32** (+1 case; log `build/release/corpus_2026-12-04.log`),
`make test-integration-uvm` 15/15. `make perf-check` against the
committed `uvm` baseline flags typing completion (p90 15.1 -> 22.9 ms),
but that baseline is from a72cc17, and requests this change doesn't
touch (signatureHelp, hover, definition on inherited library methods)
are ~1.5 ms slower there too. Against 53ff374 (HEAD before this change)
built and measured the same day: no regression on `small` or `uvm`;
typing server 13.5 -> 14.6 ms, completion +0.1 to +1.8 ms server. The
committed `uvm` baseline wants a refresh (`make perf-baseline
SCENARIO=uvm`) on the commit this lands on.

#### Not in this plan
- Snippet insertion with argument placeholders, and inlay hints for
  argument names at call sites (follow-ups, asked for separately).
- Module/interface/program port lists in hover or document symbols.
- Bound type parameters in the signature: §6.45 S3.

#### Decisions (taken 2026-12-01: the recommendations)
1. **Hover format**: an inline `` `int f(int a)` `` header, switching to
   a fenced `systemverilog` block with one argument per line past 80
   characters. Not always a block, not always inline.
2. **Completion list**: arguments in `labelDetails` in the list itself,
   falling back to resolve-only if `make perf-check` shows the batched
   lookup costs more than a few ms on an unprefixed UVM list.
3. **Order S1-S4 as above**, independent of §6.45.

#### Tests
- Unit per step as listed.
- Emacs: new `test_67_signatures.sh` on fixtures/doc_comments.sv --
  hover on `dcmt_add` (declaration and call) contains
  `int dcmt_add(int a, int b)` **and** "Adds two numbers."; the
  completion item for `dcmt_` carries `(int a, int b)` in labelDetails;
  resolve gives the signature + doc; documentSymbol detail
  `int (int a, int b)`. test_42 unchanged (doc still shown).
- UVM corpus, once at the end: hover on `uvm_component::set_report_id_action`
  (wraps), completion after `this.` in a component, `make perf-check`.

---

### 6.47 The Preprocessor and Parser as Their Own Repo (a Submodule)

**Status:** planned 2026-12-03, re-read against the code 2026-12-19
(see "Re-read 2026-12-19" below; S0 added); **S0-S2 done 2026-12-19**
(see "S0-S2 outcome" below); **S3 done 2026-12-20** (see "S3
outcome"), **S4 done 2026-12-21** (see "S4 outcome"), S5-S7 not
started; reviewed for S5/S6 2026-12-23 (see "Review before S5"; R1-R4
come first). Decisions
taken 2026-12-19: D1 walker stays in svlsp, D2 `svfront`, D3 keep
history, D4 S0-S2 now and S3-S6 later (§6.39's rewrites then go into
svfront), D6 svfront owns the antlr4 version; S0 keeps the SQLite fix.
D5 (license) is open: needed only by S5. Asked for by the user: "split out the
preprosessor and the parser in a seperate git repo. it should then be
imported here as a submodule and the tools/build should still be able to
build the full thing. the new repo should also be able to build on its
own. the preprosessor and parser can then be used in different
projects" -- then "plan the split as §6.47, don't implement yet".

The library is called `svfront` below (D2 decides the name).

**What happens today** (read 2026-12-03):
- **The layering already allows it.** `svlsp_compiler`
  (`src/compiler/`, ~5k lines) has no include of `db/` or `lsp/`; it
  depends only on `svlsp_antlr4` (the parser generated from
  `grammar/Sv.g4`, 4k lines) and the ANTLR runtime. No `db/` or `lsp/`
  file includes the generated `SvLexer.h` / `SvParser.h`: only
  `sv_tree_walker.cpp` and `tests/unit/compiler/test_sv_parser.cpp` do.
- **One header mixes both sides.** `sv_preprocessor.h` includes
  `parse_record.h`, but only for `SourceLine` / `ColShift` (the
  preprocessor's source map); `ParseRecord` appears there in comments
  only. `MacroRecord` is the preprocessor's own (`sv_preprocessor.h`).
- **The parse and the walk are one call.** `SvTreeWalker::walk`
  (`sv_tree_walker.cpp:1964`) builds the lexer and parser, runs the
  two-stage SLL-then-LL parse (§6.33 C2) with `SvErrorListener`
  collecting `ParseError`s through the source map, and walks the tree
  with `SvRecordListener`. A user of the library needs the first half
  without svlsp's records.
- **Global namespace, `"compiler/..."` include prefix.** ~80 include
  sites in `src/db`, `src/lsp`, `src/main.cpp` and the tests
  (`project_config.h` 23, `parse_record.h` 22, `content_hash.h` 9, ...).
- **svlsp-shaped pieces in `src/compiler/`.** `project_config.h`
  (`ProjectConfig`: `libraryDbs`, `-svlsp_*` options) and so
  `filelist_parser`; `parse_worker` (runs `/proc/self/exe
  --internal-parse-worker`, `main.cpp:241`); `parse_cache`; the walker
  and `ParseRecord` and the records next to it (the symbol DB's model).
- **Build.** The top `CMakeLists.txt` uses `CMAKE_SOURCE_DIR` for the
  grammar, `cmake/` and the C++20 probe; FetchContent for the antlr4
  runtime (4.13.2) and Catch2 (v3.8.1); `svlsp_options` carries the
  Debug `-Werror` and sanitizers. `third_party/lsp-framework` is the one
  submodule, checked by the `foreach(_svlsp_submodule ...)` loop and
  `tools/build.sh --check`.
- **Tools.** `tools/grammar_profile/` is a standalone CMake project that
  reads `src/compiler/*.cpp` and the antlr runtime from svlsp's
  `build/release/_deps`; it builds `grammar_profile`, `pp_dump` and
  `walk_dump` (svlsp's walker). `grammar_profile.sh` and
  `sv_tests_compare.sh` drive them.
- **Tests.** `tests/unit/compiler/` has 11 files.
  `test_sv_error_recovery.cpp` includes `lsp/diagnostics.h`;
  `test_parse_worker.cpp` needs `SVLSP_EXE`; `test_sv_parser.cpp` and
  `test_sv_listener.cpp` read `examples/` (`SV_EXAMPLES_DIR`).
- **Version.** `cmake/GitVersion.cmake` runs `git describe --always
  --dirty`; `checkDbVersion` (`server.cpp:438`) and `--build-db` re-walk
  a DB built by another version, so a walker or preprocessor change
  always reaches the DBs.
- **Cost of the split, from history:** of the last 100 commits, 28
  touched `src/compiler/` or `grammar/`, and 17 of those also `db/` or
  `lsp/`. Of the last 17 grammar commits, 5 also changed the walker and
  1 changed `db/` or `lsp/`. Each such change becomes two commits (one
  in svfront, one bumping the pointer) after the split.

**Re-read 2026-12-19** (after §6.48-§6.74, at 417819b):
- Still as above: `compiler/` (6.4k lines) includes no `db/`, `lsp/` or
  `lint/` header; `sv_preprocessor.h` still includes `parse_record.h`
  only for `SourceLine` / `ColShift` (S1 not done); `SvTreeWalker::walk`
  still lexes, parses (two-stage) and walks in one call (S2 not done);
  only `sv_tree_walker.cpp`, `test_sv_parser.cpp` and
  `tools/grammar_profile` include the generated `SvLexer.h` /
  `SvParser.h`.
- **The walker's checks share `ParseError`.** §6.72 S5 / §6.73 S3: the
  walker's `coverage` and `return` errors are appended to the syntax
  errors in `walk()`, told apart by `ParseError::code`, and carried
  through the parse worker that way. `ParseError` moves to svfront in
  S1, `code` included: its comment says "a diagnostic's id" without
  svlsp's lint/publish terms. S2 keeps the walker's errors out of
  `ParsedSource` (see S2).
- **New in `src/compiler/`:** `sv_coverage_options.h` (LRM Tables
  19-1..19-4: the walker and 4 `lsp/` files) stays in svlsp;
  `BindRecord`, `TypeRefRecord`, `CallRecord` live in `parse_record.h`,
  which stays (D1).
- **Include sites:** 42 for the headers that move (`file_utils` 10,
  `path_names` 10, `content_hash` 9, `sv_preprocessor` 8,
  `compiler_directive_stripper` 4, `doc_comment` 1), not ~80: the 26
  files that include `parse_record.h` keep it (it includes
  `source_map.h` after S1).
- **Churn since 2026-12-03:** 73 commits; 14 touched `src/compiler/` or
  `grammar/` (10 the walker, which stays); 2 touched the grammar
  (3c937b9 §6.72, 0d534be §6.67-§6.70), both together with the walker,
  `db/` and `lsp/` -- two-repo commits after the split; none touched the
  preprocessor.
- **Found on the way (S0 fixes them):** `ParseCache`
  (`parse_cache.{h,cpp}`) is dead -- only `test_parse_cache.cpp` uses it
  (the DB cache replaced it, `compilation_controller.h`); the last 3
  cases of `test_sv_error_recovery.cpp` test
  `DiagnosticsPublisher::buildDiagnostic` (`lsp/diagnostics.h`) from the
  compiler tests; the antlr4 runtime's `GIT_TAG 4.13.2`
  (`CMakeLists.txt`) and the tool's `ANTLR4_TOOL_VERSION`
  (`cmake/ANTLR4Tool.cmake`) are two literals; `walk()` copies every
  result vector out of the listener (its accessors return `const&`).
- **Outside the split, same review:** `find_package(SQLite3 QUIET)`
  takes any system SQLite, but the migrations need 3.35 (`ALTER TABLE
  ... DROP COLUMN`) and `ON CONFLICT ... DO UPDATE` needs 3.24 -- an
  older system library builds and fails at the first migration (this
  machine has none and fetches 3.47.0). `svlsp_lint` links lsp-framework
  only for `lsp::json` (`lint_rules.cpp` reads `.svlsp-lint.json`).

**S0-S2 outcome (2026-12-19).**
- S0: 6231b2a `ParseCache` deleted (and its 10 cases); 4a8aaeb the 3
  `buildDiagnostic` cases in `tests/unit/lsp/test_diagnostics.cpp`;
  74aeb5b runtime `GIT_TAG ${ANTLR4_TOOL_VERSION}`; 1293131
  `find_package(SQLite3 3.35 QUIET)` (fake 3.31.1 headers refused, 3.40.0
  taken); 0c66eab `takeResult() &&` moves the walk's vectors out (UVM
  `--build-db` 4.85-4.91 s before and after: the parse dominates; DB
  rows identical but the build info).
- S1 2fbf32a: `compiler/source_map.h` (`ColShift`, `SourceLine`,
  `ParseError`); `sv_preprocessor.h` includes it, not `parse_record.h`.
  No svfront-side file includes `parse_record.h`, the walker, or a
  `db/` / `lsp/` / `lint/` header (grep).
- S2 3df2367: `compiler/sv_parse.{h,cpp}` -- `ParsePrediction`,
  `ParsedSource` (input, lexer, tokens, parser in `unique_ptr`s;
  hand-written move-assignment drops the old objects in reverse first,
  a moved-from object is empty), `parseSource`, the error listener
  (removed from lexer and parser once the parse reaches EOF);
  `translateLine` / `translateColumn` inline in `source_map.h`.
  `walk_dump` identical to S1's on UVM (two-stage, LL, SLL) and all 113
  ibex files (two-stage, LL; 14 with syntax errors).
- Checks: unit 1513 cases (debug, ASan + UBSan); UVM corpus 4445 / 38;
  Emacs 429/429; `make perf-check` small / uvm / uvm_src / gen_tb /
  uvm_src_db no regression.
- A read-only review after S2 (a separate agent) found no correctness
  bug in S0-S2 except the defaulted move-assignment, fixed before the
  commit. Its S3/S4 corrections are folded into those steps above. Its
  dependency items, fixed 2026-12-20 in one build commit:
  `svlsp_compiler` links `svlsp_antlr4` PRIVATE (no public compiler
  header includes antlr after S2); `svlsp_lint` links `lsp` PRIVATE
  (only `lint_rules.cpp` uses `lsp::json`); `unit_tests` drops
  `svlsp_db` and keeps `svlsp_antlr4` (two tests include `SvParser.h`),
  `uvm_corpus_tests` links only `svlsp_lib`; the SQLite amalgamation has
  a `URL_HASH SHA256`. `translateLine` / `translateColumn` stay in the
  global namespace until S3 gives them `svfront`'s.

**S3 outcome (2026-12-20).** After §6.75 (the LL ties, which needed the
walker too) as D4 left open.
- `lib/svfront/` by `git mv`: `CMakeLists.txt`, `cmake/` (`ANTLR4Tool`,
  `cxx20_probe.cpp`, new `SvfrontGenerateParser.cmake`), `grammar/Sv.g4`,
  `include/svfront/*.h` (the 8 headers), `src/*.cpp` (7), `tests/` (7
  files) and `tests/examples/` (was `examples/`). Everything moved is in
  `namespace svfront`; the headers are `<svfront/...>`. The generated
  `SvLexer` / `SvParser` stay global (ANTLR names them).
- svlsp's side: 52 files (`src/`, `tests/`, `tools/grammar_profile/`)
  changed only by `svfront::` and the include lines -- a script that
  skips comments and string literals; checked by diffing each file
  against HEAD with those two undone. The variables named `contentHash`
  (`symbol_database`) stay unqualified.
- CMake: svlsp declares Catch2 first, sets `SVFRONT_CXX20_HINT` (its
  `tools/build.sh` hint) and `SVFRONT_BUILD_TESTS` / `SVFRONT_WERROR` /
  `SVFRONT_SANITIZE` ON, then `add_subdirectory(lib/svfront)`, which
  replaces svlsp's C++20 probe, the antlr4 FetchContent, the grammar
  generation and `svlsp_antlr4`. `svlsp_compiler` is the walker,
  `filelist_parser` and `parse_worker` on `svfront::svfront`.
  `enable_testing()` is at the top, so ctest runs `svfront` and `unit`.
- svfront's options default to `PROJECT_IS_TOP_LEVEL`. The sanitizer
  question S3 left open: with `SVFRONT_SANITIZE`, the compile flags are
  PRIVATE (`svfront_options`) and `-fsanitize=...` is on
  `svfront::svfront`'s INTERFACE link options, so whatever links the
  sanitized library links the runtimes; a project that sets it OFF gets
  plain objects. `-Werror` never leaves svfront.
- Found by the standalone build: `svfront_tests` in Release failed 74
  cases with "Unknown error -1" -- the ANTLR runtime's `std::call_once`
  without libpthread, which `--as-needed` dropped (glibc 2.27 keeps
  pthreads apart; svlsp calls pthreads itself, Debug gets them through
  ASan). The parser target links `Threads::Threads` and, on Linux,
  `-Wl,--push-state,--no-as-needed,-lpthread,--pop-state`.
- Tests: `test_doc_comments` split -- its 4 `cleanDocComment` cases and
  the `` `define `` case (preprocessor only, so svfront's too; the plan
  said 4) stay in svfront, the 15 walker cases are svlsp's
  `test_doc_comments_walker.cpp`. svfront_tests 234 cases + unit_tests
  1280 = 1514, today's count. svlsp's `SV_EXAMPLES_DIR` is
  `${svfront_SOURCE_DIR}/tests/examples`; the Emacs harness exports
  `SV_EXAMPLES_DIR` (`tools/emacs-test-daemon.sh`) and the 12 scripts
  use it, so S6 changes one line.
- Tools, repointed in the same commit (S4 moves them): `tools/
  grammar_profile/CMakeLists.txt` reads `lib/svfront/{cmake,src,include,
  grammar}`; `grammar_profile.sh`, `sv_tests_compare.sh` default to
  `lib/svfront/grammar/Sv.g4`; `find-cxx20.sh` probes
  `lib/svfront/cmake/cxx20_probe.cpp`.
- Checks: `lib/svfront` copied alone to a scratch directory (no svlsp
  around it), configured, built and `ctest`ed in Debug and Release (the
  deps from local source dirs: `FETCHCONTENT_SOURCE_DIR_*`); svlsp from
  scratch in Debug and Release (a fresh build directory each, as
  `tools/build.sh` does) with ctest; unit 1514 cases (debug, ASan +
  UBSan); Emacs 429/429; `walk_dump` of UVM identical to §6.75's;
  `sv_tests_compare.sh` against the pre-move grammar: 0 regressions.

**What goes where** (D1):
- **svfront:** `grammar/Sv.g4` and the generated parser; the parse
  (S2); `sv_preprocessor`, `compiler_directive_stripper`, `doc_comment`,
  `content_hash`, `file_utils`, `path_names`; the source map
  (`SourceLine`, `ColShift`) and `ParseError`; `examples/`; the tools
  `grammar_profile`, `pp_dump`, `sv_tests_compare.sh`.
- **svlsp keeps:** `sv_tree_walker` and `parse_record.h` (`ParseRecord`
  and the other records), `sv_coverage_options.h`, `parse_worker`,
  `filelist_parser` + `project_config.h`, `walk_dump`. (`parse_cache`
  is deleted in S0.)

#### Steps (each ships alone, in this order)

S0-S4 happen inside this repo, with everything still building as one
tree; S5 makes the repo, S6 switches svlsp to the submodule. A stop
after any step leaves a working svlsp.

**S0 -- clean-up first** (each its own commit; added 2026-12-19).
- Delete `src/compiler/parse_cache.{h,cpp}` and
  `tests/unit/compiler/test_parse_cache.cpp` (dead; one file fewer to
  place).
- Move `test_sv_error_recovery.cpp`'s 3 `buildDiagnostic` cases to
  `tests/unit/lsp/test_diagnostics.cpp`; the file then needs no `lsp/` header and
  stays with the walker.
- `CMakeLists.txt`: the antlr4 runtime's `GIT_TAG
  ${ANTLR4_TOOL_VERSION}` (include `ANTLR4Tool` first), so tool and
  runtime are one version by construction (D6 then moves it to
  svfront).
- `walk()` moves the listener's vectors out (`&&` accessors or
  `take*()`), not copies; a `make perf-check` row on gen_tb / uvm_src.
- Not part of the split, same review: `find_package(SQLite3 3.35
  QUIET)` (else the fetched amalgamation), so an older system SQLite
  falls back instead of failing at the first `DROP COLUMN` migration.
- Check: unit suite (the case count unchanged minus `test_parse_cache`'s
  10), `tools/build.sh debug` / `release` from scratch.

**S1 -- the source map gets its own header.**
- `compiler/source_map.h`: `ColShift`, `SourceLine`, `ParseError`
  (moved from `parse_record.h`, which includes it, so no other include
  changes). `sv_preprocessor.h` includes `source_map.h` instead of
  `parse_record.h`; its two comments naming `ParseRecord::file` say
  "the file name as the source map gives it".
- Check: nothing under the svfront list includes `parse_record.h`,
  `sv_tree_walker.h` or a `db/` / `lsp/` header (a grep, written down in
  the outcome; S3 makes the build enforce it).
- Tests: none new; unit suite unchanged.

**S2 -- parse apart from the walk.**
- `compiler/sv_parse.{h,cpp}`: `ParsedSource parseSource(source,
  sourceMap, prediction)`. `ParsedSource` owns the `ANTLRInputStream`,
  `SvLexer`, `CommonTokenStream`, `SvParser` and the tree (the tree's
  nodes live in the parser), and holds `parseErrors`. It is move-only.
  `ParsePrediction` and `SvErrorListener` move here; the two-stage
  logic (SLL with `BailErrorStrategy`, then a full LL parse from the
  start) moves unchanged.
- `SvTreeWalker::walk` keeps its signature: `parseSource`, then the
  `SvRecordListener` walk over `ParsedSource::tree`, with
  `parseErrors` moved into `WalkResult`. No caller changes.
- `ParsedSource::parseErrors` holds the lexer's and parser's errors
  only. `walk()` appends the walker's own check errors (`coverage`,
  `return`, with their `code`) after them, as today; a library user
  never sees them.
- Check before committing: `walk_dump` output identical on UVM and
  ibex (both predictions); `make perf-check` shows no change (the
  parse is the same work; only ownership moved).
- Tests: `test_sv_parse.cpp` -- a clean file gives a tree and no
  errors in TwoStage, LL and SLL; a syntax error under TwoStage gives
  LL's message (the same one `test_sv_error_recovery` sees today); an
  error inside an `include maps through the source map to the included
  file.

**S3 -- `lib/svfront/`: the library's own tree and CMake, inside this
repo.**
- Layout: `lib/svfront/CMakeLists.txt`, `cmake/` (`ANTLR4Tool.cmake`,
  `cxx20_probe.cpp`, a `SvfrontGenerateParser.cmake`),
  `grammar/Sv.g4`, `include/svfront/*.h`, `src/*.cpp`, `tests/`,
  `tests/examples/` (today's `examples/`), `tools/`, `docs/`.
  `git mv`, so history follows.
- Namespace `svfront` for everything moved (D2); headers included as
  `<svfront/sv_preprocessor.h>`. svlsp's include sites (44 after S2:
  the re-read's 42 plus `sv_parse.h`'s 2) and the unqualified uses
  change in the same commit (mechanical; the build
  finds every miss). The generated classes (`SvLexer`, `SvParser`) keep
  their names: ANTLR names them after the grammar.
- `svfront_generate_parser(<target> GRAMMAR <file>)`: the
  `add_custom_command` + static library now in the top CMakeLists, as a
  function, so S4's tools build a parser from any grammar file with the
  same rule.
- The CMake works both ways: `CMAKE_CURRENT_SOURCE_DIR` /
  `CMAKE_CURRENT_BINARY_DIR` throughout; `option(SVFRONT_BUILD_TESTS
  ... ${PROJECT_IS_TOP_LEVEL})`; targets `svfront::parser` (generated,
  `-w`, system includes) and `svfront::svfront`, as ALIASes; its own
  `svfront_options` (Debug `-Werror`, sanitizers -- the same flags as
  `svlsp_options`, so one build never mixes sanitized and unsanitized
  code), linked PRIVATE for the compile flags: an outside project must
  not inherit svfront's `-Werror` (the sanitizer link flags still have
  to reach the final executable -- decide how in S3); `svfront::parser`
  stays PUBLIC on `svfront::svfront` (anyone walking the tree needs
  `SvParser.h`); the antlr4 FetchContent keeps its name `antlr4_runtime`
  (the tools find the runtime at `_deps/antlr4_runtime-src`); the C++20 probe and the FetchContent of the antlr4 runtime and
  Catch2 move here. svlsp's FetchContent of Catch2 stays and is declared
  first, so the two never disagree (FetchContent: the first declaration
  wins); D6 pins both to one version anyway.
- svlsp's top CMakeLists: `add_subdirectory(lib/svfront)` replaces the
  antlr and grammar sections and the moved sources;
  `svlsp_compiler` keeps the walker, `parse_record`,
  `sv_coverage_options`, `parse_worker`, `filelist_parser` and links
  `svfront::svfront`.
- Tests: the 6 existing files that need only svfront move to
  `lib/svfront/tests/` (`test_sv_parser`, `test_sv_preprocessor`,
  `test_compiler_directive_stripper`, `test_content_hash`,
  `test_path_names`, `test_doc_comments` -- 16 of its 20 cases use
  `SvTreeWalker` / `ParseRecord`: split them into a new svlsp
  `test_doc_comments_walker.cpp` first, so only the 4 `doc_comment`
  cases move), plus S2's `test_sv_parse`,
  in an `svfront_tests` binary, registered with CTest when built.
  `test_sv_listener`, `test_sv_error_recovery`, `test_parse_worker`,
  `test_filelist_parser` stay; svlsp's tests read the examples from
  `${svfront_SOURCE_DIR}/tests/examples` (`test_sv_listener` has 16
  `SV_EXAMPLES_DIR` uses).
- `tools/grammar_profile/CMakeLists.txt` reads `${SVLSP_ROOT}/cmake`
  and `${SVLSP_ROOT}/src/compiler/*.cpp`: S3's `git mv` breaks it, so
  S3 repoints those paths in the same commit (or S3 and S4 ship as
  one), else "a stop after any step leaves a working svlsp" fails for
  the tools.
- Check (the standalone build, before a repo exists):
  `cmake -S lib/svfront -B <scratch>` + build + `ctest`, with no
  svlsp checkout around it (copy `lib/svfront` alone to the scratch
  directory first, so a stray `../../src` fails). Also
  `tools/build.sh debug` and `release` from scratch, full unit suite,
  Emacs suite.

**S4 -- the tools follow.**
- `lib/svfront/tools/`: `grammar_profile` (`profile_main.cpp`,
  `slice.h`), `pp_dump`, `sv_tests_compare.sh`, and a
  `grammar_profile.sh` without `--walk-dump`. Their CMake uses
  `svfront_generate_parser` and fetches the antlr runtime itself, or
  reuses one from a given build tree (`SVFRONT_BUILD_DIR`, default the
  library's own `build/release`) -- no path into svlsp.
- `walk_dump` stays in svlsp (`tools/walk_dump/`): it builds the
  library's `svfront_generate_parser` for the chosen grammar plus
  svlsp's walker. `sv_parse.cpp` includes `SvLexer.h` / `SvParser.h`,
  so it too must be compiled against the chosen grammar: `walk_dump`
  cannot link `svfront::svfront` (built against the default grammar --
  two `SvParser`s). Either `svfront_generate_parser` also offers "the
  svfront core for this grammar", or `walk_dump` compiles `sv_parse.cpp`
  and `doc_comment.cpp` itself (as it does today). `tools/grammar_profile.sh --walk-dump` becomes
  `tools/walk_dump.sh --grammar FILE`, so "diff two grammars' walker
  dumps" keeps working for a grammar edit that needs a walker edit.
- UVM and ibex paths (`SVLSP_UVM_CORPUS_DIR`, `SVLSP_SV_TESTS_DIR`)
  get `SVFRONT_` names in the library, the old names still read.
- Check: `sv_tests_compare.sh` against HEAD gives "no regressions" and
  the same counts as before the move; `grammar_profile.sh --input
  slice` runs; `walk_dump.sh` output identical to S2's.

*S4 outcome (2026-12-21).*
- `git mv` into `lib/svfront/tools/`: `profile_main.cpp`, `slice.h`,
  `pp_dump.cpp` (from `tools/grammar_profile/`), `grammar_profile.sh`
  and `sv_tests_compare.sh` (from `tools/`). `walk_dump.cpp` to
  `tools/walk_dump/`. `tools/grammar_profile/CMakeLists.txt` deleted.
- `lib/svfront/cmake/SvfrontAntlrRuntime.cmake`:
  `svfront_fetch_antlr_runtime()` (the FetchContent block, cut out of
  svfront's `CMakeLists.txt`, which now calls it: one copy of the pin) and
  `svfront_use_antlr_runtime(BUILD_DIR dir)` (an imported `antlr4_static`
  from `dir/_deps/antlr4_runtime-{src,build}` if built there, else the
  fetch).
- `lib/svfront/tools/CMakeLists.txt` (standalone, one tree per grammar):
  `svfront_generate_parser` for `SV_GRAMMAR` + `grammar_profile`,
  `pp_dump`; `SVFRONT_BUILD_DIR` (default `<svfront>/build/release`). No
  path into svlsp. `tools/walk_dump/CMakeLists.txt` the same for
  `walk_dump`, compiling `sv_parse.cpp` and `doc_comment.cpp` itself
  (the S4 "either": no new svfront API).
- The library scripts: root is svfront's, `SVFRONT_BUILD_DIR`,
  `SVFRONT_OUT_DIR` (trees and results, default `<svfront>/build`),
  `SVFRONT_UVM_CORPUS_DIR` / `SVFRONT_SV_TESTS_DIR` (the `SVLSP_` names
  still read). `grammar_profile.sh` loses `--walk-dump` and gains
  `--prepare` (build, preprocess, print the input, exit), which
  `sv_tests_compare.sh` uses instead of the empty-list run;
  `sv_tests_compare.sh` takes HEAD's grammar with `git show
  HEAD:./grammar/Sv.g4` (relative to `-C`: the same after S5). A tree
  configured from another source directory (every pre-S4 tree in
  `build/grammar_profile/`) is wiped and configured again.
- svlsp: `tools/grammar_profile.sh` and `tools/sv_tests_compare.sh` are
  wrappers (`--walk-dump` exits with a pointer to `tools/walk_dump.sh`),
  all three sourcing `tools/svfront-tools-env.sh`: `SVFRONT_DIR`
  (`lib/svfront`, the one line S6 changes), `SVFRONT_BUILD_DIR` from
  `SVLSP_BUILD_DIR` or `build/release`, `SVFRONT_OUT_DIR=build` (the old
  output directories), `CXX` from `find-cxx20.sh` when that build has no
  cache. `tools/walk_dump.sh [--grammar F] [--input ...] [-- --ll|--sll]`
  builds in `build/walk_dump/<name>`.
- `lib/svfront/.gitignore` (`build/`).
- For S5: from S4 on, `tools/grammar_profile.sh` and
  `tools/sv_tests_compare.sh` are svlsp's wrappers, so the filter must
  keep those two old paths only up to the S4 commit (their history
  before it is svfront's). `tools/grammar_profile/walk_dump.cpp` and
  `tools/grammar_profile/CMakeLists.txt` are not svfront's: keep
  `profile_main.cpp`, `slice.h` and `pp_dump.cpp` by name, not the
  directory.
- Checks: baselines taken on HEAD before the move. `walk_dump.sh` on the
  UVM slice (`--ll`, `--sll`) and all of UVM (`--ll`, two-stage)
  byte-identical to `grammar_profile.sh --walk-dump`'s; `grammar_profile.sh
  -- --profile --top 5` the same decision rows, `--input uvm -- --sll`
  0 errors, 808605 tokens as before; `sv_tests_compare.sh` the same
  1020 parsed / 8 skipped / 1007 both pass / 13 both fail / 0 fixed /
  0 regressions. `lib/svfront` copied alone to a scratch directory:
  `tools/grammar_profile.sh` with svlsp's runtime reused and with an
  empty `SVFRONT_BUILD_DIR` (the fetch: 2.5 min), and
  `tools/sv_tests_compare.sh --old <copy>` there, preprocessing afresh:
  the same 1020 / 8 / 1007 / 13 / 0 / 0; and its Debug configure, build and `ctest` (svfront 234 cases), with the runtime-fetch move. `tools/build.sh debug` and `release` from scratch +
  ctest: unit 1295 cases, svfront 234, both pass
  (debug ASan + UBSan, release). Not from S4: ctest's per-case entries
  (`catch_discover_tests`) fail for the 18 TEST_CASEs whose names start
  with `-` (`--build-db ...`, `-v resolution ...`, filelist `-sv`, ...):
  Catch2 reads the name as an option ("Error(s) in input"). `ctest -j`
  also runs those per-case entries beside the `unit` entry, and they
  collide on shared fixtures -- run ctest serially, or the binaries.

**Review before S5 (2026-12-23, at bd2cda8).** A read of the split as it
stands -- svfront's CMake and scripts, svlsp's side, the S5/S6 steps --
for what breaks or gets hard once svfront is its own repo. Nothing is
broken today. R1-R2 before S5, R3-R4 before S6, the rest when convenient.
The review of S3-S4 before it found three bugs, fixed: b0bdd4d
(`make test-unit` ran no svfront case), and two from §6.76 in the same
range, 136d681 (rename across families) and bd2cda8 (the view-refresh
debouncer at shutdown).

*Breaks S5:*
- **R1 -- the filter collides.** S5 keeps the old paths
  `tools/grammar_profile.sh` and `tools/sv_tests_compare.sh`, then
  `--path-rename lib/svfront/:`. Since S4 (86d8add) both paths are svlsp's
  wrappers, and `lib/svfront/tools/grammar_profile.sh` renames onto
  `tools/grammar_profile.sh`: in every commit from 86d8add on, two files
  get one path (filter-repo is expected to stop with a path-collision
  error; not run -- it isn't installed here). S4's outcome says "keep
  those two old paths only up to the S4 commit", which `--path` can't
  express. Fix: a `--commit-callback` (or `--filename-callback` keyed on
  the commit) that drops the two root `tools/*.sh` paths from 86d8add on,
  tried on a scratch clone first; install `git filter-repo`.
- **R1b -- a history the filter misses.**
  `lib/svfront/tests/test_doc_comments.cpp` doesn't follow across S3
  (git sees a new file: S3 split the old file), so its history at
  `tests/unit/compiler/test_doc_comments.cpp` is lost unless that path
  is kept too. The full list of old paths of the files in `lib/svfront`
  (`git log --follow --name-only` per file), 29 paths: `cmake/{ANTLR4Tool.cmake,cxx20_probe.cpp}`,
  `grammar/Sv.g4`, `src/compiler/{compiler_directive_stripper,content_hash,
  doc_comment,file_utils,path_names,sv_parse,sv_preprocessor}.{h,cpp}`,
  `src/compiler/source_map.h`, `tests/unit/compiler/test_{compiler_directive_stripper,
  content_hash,path_names,sv_parse,sv_parser,sv_preprocessor}.cpp`,
  `tools/grammar_profile/{pp_dump.cpp,profile_main.cpp,slice.h}`,
  `tools/grammar_profile.sh`, `tools/sv_tests_compare.sh`; plus
  `examples/` (now `tests/examples/`) and the `test_doc_comments.cpp`
  above.
- **R2 -- a home path in the published scripts.** `lib/svfront/tools/
  grammar_profile.sh:50` and `sv_tests_compare.sh:31` default the UVM
  corpus to `/home/martin/src/verilator_test/uvm-core/src`; through the
  history it goes into the new repo. Fix: no default -- a clear error
  when `SVFRONT_UVM_CORPUS_DIR` (or `SVLSP_UVM_CORPUS_DIR`) is unset;
  svlsp's `tools/svfront-tools-env.sh` may set svlsp's default. Decide
  with D5 whether the old commits that carry it matter.
- **R2b -- comments that point into svlsp.** svfront has 147
  `plan.md` references and 33 more bare `§` ones, which the new repo
  can't resolve; some comments speak of svlsp, not the library
  (`content_hash.h` "the content hash svlsp stores", `source_map.h`,
  `sv_parse.h`). Fix before S5: reword the svlsp-specific ones; the
  README says once that § numbers are svlsp's `plan.md`.

*S6 is more than one line:*
- **R3 -- `lib/svfront` hardcoded in 7 places**, not the one line S6 and
  `tools/svfront-tools-env.sh` claim: `CMakeLists.txt:93`,
  `Makefile:71` (`build/debug/lib/svfront/svfront_tests`; the build path
  moves too), `tools/emacs-test-daemon.sh:16`, `tools/find-cxx20.sh:18`,
  `tools/svfront-tools-env.sh:12`, `tools/walk_dump/CMakeLists.txt:24`,
  `tools/walk_dump.sh` (help text); plus `handoff.md` (16 mentions) and
  the leftover `grammar/.gitkeep`. Fix: one `SVFRONT_DIR` in the top
  CMakeLists (the build path from `svfront_BINARY_DIR`) and one in the
  shell env file, used everywhere; then S6 is one line in each.
- **R4 -- the version can't tell svfront states apart.** Tried on a
  scratch repo: `git describe --always --dirty` gives `-dirty` for any
  submodule change (a worktree edit, a new submodule commit, an
  untracked file in it), so S6's "check that" holds -- but every such
  state is the same `<hash>-dirty`, and `checkDbVersion`
  (`server.cpp:466`) compares strings: after the first svfront edit, the
  next ones re-walk no DB. True for uncommitted svlsp edits today; after
  S6 a changed submodule is the normal state while working. Fix: append
  svfront's `git -C <svfront> describe --always --dirty` to
  `SVLSP_GIT_VERSION` (S6 plans it only for `--version`), or better a
  hash of `Sv.g4` and the preprocessor sources, so every edit changes the
  string.

*Drifts once there are two repos:*
- **R5 -- `walk_dump` reads svfront's private layout.**
  `tools/walk_dump/CMakeLists.txt` names `src/sv_parse.cpp`,
  `src/doc_comment.cpp`, `src/keywords.cpp` and includes `slice.h` from
  svfront's `tools/`. An svfront commit that adds a source those need (as
  §6.77's `keywords.cpp` did) or changes `slice.h` breaks it, and no
  svfront check builds `walk_dump`. Inside svfront, `tools/CMakeLists.txt`
  repeats the library's source list by hand the same way. Fix: an svfront
  function, e.g. `svfront_add_core(<target> PARSER <parser target>)`, that
  builds the core sources against a given parser; the library, its tools
  and `walk_dump` use it, so the list lives in one place (S4's "either",
  taken the other way).
- **R6 -- svlsp's tests read svfront's test data.** 11 svlsp test files
  (`test_sv_listener` and the Emacs scripts) read
  `${svfront_SOURCE_DIR}/tests/examples` and check exact positions. An
  svfront edit to an example breaks svlsp at the next bump. Fix: svlsp
  keeps its own copy of the examples it checks.
- **R7 -- the ANTLR jar has no hash.** `cmake/ANTLR4Tool.cmake` downloads
  `antlr-4.13.2-complete.jar` unchecked (the SQLite amalgamation has a
  `URL_HASH` since c462a5e). Fix: `EXPECTED_HASH SHA256=...`.
- **R8 -- a parent project can swap svfront's ANTLR silently.** An
  existing `antlr4_static` target is taken without a version check;
  `list(APPEND CMAKE_MODULE_PATH ...)` + `include(ANTLR4Tool)` picks a
  parent's same-named module first; the runtime's options are set in the
  parent's cache with `FORCE`. Fix: include svfront's modules by full
  path; check the runtime's version when the target already exists.
- **R9 -- the tools reuse a runtime of any version.**
  `svfront_use_antlr_runtime` takes the runtime in `SVFRONT_BUILD_DIR`
  (default svlsp's `build/release`) unchecked: after a D6 version bump,
  until that build is redone, the tools mix new generated code with the
  old runtime. Fix: compare the reused tree's `antlr4_runtime` version
  (its `_deps/antlr4_runtime-subbuild` stamp or `VERSION` file) with
  `ANTLR4_TOOL_VERSION`, else fetch.

*Minor:*
- svfront's tests use fixed `/tmp/svlsp_test_*` names: two checkouts
  testing at once collide (`unit_tests` shares none of them). Use a
  per-run temp directory.
- S5 waits on D5 (the license); the README and API page are not written.
- `SvLexer` / `SvParser` stay global (ANTLR's names): they clash with any
  other project's grammar named `Sv`. A line in the README.

*Checked and fine:* no svfront file includes svlsp code or reaches
outside `lib/svfront`; svlsp uses only svfront's public headers (the
walker and two unit tests include the generated `SvParser.h`, as D1
means); the options work both top-level and inside svlsp (CMP0077 NEW at
3.24); `path_names`' state is under a mutex; `sv_tests_compare.sh`'s
`git show HEAD:./grammar/Sv.g4` is the same in both layouts.

**S5 -- the repo.**
- From a fresh clone: `git filter-repo` keeping `lib/svfront/` and the
  old paths of every moved file (`src/compiler/<moved>`,
  `grammar/Sv.g4`, `examples/`, `tests/unit/compiler/<moved>`,
  `tools/grammar_profile/`, the two scripts), then `--path-rename
  lib/svfront/:`. Old commits keep the old paths; `git log --follow`
  crosses the S3 move. (D3.)
- Add a README (build alone, use as a submodule / FetchContent /
  `add_subdirectory`, the API in a page: `SvPreprocessor`,
  `parseSource`, the source map), a LICENSE (D5) and a `.gitignore`.
  Move `docs/decisions/sv-preprocessor.md` and the parser half of
  `docs/phase4-antlr4-compiler.md`; svlsp's copies point there.
- The remote (`git@github.com:martirog/svfront.git` or what D2 picks)
  is created by the user; nothing is pushed without asking.
- Check: a fresh clone of the new repo builds and passes `ctest` alone,
  Debug and Release, with `tools/find-cxx20.sh`'s compilers.
- First: R1/R1b (the filter's callback and keep-list), R2/R2b ("Review
  before S5").

**S6 -- svlsp takes it as a submodule.**
- `git rm -r lib/svfront`; `git submodule add <url>
  third_party/svfront` at S5's commit; `add_subdirectory(third_party/svfront)`;
  `third_party/svfront` joins the submodule check loop and
  `tools/build.sh --check`'s message.
- Version: `svlsp --version` also prints svfront's commit
  (`git -C third_party/svfront describe --always --dirty`, written by
  `GitVersion.cmake` into the same header). `SVLSP_GIT_VERSION`'s
  `-dirty` covers an uncommitted or unbumped submodule change (git
  counts a submodule that differs from the recorded commit as a
  change); check that, and if it doesn't, append svfront's describe to
  the string that `checkDbVersion` and `--build-db` compare, so a
  library change still re-walks the DBs.
- Docs: `docs/usage.md` and handoff's "Build and test": `git clone
  --recursive` / `git submodule update --init --recursive` (already
  there for lsp-framework), and where the grammar now lives.
- Check: fresh `git clone --recursive` of svlsp, `tools/build.sh
  debug` and `release`, unit + Emacs suites, UVM corpus once,
  `make perf-check`.
- First: R3 (one `SVFRONT_DIR`) and R4 (svfront in the version string)
  ("Review before S5").

**S7 -- the two-repo workflow, written down.**
- Appendix B gets "a change that touches svfront": edit in
  `third_party/svfront` on a branch, run svfront's checks
  (`svfront_tests`, `sv_tests_compare.sh` for a grammar change), commit
  and push there, then in svlsp commit the pointer bump together with
  the svlsp side (`feat(lsp): ... (svfront abc1234)`). Never commit an
  svlsp pointer to an unpushed svfront commit.
- Which checks run where: svfront -- its unit tests, sv-tests,
  `grammar_profile`; svlsp -- `walk_dump.sh` (grammar edits), unit,
  Emacs, UVM corpus, perf-check.
- handoff's commands section updated to match.

#### Not in this plan
- The walker, `ParseRecord` and the records in svfront (D1 keeps them
  in svlsp).
- `filelist_parser` / `ProjectConfig` in svfront: they carry svlsp's
  options (`libraryDbs`, `-svlsp_*`). A generic `.f` reader could be
  split from them later, if another project wants one.
- `install()` / `find_package(svfront)` export rules: a submodule,
  `add_subdirectory` and FetchContent cover the use cases named; add
  them when a project needs an installed copy.
- A C API, other language bindings, a shared-library build.
- The §6.39 "left open" grammar rewrites and parser gaps: D4 decides
  only whether they come before S5.

#### Decisions (taken 2026-12-19 except D5)
1. **D1 -- where the walker goes.** *Taken: stays in svlsp.* Recommended: **it stays in svlsp**,
   svfront = preprocessor + grammar + `parseSource`. The walker
   extracts exactly what svlsp's DB stores; symbol features (the
   steadier flow: 17 of the last 100 commits crossed layers) then stay
   in one repo. The cost: a grammar rewrite that reshapes a rule the
   walker reads (5 of the last 17 grammar commits) needs both repos.
   The alternative (walker in svfront) moves the friction to every new
   kind of record.
2. **D2 -- the name.** *Taken: `svfront`.* Recommended: `svfront` for the repo, CMake
   project, namespace and include prefix. Any name works; it is used in
   S3, so it must be picked before then.
3. **D3 -- keep history.** *Taken: yes.* Recommended: yes, `git filter-repo` as in
   S5. About an hour; without it the new repo starts at one commit and
   the grammar's history stays only in svlsp.
4. **D4 -- when.** *Taken: S0-S2 now, S3-S6 later.* Recommended: S1 and S2 any time (they make svlsp
   better on their own). S3-S6 after §6.45 S4 (the one open planned step
   that changes the walker and the LSP side together) and after the
   §6.39 grammar rewrites if those are to be done soon; §6.45 S1-S3/S5,
   §6.46, §6.40, §6.12 and §6.34's open items don't care.
   *2026-12-19:* §6.45 S4 is done. *2026-12-20:* the four §6.39
   rewrites this note named (`system_tf_call`'s optional `(`, `primary`,
   the dangling `else`, `class_type`) were already done in §6.39's
   follow-ups; its "left open" list was stale. What is left of the
   grammar work is small and unscheduled (the SVA overlaps, the sv-tests
   parser gaps), so nothing grammar-side holds S3-S6 back; it can be
   done in svfront after S5. §6.42's LL type-or-value ties, which needed
   the walker too, were done before S3 (2026-12-20, §6.75). S0 any time.
5. **D5 -- a license.** *Open: decide before S5.* svlsp has none today. A library meant for other
   projects needs one (MIT, Apache-2.0, ...). The user's call; S5 needs
   it.
6. **D6 -- one dependency version.** *Taken: svfront owns it.* Recommended: svfront owns the
   antlr4 runtime and tool version (4.13.2, `ANTLR4_TOOL_VERSION`) and
   svlsp uses what svfront fetches; Catch2 stays pinned to the same tag
   in both. (S0 first makes the runtime's tag read
   `ANTLR4_TOOL_VERSION`: today they are two literals.)

#### Tests
- Unit: S2's `test_sv_parse`; S3 moves the 6 files above (and
  `test_sv_parse`) to
  `svfront_tests`; the svlsp suite's case count drops by what moved and
  nothing else (the moved count plus svlsp's equals today's).
- Builds: S3 and S5 -- svfront alone from a copy with no svlsp around
  it; S6 -- svlsp from a fresh `--recursive` clone; `tools/build.sh
  --check` names a missing `third_party/svfront`.
- Parser: `walk_dump` identical (S2, S4); `sv_tests_compare.sh` no
  regressions (S4, S5).
- Emacs suite and `make perf-check` after S2, S3 and S6; UVM corpus once
  at S6.

---

### 6.48 §6.21 Leftovers: Name Ranges, Types in `#(...)` and Casts, Re-flagging at Once; with §6.12 and the §6.22 Follow-up

**Status:** **done 2026-12-05**, S1-S5 (results under "Done" below);
planned 2026-12-04, decisions D1-D4 taken the same day (the user took
the recommendations). Asked for by the user ("plan the §6.21
leftovers"), then "take the recommendations, commit the plan and start
all, performance is important at this time so stop anything that slows
down anything in a medium fashion. and replan the task and put it in the
plan. also do 6.12 and 6.22". The leftovers are those §6.21 lists:
re-flagging other files when a declaration is removed, name-length ranges,
and types inside `#(...)` and casts. §6.12 (a configurable debounce
interval) is S4, the §6.22 follow-up (UVM-corpus coverage for rename) is
S5.

**The performance rule (the user's, for every step).** Each step that
touches a request or compile path is measured with `make perf-check`
(small, uvm, `uvm_src`, plus `gen` for S3) **against a release build of
the commit before it, measured the same day** (the committed baselines
lag). Noise is up to ~1 ms or ~3 % of server time. A step that costs more
than that on any request (typing/completion, hover, definition, signature
help, references, edit -> diagnostics) or on UVM `--build-db` is reworked
until it doesn't; if it can't be, the slow part is **stopped**: left out,
behind nothing, and written down here with its numbers. A correct but slow
check is not shipped.

**Order** (cheapest and safest first): S1, S4, S5, S2, S3.

**What happens today** (read 2026-12-04):
- **Ranges.** A 'reference' warning is one character wide:
  `typeRefDiagnostic` (`compilation_controller.cpp`) builds
  `ParseError{line, column, message}` with `endColumn` 0. The column it
  needs has existed since schema v19 (`diagnostics.end_col`, §6.35 P2;
  `include` errors use it), and `DiagnosticsPublisher` already sends it.
  So this needs **no schema change**, contrary to §6.21's note. The same
  holds for 'import' rows (`importProblem`: at the package or item
  column) and 'call' rows (`checkMissingArguments`: at the call's
  start, though the record has the callee name's `nameLine`/`nameCol`).
- **What the walker records.** `TypeRefRecord {name, qualifier, line,
  column, file}` covers declaration sites only (§6.21 step 2). It skips
  `#(...)` actuals, casts and expressions on purpose: the grammar reads a
  plain name as a `data_type` in `$bits(sig)`, `#(.W(N))` and
  `arr[SIZE]`. `param_expression` is `mintypmax_expression | data_type |
  '$'`, so a bare `X` in `#(X)` may come out as either. A cast is
  `class_scope? scoped_name` + `cast_tail` (`primary`), and in RTL
  `WIDTH'(x)` is a size cast on a value parameter as often as `T'(x)` is
  a type cast. **A name in either place may be a value**, so the strict
  type check would flag valid code.
- **What is stored.** The unit's references are stored as
  `unit_checks(kind = "types")` (`serializeTypeRefs`: five
  `\x1f`-separated fields a line; `parseTypeRefs` skips a line with
  fewer). A field appended at the end keeps old rows readable.
- **Re-flagging is built, for refreshes only.** `ProjectRefresher`
  (§6.34 D3) diffs the declarations before and after (`diffNames`,
  `addChanged`: a removed name and its scope's last segment) and calls
  `CompilationController::recheckUnits(unitsWithChecks(), names)`. That
  re-runs, from the stored records, the type references, calls and
  imports whose name changed. A **live compile** (didChange/didSave)
  never does: its commit only *clears* other files' warnings for names
  it declares (`refreshTypeRefDiagnostics`, `refreshImportDiagnostics`).
  Deleting `class foo` from `a.sv` leaves `foo x;` in `b.sv` unflagged
  until `b.sv` recompiles or the project refreshes. §6.37 has the same
  note for imports.

#### Steps (each ships alone, in this order)

**S1 -- name-length ranges.**
- `typeRefDiagnostic`: `endColumn = column + name.size()`. That is the
  type's own name; the qualifier's position isn't recorded, so "unknown
  package or class 'q'" also underlines the name. The
  `refreshTypeRefDiagnostics` and `recheckUnits` paths go through the
  same function, so a re-made row keeps its range. Rows are deleted by
  line/column (`deleteDiagnostic`), so nothing else changes.
- With D1: 'import' rows cover the package or item name, and 'call'
  rows move to the callee name (`nameLine`/`nameCol`) and cover it.
- *Tests:* each source's row carries `end_col` (the `test_type_ref_check`
  and `test_import_check` cases, a missing-argument case), and a refresh
  keeps it. Emacs: test_52's warning has the name as its range.

**S2 -- types inside `#(...)` and casts.**
- `TypeRefRecord` gains `bool maybeValue{false}` as its last member: the
  name may be a value. It goes into the worker encoding, `walk_dump`
  (`typeref ... value`) and as a sixth stored field (an old row reads
  `false`).
- Walker sites, recursing into nested `#(...)`:
  - every `parameter_value_assignment` after a class type (declarations,
    `extends`, `implements`, return and argument types: wherever step 2
    records the type), on an interface or module instantiation, and on
    a `class_scope` in an expression (`uvm_config_db #(cfg)::get`,
    `C #(X)::type_id::create`);
  - a cast's prefix: a `scoped_name` (with its `class_scope`) followed
    by a `cast_tail`. A built-in, `type(...)` or a literal names nothing.
- An actual names something only when it is a (qualified) name, or a
  `data_type` naming a user type; arithmetic, literals, calls and `$`
  name nothing. `maybeValue` is set unless the actual has its own
  `#(...)` or is `virtual <interface>`. Those can only be types, and
  get the strict check.
- The check (`Resolver::typeRefProblem`): a `maybeValue` reference is
  fine when **anything** of that name is visible (`KindFilter::Any`: a
  type, Parameter, Signal, Port, EnumLiteral or genvar; through `q::` in
  the qualifier's scope). Otherwise the message is "unknown type or
  parameter 'X'", and the "not visible here (declared in pkg; missing
  import?)" form when it exists elsewhere. The skip rules stay as they
  are: built-in classes, `std::`, a type-parameter qualifier, macro
  expansions by position.
- *Cost:* UVM writes most `#(...)` inside macros, which the position
  rule skips. RTL `WIDTH'(x)` adds one any-kind lookup per cast, so the
  unit cache (one name, one innermost scope) has to cover them.
- *Tests:* listener cases (each site, nested `#(...)`, `maybeValue` set
  and not set, `$bits(sig)` / `arr[SIZE]` still none, source-map
  translation) and the worker round trip. `test_type_ref_check`: a valid
  value parameter in `#(N)` and `N'(x)` is not flagged; an unknown name
  is; `#(C #(Missing))` is flagged strictly; an attached library DB's
  type resolves. A stored row from before S2 still parses. Emacs: a
  `typeref_proj/` case for `#(missing_t)` and `missing_t'(x)`.
- *Acceptance:* `walk_dump` over UVM counts the new references. UVM
  `--build-db` must give **0 'reference' rows**, as in §6.21 step 5: UVM
  is valid code, so every hit is a false positive. `make perf-check`
  uvm and `uvm_src` show no regression; the `[types]` log line's
  milliseconds for the UVM unit are reported.

**S3 -- re-flag other files at once when a declaration goes.**
- Move `diffNames` / `addChanged` / `addAdded` from
  `project_refresher.cpp` into `CompilationController`, shared by both
  callers.
- `commit`: before the unit's symbols are replaced, read what the unit
  declared (`declarationsOfUnit(path)`); after, diff it against the
  new set. When a name went (`names.changed` not empty), and the commit
  isn't a deferred one (a load runs its own `recheckUnits`), call
  `recheckUnits(every unit with checks but this one, names,
  refreshedFiles)`.
- `recheckUnits` gains the `refreshedFiles` out-parameter: the files
  whose 'reference', 'call' or 'import' rows it changed. The server
  already republishes `refreshedFiles` (`server.cpp:210`), so `b.sv` gets
  its warning without being opened or saved.
- Added names need nothing new: they already clear at the commit.
- *Cost:* `recheckUnits` reads and parses every unit's three stored
  blobs. It runs only when a name went, but typing does that: each
  debounced compile of a half-typed rename removes the previous name.
  Measure it on `gen` (the generated multi-unit testbench, §6.34 S0) and
  `uvm_src`; D3 and the performance rule decide what happens past
  noise.
- *Tests:* `test_type_ref_check` cases:
  - `a.sv` loses `class foo`, so `b.sv`'s `foo x;` is flagged in the
    same commit and `b.sv` is in `refreshedFiles`;
  - putting it back clears the warning;
  - a function losing a port re-flags a call;
  - an imported item that goes re-flags the import;
  - a deferred (load) commit doesn't re-check.

  Emacs: in `typeref_proj/`, deleting the declaration with the user of
  it open shows the warning, without saving the user's file.

**S4 -- §6.12, a configurable debounce interval.**
- `initializationOptions.svlsp.debounceMs`: an integer, 1..10000;
  absent, wrong-typed or out of range means the 300 ms default (0 would
  mean "never coalesce", defeating §6.8). Read in
  `ServerState::handleInitialize` like `saveWaitTimeoutMs`, exposed as
  `debounceMs()`.
- `ChangeDebouncer::setDelay(ms)` under its mutex (§6.12 option (a)): it
  applies to deadlines scheduled after the call; a pending one keeps its
  own. `run()` reads `m_delay` under the same lock. Called from the
  `initialize` handler after `handleInitialize`.
- The edit -> diagnostics benchmark keeps the 300 ms default, so perf
  numbers stay comparable.
- *Tests:* `test_server_state` extraction matrix (valid, 0, negative,
  too large, wrong type, absent); `test_change_debouncer` (setDelay
  shortens later schedules, leaves a pending deadline);
  `test_server_debounce` (a `debounceMs` of 50 fires sooner end to end).
  Emacs: a test with `debounceMs` 50 that still publishes once per burst.
  `docs/usage.md` documents the option.

**S5 -- the §6.22 follow-up: rename in the UVM corpus.**
- `tests/uvm_corpus/test_rename_uvm.cpp`, through the corpus fixture
  like `test_references_uvm.cpp`. Cases: a local member (every edit is in
  the file, the count matches references'), a library method
  (`get_full_name`: the WorkspaceEdit's file and edit counts equal
  references' locations, no edit inside a macro body), a name rename must
  refuse (a built-in / a keyword position -> error, as the unit tests
  pin).
- Tests only; no perf rule applies. Runs with the corpus.

#### Decisions (taken 2026-12-04: the recommendations)

- **D1 -- ranges for 'import' and 'call' rows too:** yes, in S1. The
  missing-argument row moves from the call's start to its name.
- **D2 -- a strict check in `#(.T(X))` when the formal is a type
  parameter:** no, not in v1; every bare name gets the any-kind check.
- **D3 -- S3's cost:** re-check at every live compile while it stays
  inside the performance rule above (stricter than the ~20 ms first
  proposed). Past it, the name index (`unit_check_names`, schema v26)
  comes in S3 itself; if the index doesn't bring it under either,
  re-flagging stays at refresh/recompile time (stopped, as today).
- **D4 -- casts in S2:** yes; if their lookups break the performance
  rule, casts are stopped and `#(...)` ships alone.

#### Verification (each step)

- Unit and Emacs suites after every step. The UVM corpus, `make
  test-integration-uvm` and UVM `--build-db` (0 'reference' rows) once,
  after the last step (the batch rule). `make perf-check` per the
  performance rule after S1, S2 and S3, each against the step before it.

#### Done (2026-12-05)

All five steps; nothing was stopped. Unit tests 1393/1393, Emacs
377/377 (new `test_68_reference_leftovers.sh`, 4 cases), `make
test-integration-uvm` 15/15, UVM corpus 37/37 cases.

- **S1.** 'reference' and 'call' rows span the name (`endColumn` =
  column + name length; a call row now sits at the callee's name, not
  the call's start). No schema change.
- **S4 (§6.12).** `initializationOptions.svlsp.debounceMs` (1-10000,
  default 300) through `ServerState::extractIntOption` (shared with
  `saveWaitTimeoutMs`) and `ChangeDebouncer::setDelay`. Documented in
  usage.md.
- **S5 (§6.22).** `tests/uvm_corpus/test_rename_uvm.cpp`: `cancel`,
  `set_threshold` and `get_full_name` rename edits equal their
  references; illegal names and `new` throw. `get_full_name`: 709 edits
  in 748 ms.
- **S2.** `TypeRefRecord::maybeValue` (6th stored field; a 5-field row
  still reads as a type) for names in `#(...)` actuals (including a
  lone `#(X)`, which parses as a net delay) and casts (`X'(...)`, also
  in constants). Such a name may be a type or a value parameter/enum
  literal: "unknown type or parameter 'X'". An actual that is clearly a
  type (a specialized class, a virtual interface) stays strict. The
  refresh subject carries the flag as a trailing `?`. Cost: gen's type
  check went 76 -> 104 refs, 15 -> 18 ms; reworked by sharing the
  type-lookup cache with the value lookups, back to 15 ms.
- **S3 (D3).** A live commit diffs the unit's declarations before and
  after and re-checks other units at once (`liveChangedNames`, then
  `recheckUnits`). Reworked twice to meet the rule:
  1. *Which names.* Only what another unit can reach by name: package-
     or `$unit`-level declarations, and a package-level function's
     ports (its callers). A class's members, type parameters and its
     methods' ports are not (every class has `body`, `new`, `type_id`,
     `T`); a reference whose qualifier names a changed name is
     re-checked too. Before this, renaming a class in gen re-checked 453
     calls and 391 refs in 121 units: **1.5 s** per edit.
  2. *Which units* (schema **v26**, `unit_check_names`): each unit's
     callees, type-reference names and qualifier segments, imports'
     packages and items, written at its commit. A removal re-checks
     only the units listed under its names. A DB upgraded from v25
     reads every unit until each has its names
     (`unitCheckNamesComplete`).
  3. *Which files republish:* only those whose rows changed (same count
     deleted and written for calls; had vs. has a row for refs/imports),
     not every file of a re-checked unit.
  4. *The diff's own cost:* the "before" set is kept in memory from the
     unit's last live commit, so a commit runs one declaration query
     (0.2-0.5 ms on gen).
  Renaming `env_3_vseq` in gen now: 1 unit, 1 ref, 3 ms, 2 publishes
  (the package and the one file that uses it).

**Performance (release, same day, against a release build of 16417de).**
small, uvm, `uvm_src`: `make perf-check` "no regression" on every
request. gen, three alternating runs each, server time: edit ->
diagnostics base 119.6/110.3/104.2 vs. new 104.1/101.0/101.7 ms; typing
base 20.0/17.5/16.6 vs. new 19.3/18.1/18.3 ms -- within noise (the
machine drifted ~10 ms over the day; the committed baselines lag). UVM
`--build-db`: 4.67 s -> 4.63 s, 18736 symbols both, 0 diagnostics; the
DB grows 176 KB (+2.6 %, 1034 `unit_check_names` rows).


---

### 6.49 Completion Inside `with` Blocks, Constraint Blocks and Assertions

**Status:** **done 2026-12-05**, S1-S5 (results under "Done" below);
planned the same day, decisions D1-D5 taken as recommended (the user:
"take the recommendations, commit the plan and start all").
Asked for by the user: "start with the completion inside with blocks.
this is not only for a randomize other structures uses with blocks. also
check here if completions inside constraint blocks are supported. also
check for inside assertion code if completions is supported". Same
performance rule as §6.48: each step is measured against a release
build of the commit before it, the same day; a step costing more than
noise (~1 ms or ~3 %) on a request or on UVM `--build-db` is reworked,
else its slow part is stopped and written down here.

**What happens today** (probed 2026-12-05 with a scripted client on
the release build, one completion request per marked position):

| Where | Today |
|---|---|
| `constraint c { ad| }`, `next.|`, `if (...) le|` in a class | works: the class's members (the keyword list is the class-item one: `chandle`, `packed`, ...) |
| `obj.randomize() with { ad| }` | **missing**: no member of `obj`'s class; only local names and statement keywords |
| `obj.randomize() with { next.| }` (a member of `obj`) | **nothing**: `next` is looked up in the local scope |
| `... with { local::lo| }` | **nothing** |
| `obj.randomize() with (addr) { ... }` (restricted form) | as the plain form: missing |
| `obj.randomize() with { obj.ad| }` | works (an ordinary dot) |
| `std::randomize(v) with { lo| }`, `randomize(v) with` | works: the constraint's names are local |
| `` `uvm_do_with(req, { ad| }) `` and user macros like it | **missing** |
| `q.find with (item.| )`, `q.find(x) with (x.| )`, `q.sort(e) with (e.| )` | **nothing**: the iterator is unknown. A bare `item` is offered only when some class is called `item` |
| covergroup `bins b[] = {...} with (ite| )` | **missing** (same) |
| assertions: a module's signals, `s_req`/`p_hs` by name, `cb.` of a clocking block | works |
| a sequence's/property's formal arguments (`sequence s(logic aa)`: `a|`) | **missing**: the walker records no formals, and the `Sequence`/`Property` row has no end, so it isn't a scope |
| a sequence's/property's local variables (`int vv;`) | **missing** (same) |
| `$ro|`, `$pa|`, `$dis|` anywhere | **missing**: completion has no `$` candidates. `sv_system_tasks.h` (137 entries, `$rose`/`$past`/`$cast` included) is used by signature help only |

So constraint blocks work. `with` blocks work only where the names are
local (`std::randomize`).

**What `with` means where** (IEEE 1800-2017):
- **18.7 inline constraints:** `obj.randomize(...) with [ ( ids ) ] {
  constraint_block }`. An unqualified name resolves first in `obj`'s
  class, then in the scope of the call. `local::` skips the first step
  (18.7.1). The restricted form `with (a, b)` sends only the listed
  names to `obj`. A bare `randomize() with` inside a class method
  randomizes `this`: its members are already visible.
- **7.12 array manipulation methods:** `arr.m [( iter )] [with ( expr
  )]` for `find`, `find_index`, `find_first[_index]`, `find_last[_index]`,
  `min`, `max`, `unique[_index]`, `sum`, `product`, `and`, `or`, `xor`,
  `sort`, `rsort`. The iterator is `item` unless named, and its type is
  the array's element type. `item.index[(dim)]` is the element's index.
- **19.5 covergroup bins:** `bins b[] = {...} with ( expr )`. `item` is
  the coverpoint's value: an integral, with no members.
- **`std::randomize(v) with`** (18.12): the names are local. Already
  right.

#### Steps (each ships alone, in this order)

**S1 -- inline constraints: `obj.randomize(...) with { ... }`.**
- *Context.* A backward scan from the cursor finds the innermost
  unmatched `{` or `(` that follows `with` (comments and strings
  skipped). For `{` the scan also skips a restricted list `( ids )`.
  Before `with` comes a call's `)`, matched back to its `(`, then
  `randomize`, then the receiver chain, parsed by the existing
  dot-chain helper. The scan reads the current statement only: it stops
  at the first `;` or `begin`/`end` outside brackets, and at 8 KB, so
  typing pays for one short scan.
- *Bare names.* The receiver's class members (accessible, as for
  `obj.`), ranked first, then what is visible at the cursor, as today.
  Keywords are the constraint ones (S5).
- *Dot.* The chain's head is looked up in the receiver's class first,
  then locally (`next.` -> `obj.next`'s members). `this.` follows D1.
- *`local::`.* The local scope only. The scope completion
  (`scopeCompletionContext`) maps `local` to "what is visible at the
  cursor".
- *Restricted form `with (a, b) { ... }`.* The listed names go to the
  object, everything else is local. Only the listed members are
  offered from the class.
- *Tests.* Unit tests for the context scanner (nesting, comments,
  strings, multi-line, the restricted form, `std::randomize` left
  alone) and for each candidate set. Emacs: `with {` completion offers
  the object's member.

**S2 -- macros that randomize with a constraint argument
(`` `uvm_do_with ``, `` `uvm_do ``'s `CONSTRAINTS`, user macros).**
Inside a macro call's argument, the cursor's argument is traced
through the stored macro bodies (`macros.params`, `macros.body`):
1. The argument is formal `F` of macro `M`. In `M`'s body,
   `G.randomize(...) with F` binds the object to the argument given
   for `G`.
2. A call `` `N(..., F, ...) `` in the body is traced into `N` with
   `F` at its position, following defaults and empty arguments, up to
   depth 8.
UVM's `` `uvm_do_with(SEQ_OR_ITEM, CONSTRAINTS) `` goes to `` `uvm_do(SEQ_OR_ITEM,
get_sequencer(), -1, CONSTRAINTS) `` and then to `SEQ_OR_ITEM.randomize()
with CONSTRAINTS`. With the object found, completion is S1's. The trace
is cached per (macro, argument index) and dropped when the macro table
changes. See D2.

**S3 -- iterators: array methods' `with (...)` and covergroup bins.**
- The same backward scan finds a `(` after `with`, before which comes
  `arr.m[(iter)]`, with `m` one of the methods listed above.
  - The iterator's name is `iter`, or `item`.
  - The iterator's type is the receiver's type minus its outermost
    unpacked dimension (`pkt q[$]` -> `pkt`), as the element-access
    completion of §6.15 already computes.
- Bare names: the iterator (a Variable, its detail the element type)
  plus the visible names.
- Dot on the iterator: the element type's members, plus `index` (a
  built-in method). The receiver resolver learns "iterator `x` here
  has type T": a binding passed in, not a new lookup path.
- Covergroup `bins ... with (`: `item`, with no members. Its detail
  stays empty: coverpoints aren't recorded, so their type isn't known.

**S4 -- assertions: formal arguments and local variables of `sequence`,
`property`, and `let`.**
- *Walker.*
  - A `Sequence`/`Property` row gets its end (`endsequence`/`endproperty`),
    making it a scope, as a function is.
  - Each formal is recorded as a Port. Its detail is the type as
    written (`untyped`, `sequence`, `int`, ...), or `untyped` when
    none is written. That follows D3.
  - Each `assertion_variable_declaration` is recorded as a Variable in
    that scope.
  - A `let` gets the same treatment for its formals.
- *Completion.* Bare-name completion is unchanged: the scope lookup
  finds the new rows. Hover and definition on a formal come with them;
  references and rename follow the rows (D4).
- *Cost.* These are new rows of existing kinds, with no schema change.
  UVM has almost no assertions, so `--build-db` should not move. An RTL
  project with many properties gets a few rows per property. Measured
  on `gen` and checked under the rule.

**S5 -- `$` system tasks and functions; constraint keywords.**
- *`$` names.*
  - A word starting with `$` completes from `sv_system_tasks.h`. The
    detail is the argument list and the documentation is the table's
    text.
  - Nothing else is offered after a `$`, and these names are not offered
    when the word doesn't start with `$`.
  - Plain `$` is not a trigger character (it would open a list on every
    `$`); clients complete once a letter follows.
  - See D5.
- *Constraint keywords.* Inside a `constraint` block and an inline
  constraint, the keywords are `dist`, `inside`, `solve`, `before`,
  `soft`, `foreach`, `if`, `else`, `unique`, `implies`, `disable soft`
  and the type casts, instead of the class-item list (`chandle`,
  `packed`, ...). The walker records no constraint blocks (no kind,
  no range), so the context comes from S1's backward scan: the
  innermost unmatched `{` follows `constraint <name>` (or an inline
  constraint's `with`). No new rows.

#### Decisions (taken 2026-12-05: the recommendations)

- **D1 -- `this.` inside an inline constraint.**
  *Recommendation:* the object being randomized. 18.7.1's `local::this`
  exists to name the caller's object, so plain `this` names the
  object.
- **D2 -- macro arguments (S2).**
  - *Recommendation:* the generic trace through stored macro bodies. It
    covers UVM 1.2 and 2020 and user wrappers alike.
  - *Alternative:* a fixed table of UVM macro names and argument
    positions. It is simpler but misses user macros and other UVM
    versions.
- **D3 -- the kind of a sequence/property formal.**
  - *Recommendation:* `Port`, as a function's. Signature help for
    `s_req(` then gets the arguments without new code, and hover shows
    `aa: logic`.
  - *Alternative:* a new kind. It needs a schema and kind-table change
    for nothing a user sees.
- **D4 -- references/rename for the new formals.**
  - *Recommendation:* yes, they come for free from the rows. They get a
    unit case each and no extra Emacs test beyond completion's.
- **D5 -- which `$` names, where.**
  - *Recommendation:* the whole table everywhere. Sampled-value
    functions (`$rose`, `$past`) are legal in procedural code too.
  - *Alternative:* filter by context (assertion-only functions inside
    assertions). The filter would be wrong about as often as right.

#### Verification (each step)

- Unit tests per step, as listed above. One Emacs test file,
  `test_69_with_completion.sh`, gets a case per step: an inline
  constraint member, `uvm_do_with` in a fixture with its own copy of a
  `do_with`-style macro chain, an iterator's `.`, a sequence formal, and
  `$ro`. The full unit and Emacs suites run after every step.
- The scripted probe of 2026-12-05 (one position per row of the table
  above) is rerun after each step, and its output goes into "Done".
- Once after the last step, per the batch rule: the UVM corpus, `make
  test-integration-uvm`, and UVM `--build-db` (symbols and time against
  the step before). The corpus gains a completion case in a UVM sequence
  body: `` `uvm_do_with(req, { ... }) `` with a `uvm_sequence_item`
  subclass.
- `make perf-check` (small, uvm, `uvm_src`, `gen`) against the commit
  before, after S1, S3, S4 and S5. Typing completion is the number to
  watch: every bare completion now runs the backward scan.

#### Done (2026-12-05)

All five steps; nothing stopped. Unit tests 1403/1403 (new
`tests/unit/lsp/test_completion_with.cpp`, 10 cases), Emacs 382/382 (new
`test_69_with_completion.sh`, 5 cases, fixture `with_completion.sv`),
`make test-integration-uvm` 15/15, UVM corpus 38/38 cases (a new
`` `uvm_do(reg_seq,,, { r| }) `` case in `test_completion_uvm.cpp`).

- **The scanner** (`src/lsp/block_context.{h,cpp}`): `blockContextAt`
  reads back from the cursor over at most 8 KB, comments and strings
  blanked, and stops at `begin`, `end`, `function`, ... outside brackets.
  It returns the innermost unmatched `{`/`(` that is an inline constraint
  (`with {` or `with (ids) {` after `randomize(...)`), a `constraint c {`,
  an array method's or a bin's `with (`, or a macro call's argument.
  17.8 µs per call on `uvm_component.svh`.
- **S1.**
  - Bare names: the object's accessible members (restricted to the
    `with (ids)` list when there is one) ranked first, then the visible
    names.
  - A dot's head is tried in the object first: `next.` is `obj.next.`,
    and `this.` is the object (D1).
  - `local::` is the bare list without the object and without keywords,
    in the scope completion as well as in a dot head.
  - `std::randomize(...) with` stays local.
- **S2.** `randomizedArgument` traces stored macro bodies
  (`macros.params`/`body`, from `findMacros`):
  `G.randomize(...) with F`, and calls ``` `N(..., F, ...) ``` up to depth
  8. UVM's `` `uvm_do `` then reaches `` `uvm_rand_send ``. There is no
  cache: the trace runs only inside a macro call's argument.
- **S3.**
  - An array method's iterator (`item`, or the name in `find(x)`) is
    offered with the element type as its detail.
  - Its `.` resolves as the array indexed once more, plus `index`. An
    `int` array's iterator offers `index` only.
  - A bin's `with (` offers `item`.
- **S4.**
  - `Sequence`/`Property`/`Let` rows get their end and are scopes; the
    walker's `enterAssertionScope` does this. `scopeAtPosition` and
    `scopeSpansOf` list the three kinds, and `scopeKindAtPosition` does
    not, so keywords stay the module's.
  - Formals are Ports. Their detail is the type as written, `untyped`
    when none is, and `local input int` for a local formal. Locals are
    Signals.
  - Hover, definition and references follow from the rows.
  - Signature help accepts Sequence/Property/Let callees
    (`hasSignature`). This was not free as D3 expected: it was a
    Function/Task check in two places.
  - There is no schema change.
- **S5.**
  - A `$` word completes from `SYSTEM_TASKS`, with the detail
    `name(params)` and the table's doc, plus `$root` and `$unit`.
  - Constraint blocks and inline constraints get `dist`, `inside`,
    `solve`, `before`, `soft`, `foreach`, `if`, `else`, `unique`,
    `disable`, `local`, `this`, `null`, `const`, `signed` and
    `unsigned`, instead of the scope's keywords.

**The probe of 2026-12-05, after:** every "missing" row of the table
above now completes:
- `addr` in `with {` and in `` `do_with(req, { ad `` -- `next.`,
  `local::lo` and `with (addr)` too;
- `item.`, `x.` and `e.` give the element's members plus `index`;
- `aa`, `nn`, `vv`, `sig_a` and `lim` inside their sequence or property;
- `$ro`, `$pa` and `$dis` give `$rose`, `$past` and `$display`.

(The probe's `##[1:/*P2*/n]` failed to parse because `:/` is the `dist`
weight operator; that was the test file, not svlsp.)

**Performance (release, same day, against a release build of de5891c).**
- small, uvm, `uvm_src`, gen: `perf-check` reports "no regression".
- Alternating runs:
  - gen edit -> diagnostics: base 128.6/129.4/137.2 ms, new
    118.6/120.3/122.6 ms.
  - uvm typing: 22.3/25.0/25.2 ms vs. 25.4/26.0/26.4 ms. The scan is
    18 µs, so this is noise.
  - `uvm_src` typing: 21.1/21.2/21.8 ms vs. 19.9/20.6/21.1 ms.
- UVM `--build-db`: base 5.21/5.26 s, new 4.91/5.00 s, with 18736
  symbols and 0 diagnostics both.

**Reworked under the rule (S4).** A generated module with 1000
sequences, 1000 properties and 1000 asserts went from 3.4 s to **16 s**
under `--build-db`. The cause was the missing-argument check: each of
the 2000 `s<i>(...)`/`p<i>(...)` calls ran a `scopeAtPosition` query,
which now scans 2000 more scope rows in the file. Two changes:
1. `resolveSymbolsAt` caches each file's scopes (`cacheScopes`) when
   it resolves more than one position: 16 -> 6.7 s.
2. `resolveCallees` skips a call whose name no Function/Task has
   anywhere (one `findSymbolsByName` per distinct name). Such a call
   could never resolve to a callee, so the diagnostics are the same:
   0 on both builds.

The file now takes **0.5 s**, against 3.4 s on the baseline. The skip
also made gen's edit and UVM's `--build-db` faster, as above.

---

### 6.50 Lint Rules: Project-Defined Warnings, Severity Overrides and Suppression

**Status:** **done 2026-12-06**, S1-S6 (see "Done" at the end of this
section). Planned 2026-12-05; decisions D1-D6 taken the same day (the
user took the recommendations, with: "all the linting does not need to be
checked while parsing as it is a diagnostic and not something that needs
to be in the DB for any of the other LSP functions. This can be done async
after the update to the DB"). Asked for by the user ("plan §6.7 lint
rules"). Replaces §6.7's 2026-08 outline.
Same performance rule as §6.48 and §6.49: each step is measured against a
release build of the commit before it, the same day. A step costing more
than noise (~1 ms or ~3 %) on a request, on edit -> diagnostics or on
UVM `--build-db` **with no rules configured** is reworked, or its slow
part is stopped. With rules, each step has its own budget (below).

**What a user gets.** A team writes its checks in a JSON file next to the
project config and sees them as diagnostics while typing, with no rebuild.
Examples:
- "classes are `snake_case` and end in `_c`";
- "no `$display` inside a class, use `` `uvm_info ``";
- "active-low ports end in `_n`";
- "don't call `set_config_int`";
- "no `disable fork`";
- "don't name `uvm_*_imp` classes outside `env/`".

They can also turn a built-in check down or off ("the declared-type check
is info in `legacy/`"). And they can silence one line with a comment
(`// svlsp-disable-next-line no-display`). `svlsp --lint` runs the same
checks in CI.

**What exists today** (read 2026-12-05):
- `diagnostics` has `severity` (v16), `end_col` (v19), and `source` and
  `subject` (v12). Each producer replaces only its own rows: the sources
  are 'compile', 'library', 'reference', 'call' and 'import'.
  `ParseError` carries `severity` and `endColumn`. §6.7's migration and
  severity mapping are done.
- The project config (`.svlsp.json`, `svlsp.json`) is watched, and a
  change refreshes the project (§6.34). Only files whose inputs changed
  recompile.
- What a file declares is in `symbols` (name, kind, scope, detail, line,
  column, end). A unit's calls, type references and imports are stored in
  `unit_checks` and re-run without parsing (`recheckUnits`, §6.34 D3,
  §6.48). The scope at a line comes from `scopeSpansOf`.
- No regex library is linked. System task calls (`$display`) aren't
  `CallRecord`s.
- `--build-db` loads a project without an editor (`LibraryDbBuilder`).

**Lint runs after the commit, not in it** (the user's point, checked
2026-12-05; true with five caveats, which the design handles):
- Nothing but publishing and `--lint` reads lint rows. So lint is not on
  the edit's path, and parse errors and the built-in checks publish as
  fast as today.
- A commit queues a **`Lint` job** for each of its files on the
  `CompileQueue`. That is a new job kind at a new lowest rank,
  `kLint = 7`, after everything else. One worker thread runs the queue,
  so:
  - every compile for typing runs before lint;
  - a queued lint job for a file merges with the next one;
  - lint never writes at the same time as a commit.
- The job:
  1. under the data mutex, reads the file's rows, stored records and
     the commit generation;
  2. without the mutex, evaluates the rules;
  3. under the mutex again, writes its rows if the file's generation is
     unchanged, else drops the result (the file changed meanwhile, and
     its own lint job is queued);
  4. publishes the file again, all sources merged. The client replaces
     a file's diagnostics on each publish, so lint warnings arrive as a
     second publish just after the first.
- Caveats:
  - The write still holds the write lock briefly: a small DELETE and
    INSERT per file. Requests are unaffected, because they read through
    the WAL reader connection.
  - A compile arriving while a lint job runs waits for it. Hence the
    per-file time limit on text rules (S2) and the job-length budget
    below.
  - Lint uses CPU the next parse could use.
  - `--build-db` and `--lint` have no editor, so they lint inline
    after the load.
- So "edit -> diagnostics" isn't a lint budget. lsp_perf gains a "edit
  -> lint diagnostics" measurement (the second publish), and lint has
  its own budgets: below 5 ms per lint job on gen with the sample rules,
  and 50 ms at most for any file (S2's limit).

**The design in one paragraph.**
- A lint job runs after a file's rows are committed. It reads only what
  is stored (the file's symbol rows, its unit's stored calls and type
  references) plus the file's text, never the parse tree. A changed rule
  file therefore re-lints the project from the database with no
  recompile.
- Results are stored as `source = 'lint'` rows, with `subject` = the rule
  id and the rule's severity.
- A file is re-linted only when its text or the rule set changed. The key
  is (file hash, rules hash), kept in a new table (D6).
- Overrides and suppression comments are applied when diagnostics are
  published, to every source, built-in ones included.

**The rules file** (D1): `.svlsp-lint.json`
```json
{
  "rules": [
    { "id": "class-name", "match": "declaration", "kind": "Class",
      "name": "^(?![a-z][a-z0-9_]*_c$)", "severity": "warning",
      "message": "class '{name}' should be snake_case and end in _c" },
    { "id": "no-display", "match": "text", "pattern": "\\$display\\b",
      "within": ["Class"], "severity": "warning",
      "message": "use `uvm_info, not $display, in a class" },
    { "id": "active-low", "match": "declaration", "kind": "Port",
      "name": "(rst|reset)(?!_n$)", "severity": "info",
      "message": "active-low port '{name}' should end in _n" },
    { "id": "no-set-config", "match": "call", "name": "^set_config_(int|string|object)$",
      "severity": "warning", "message": "{name} is deprecated: use uvm_config_db" },
    { "id": "internal-imp", "match": "type", "name": "^uvm_.*_imp$",
      "excludeFiles": ["env/**"], "severity": "info",
      "message": "'{name}' is meant for env/ only" }
  ],
  "overrides": [
    { "source": "reference", "files": ["legacy/**"], "severity": "info" },
    { "source": "call", "message": "missing argument 'phase'", "severity": "off" }
  ]
}
```

What each rule has:
- **`id`** (required, unique), **`severity`** (`error`, `warning`,
  `info` or `hint`) and **`message`**. The message may use `{name}`,
  `{kind}`, `{type}`, `{scope}`, `{match}` and `{1}`...`{9}` (capture
  groups).
- **`files` / `excludeFiles`:** globs relative to the config's
  directory. By default, files under that directory (D3).
- **`within`:** the kinds of the innermost enclosing scope (Module,
  Interface, Program, Package, Class, Function, Task, Sequence,
  Property).
- **`enabled`:** false switches a rule off.
- **`match`:** one of
  - `declaration`: a symbol row. Filters: `kind`, `name`, `type` (the
    row's detail) and `scope`, each a regex, all of which must match.
  - `text`: a regex over each source line. `in` is `code` (comments and
    strings blanked; the default), `comments`, or `any`.
  - `call`: a stored call. `name` is matched against the callee and
    `qualifier` against its `C::`/`pkg::`.
  - `type`: a stored type reference. `name` and `qualifier` as for
    `call`.

Regexes are ECMAScript (`std::regex`, D2) and are compiled once per
rules load. A rule that doesn't load (a bad regex, a missing field, an
unknown value) is skipped. One Error on the rules file at the rule's line
says why (source 'lint-config'); the other rules still run.

#### Steps (each ships alone, in this order)

**S1 -- rules file, loader and `declaration` rules.**
- *Loading.*
  - `src/lint/lint_rules.{h,cpp}`: parse with `lsp::json`, validate,
    and compute the rules hash.
  - Found next to the active project config (D1), and watched with it
    (one more glob in the watch registration). A change to it re-lints
    the projects that use it.
- *Evaluation.* `src/lint/lint_engine.{h,cpp}`: `lintFile(rules,
  file's rows, text, scope spans) -> vector<ParseError>`, a pure
  function. Declaration rules read the file's `symbols` rows.
- *Hook.* After each commit, the server queues a `Lint` job (rank
  `kLint`) for each of the unit's files whose (hash, rules hash) changed.
  The job reads, evaluates, writes and republishes as described above,
  checking the generation before it writes. A rules change queues a job
  for every project file.
- *Schema v27* (D6): `lint_files(file_id, rules_hash)`.
- *Off by default.* With no rules file, the pass is skipped: one null
  check.
- *Budget:* no rules: within noise. With the 5-rule sample above:
  gen edit -> diagnostics +1 ms at most; UVM `--build-db` +3 % at most.
- *Tests.*
  - Unit: the loader (valid, every malformed case, duplicate ids, the
    hash), and each declaration filter and placeholder.
  - Emacs: a rule flags one of two classes, and editing the rules file
    on disk adds a second warning without a restart.

**S2 -- `text` rules.**
- *Matching.* Regex per line over the blanked text (`in`), with
  `within` from `scopeSpansOf`.
- *Prefilter.* A literal the pattern requires (its longest run of
  plain characters, when there is one; else none) is searched with
  `std::string::find` before the regex runs on a line.
- *Guards.* Lines over 4 KB are skipped (libstdc++'s `std::regex`
  recurses per character). A file's text rules stop after 50 ms, with
  one Information on line 1 saying so.
- *Budget:* the sample's `no-display` rule on gen: +1 ms per edit at
  most; `uvm_src` with UVM as project files: +5 % `--build-db` at
  most. Otherwise the slow part (the regex, or text rules altogether)
  is reworked or stopped per the rule, and RE2 is reconsidered (D2).

**S3 -- `call` and `type` rules.** They read the unit's stored calls and
type references (`unit_checks`), grouped by file, so they need no new
records. A type reference is stored only where the declared-type check
runs (`checkTypes`). Elsewhere these rules see nothing, and that is
documented. A rules change re-lints them from the database, as S1 does.

**S4 -- overrides and suppression comments.** Applied when diagnostics
are built for publishing (`toDiagnostics`, `storedDiagnostics`,
`collectIncludedDiagnostics`), to every source (D4).
- *Overrides* match on `source`, `rule` (a lint id), `message` (a regex)
  and `files`, and set `severity` or `off`. The last match wins. The
  source names are documented: `syntax` (parse and preprocessor errors,
  today 'compile'), `call`, `reference`, `import`, `library`, `lint`.
- *Comments.*
  - `// svlsp-disable-line <ids>`;
  - `// svlsp-disable-next-line <ids>`;
  - `// svlsp-disable <ids>` ... `// svlsp-enable <ids>` (a region to
    the end of the file if not closed).
  - `<ids>` are rule ids or source names, or empty for all.
  - Found by a `find("svlsp-")` over the file's text, only for files that
    have diagnostics.
- *Unchanged.* The database keeps the unmodified rows: `v_diagnostics`
  shows what the checks found, and `docs/db-schema.md` says so.

**S5 -- `svlsp --lint <config>` for CI** (D5).
- It loads the project as `--build-db` does, in memory or into
  `--output`, applies S4, and prints every diagnostic of the project's
  files: `file:line:col: severity: message [id]`, sorted.
- It exits 1 when any diagnostic is at or above `--fail-on` (default
  `error`), else 0.

**S6 -- documentation.** A usage.md section "Lint rules", with the format,
each `match`, overrides, comments, `--lint`, and a sample file of UVM
rules. `docs/db-schema.md`: source 'lint' and `subject` = the rule id.

#### Decisions (taken 2026-12-05: the recommendations)

- **D1 -- where the rules live.**
  - *Recommendation:* `.svlsp-lint.json` in the project config's
    directory, or the path in an optional `"lintRules"` key of
    `.svlsp.json`.
  - It works for `.svlsp.f` projects too, which can't hold JSON, and a
    team can share one file across projects. It is watched with the
    config.
  - *Alternative:* a `"lint"` section inside `.svlsp.json` only, which
    leaves `.f` projects out.
- **D2 -- the regex engine.**
  - *Recommendation:* `std::regex` (ECMAScript, so lookahead works but
    lookbehind doesn't). It adds no dependency. It is slow and recursive
    on long input, hence S2's prefilter, line cap and time budget.
  - *Alternative:* vendoring RE2: linear time and fast, but a new
    third-party library and longer builds. Taken only if S2 misses its
    budget.
- **D3 -- which files are linted.**
  - *Recommendation:* by default, the project's files under the
    config's directory. Files reached through include directories
    elsewhere (a UVM checkout) and attached library databases are not
    linted. A rule's `files` can still name them.
  - *Alternative:* every compiled file, which would flag UVM's own
    code in a project that compiles it.
- **D4 -- where overrides and suppression apply.**
  - *Recommendation:* at publish. One place for every source, and a
    rules change needs no rewrite of stored rows. The database keeps
    what the checks found.
  - *Alternative:* when rows are stored. That has as many places as
    there are producers (commit, re-checks, the library resolver), and
    each would need the rules.
- **D5 -- `--lint` in this plan.**
  - *Recommendation:* yes (S5). It is the same machinery, and it is what
    makes the rules a team's rather than one editor's.
  - *Alternative:* later, as its own section.
- **D6 -- remembering what was linted.**
  - *Recommendation:* schema v27 `lint_files(file_id, rules_hash)`. A
    server restart or a branch switch then re-lints only files whose
    text or rules changed.
  - *Alternative:* in memory only. Each start re-lints every file: cheap
    for declaration rules, not for text rules on a large project.

#### Verification (each step)

- Unit tests per step as listed. One Emacs file,
  `test_70_lint_rules.sh`, gets a case per step:
  - a declaration warning, then a rules edit picked up live;
  - a text rule with `within`;
  - a call rule;
  - an override that silences a built-in warning, and a
    `svlsp-disable-next-line`;
  - `--lint`'s output and exit code, run from the shell.

  The full unit and Emacs suites run after every step.
- Once after the last step, per the batch rule: the UVM corpus, `make
  test-integration-uvm`, and UVM `--build-db` with no rules (symbols,
  time, 0 'lint' rows) and with the sample rules (time, rows).
- `make perf-check` (small, uvm, `uvm_src`, gen) against the commit
  before, after S1, S2 and S4, with no rules (the noise rule). gen and
  `uvm_src` are also run with the sample rules file (the step budgets).

#### Done (2026-12-06)

All six steps shipped together, measured as one change.

**What was built.**
- `src/lint/`, a new library `svlsp_lint`:
  - `lint_rules`: the loader, validation, globs and `requiredLiteral`
    (the S2 prefilter);
  - `lint_engine`: `lintFile`, a pure function over rows, refs and text;
  - `lint_runner`: prepare, evaluate and store, plus `lintUnits` for
    `--build-db`;
  - `lint_filter`: overrides and suppression comments.
- `src/lsp/lint_report` and `svlsp --lint <config> [--output db]
  [--fail-on error|warning|info|hint|none]`, which exits 0, 1 or 2.
- Server:
  - a `Lint` job kind at rank `kLint = 7`, queued per unit after each
    real commit (forced) and for every project unit at each load's end
    (skipped when (text hash, rules hash) is unchanged);
  - the rules are reread in `finishProject`, so a rules-file change goes
    through the existing refresh, and `**/*lint*.json` is watched;
  - rule problems are published on the rules file;
  - the job publishes with the document version it read;
  - a commit's own publish comes from the stored rows when a rules file
    or an `svlsp-` comment is involved, so the previous lint rows stay
    shown until the new ones replace them (no blinking).
- Schema v27: `lint_files`. `v_diagnostics` gains `rule`, the lint rule
  id, and severity 4 (hint) is documented. `DiagnosticRow` carries
  `subject`.
- Config: `"lintRules"` in `.svlsp.json`.
- `--build-db` lints inline. Rule problems are printed as warnings, and
  no rules clears the lint rows.
- `tools/lsp_perf.py --lint-rules FILE` adds an "edit -> lint
  diagnostics (2nd publish)" row, and lint jobs log a `[request] lint`
  line with their files and text-rule time.

**As planned, with these details.**
- `within` uses each scope row's line span. A declaration's `within` is
  the kind of its own `scope`.
- `type` rules see type references only where the declared-type check
  runs (documented).
- A file whose text differs from what was committed (an edit not yet
  compiled) is skipped by the lint job: its compile lints it again.
- An overrides-only rules file runs no lint jobs but still filters.
- A rules change republishes the project's published files.
- In suppression comments, `--` ends the id list, so a reason can follow.

**The begin/end stress rule (asked for by the user: "add a testcase for
linting all if and loops use begin end").** A `text` rule that flags any
`if (`, `for`/`foreach`/`while`/`repeat (`, `forever` and `else` whose
line does not end in `begin` (optionally `: label`) or a constraint's
`{`. An `else if` belongs to its `if`, and an assertion's `else $error`
is left alone. Its alternation defeats the literal prefilter, so every
line goes through `std::regex`: the worst realistic case.
- Unit test `[begin-end]`: it flags exactly lines 7, 9, 10, 16 and 24 of
  its fixture.
- Emacs: S1/S2 adds it live.
- Measured below over all 166 UVM files.

**Tests.**
- Unit: 12 cases in `tests/unit/lint/test_lint_rules.cpp`, plus the v27
  migration. 1415/1415 in all.
- Emacs: `test_70_lint_rules.sh`, 8 cases: declaration, a live rules
  edit with begin/end, a bad rule on the rules file, a call rule, a typed
  edit, `svlsp-disable-next-line`, a live override, and `--lint`'s output
  and exit code. 390/390 in all.
- UVM corpus 38/38, `make test-integration-uvm` 15/15.

**Performance (release, against a release build of 3536c16, same day).**
- No rules, `lsp_perf` small, uvm, `uvm_src`, gen, two alternating
  rounds: requests, typing and edit -> diagnostics are within noise.
  - gen's during-load rows read +21 ms in both rounds, so open -> first
    diagnostics was resampled: 6 alternating rounds give medians of
    345.6 ms (base) and 348.7 ms (new). That is noise.
  - `uvm_src` during-load rows were 80-110 ms faster.
- UVM `--build-db`, 3 rounds (18736 symbols in every build):

  | | round 1 | round 2 | round 3 |
  |---|---|---|---|
  | base, no rules | 4.32 s | 4.80 s | 4.90 s |
  | new, no rules | 4.27 s | 4.93 s | 4.88 s |
  | new, the 5 sample rules over UVM (387 findings) | 4.38 s | 5.00 s | 4.99 s |
  | new, begin/end over UVM (1156 findings) | 4.47 s | 5.09 s | 5.10 s |

  The sample rules cost +1.5-2.6 % and begin/end +3.2-4.4 % (≈0.2 s
  for 166 files). Both are within the +5 % text budget.
- gen with the rules, 10 edits:
  - edit -> diagnostics: 399.0 ms with the sample rules, 404.1 ms with
    begin/end;
  - edit -> lint diagnostics: 399.7 and 404.7 ms, so the lint publish
    follows 0.6 ms later;
  - lint jobs (134 per run): median 0.23 ms with the sample rules and
    0.26 ms with begin/end. The edited file's job takes 0.65-2.0 ms,
    and text rules ≤0.5 ms per unit.
  - One job took 18 ms, of which 0.46 ms was rule evaluation: the rest
    is waiting for the data mutex behind a request, not lint work.

#### Later: a separate whole-tree linter (decided 2026-12-06, not planned)

Lint that depends on the code's structure is left to a separate linter
that sees the whole parse tree, not added to svlsp's walker.

**The question.** The parser knows where every `if`, `else` and loop
body starts. Could svlsp use that for rules the text rule can't
express, such as `begin` on the next line, or conditions that span
several lines?

**Measured 2026-12-06** on the preprocessed UVM
(`build/grammar_profile/uvm.pp.sv`, 86k lines, a scratch harness on
`libsv_parser.a`, release, warm):
- lex 230 ms, parse 235 ms (1.7 s cold);
- a walk with no hooks takes 76-86 ms. Hooks that record every `if`,
  `else` and loop body add 6-9 ms: 5118 statements, ~80 KB.
- The tree finds 200 bodies without `begin`, on 87 lines. The begin/end
  text rule hits 1451 lines, which include all 87. The other 1364 are
  mostly UVM's style of `begin` on the next line, which the text rule
  can't see.
- 72 of the 87 lines are macro expansions. A tree rule must skip them,
  or report once at the macro's use.

**Why not in svlsp.** A fixed rule would be cheap (~200 lines, ~1 % of
the walk). But the rules people want depend on context:
- begin/end only in constraints;
- a rule that applies only in a class;
- every function outside a class must say `automatic` or `static`. The
  walker doesn't record a method's lifetime today.

Each such rule would need a new hook in the walker, sent back from the
parse worker and stored. The tree never reaches the server: the parse
runs in the worker process (§6.33 C1). That grows with every rule, so
rules that need the tree belong in a linter that can query it directly.

**Shape, when it is planned** (after §6.47's parser split):
- a separate tool on `svfront`. It parses on its own: ~470 ms per run
  on UVM warm, 2 s cold.
- It reads the same `.svlsp-lint.json`, honours the same overrides and
  suppression comments, and prints the same
  `file:line:col: severity: message [rule-id]` output.
- It is mainly for CI. Its findings may later be shown in the editor as
  their own diagnostic source.
- Running it in the parse worker was considered and rejected. Rules
  sent with every parse would put lint back on the compile path, and a
  rules change would mean a re-parse.

### LSP Coverage Review (2026-12-06): the Requests svlsp Doesn't Answer

Asked for by the user: "plan each of the missing lsp features", after a
review of what svlsp answers, what the LSP library generates, and what the
user's lsp-mode (2026-05-12) and lsp-treemacs (2026-11-10) use.

**What exists.** svlsp answers 8 requests (completion with resolve,
hover, definition, references, rename, signature help, document and
workspace symbols), plus `executeCommand` (`server.cpp:1042-1310`,
capabilities in `server_state.cpp:48-70`). `third_party/lsp-framework`
generates every LSP 3.17 request (`build/*/third_party/lsp-framework/
generated/lsp/messages.h`), and takes a hand-written handler for any other
method name (`MessageHandler::add(method, GenericMessageCallback)`,
`lsp/messagehandler.h:60`).

**Times today** (lsp_perf, release, 2026-12-06): a reference search takes
0.8 ms (small), 1.9 ms (uvm, a local member), 31 ms (gen, a class used
across units) and 246-310 ms (a UVM library method, the whole library
read). Hover and definition take 0.4-4.7 ms.

| § | Feature (LSP request) | Emacs | Data it needs | Size |
|---|---|---|---|---|
| 6.51 | Highlight uses in the file (`documentHighlight`) | built in, on by default | the references search, one file | small |
| 6.52 | Go to implementation (`implementation`) | `lsp-find-implementation` | `extends`, prototypes, overrides | medium |
| 6.53 | Class hierarchy (`prepareTypeHierarchy` + supertypes/subtypes; lsp-treemacs's older `textDocument/typeHierarchy`) | `lsp-treemacs-type-hierarchy` | as §6.52 | medium |
| 6.54 | Call hierarchy (`prepareCallHierarchy`, incoming/outgoing calls) | `lsp-treemacs-call-hierarchy` | the references search; scope spans | medium |
| 6.55 | Quick fixes (`codeAction`) | `lsp-execute-code-action` | diagnostics with source and code | medium |
| 6.56 | Argument names inline (`inlayHint`) | `lsp-inlay-hints-mode` (off by default) | signature help's call parsing | medium |
| 6.57 | Folding (`foldingRange`) | needs lsp-origami | a block scanner over the text | small-medium |
| 6.58 | Expand selection (`selectionRange`) | `lsp-extend-selection` | §6.57's scanner | small |
| 6.59 | Go to type (`typeDefinition`), declaration (`declaration`) | `lsp-find-type-definition`, `lsp-find-declaration` | declared types | small |
| 6.60 | `` `include `` file names clickable (`documentLink`) | built in (`lsp-enable-links`) | `include_sites` | small |
| 6.61 | Rename checks first (`prepareRename`) | built in | resolution only | small |
| 6.62 | End labels edited with their names (`linkedEditingRange`) | `lsp-iedit-linked-ranges`, needs iedit | §6.57's scanner | small |
| 6.63 | Meaning-based highlighting (`semanticTokens`) | `lsp-semantic-tokens-enable` (off by default) | a resolution of every identifier | large |
| 6.64 | Counts above declarations (`codeLens`) | `lsp-lens-mode`, **on by default** | §6.52 | small-medium |
| 6.65 | Formatting through an external formatter (`formatting`, `rangeFormatting`) | `lsp-format-buffer`, `lsp-format-region` | a configured command | small-medium |
| 6.66 | `` `include `` paths follow a renamed file (`workspace/willRenameFiles`) | built in (advises `rename-file`) | `include_sites` | small |

**Not planned:** pull diagnostics (`textDocument/diagnostic`; pushed
diagnostics already work), `onTypeFormatting` (lsp-mode would call it
on every typed character), document colors, inline values (a debugger's),
monikers, notebooks, `workspaceSymbol/resolve` (symbols already carry
their locations), and `willCreateFiles`/`willDeleteFiles`.

**Recommended order:** 6.51, 6.52,
6.53, 6.54, 6.59, 6.61, 6.60, 6.55, 6.56, 6.57, 6.58, 6.66, 6.65,
6.64, 6.63, 6.62.

**For every section:** each step has a unit test and an Emacs test
(`tests/integration/test_7x_*.sh`). The same performance rule as §6.48:
measured against a release build of the commit before it, the same day.
A step costing more than noise (~1 ms or ~3 %) on an existing request,
on edit -> diagnostics or on UVM `--build-db` is reworked. Each new
request gets `lsp_perf` rows on small, uvm and gen, judged on the tier
named in its section (`tests/perf/budgets.json`: keystroke 200 ms,
point 400 ms, navigation 1000 ms).

### 6.51 Document Highlight: Every Use of the Symbol in This File

**Status:** done 2026-12-06. S1 and S2 as planned (`findOccurrences`
gains `onlyCurrentFile`; `src/lsp/document_highlight.{h,cpp}`), D1 and D2
as recommended. Tests: 6 unit cases (`test_document_highlight.cpp`),
`test_71_document_highlight.sh` (3 Emacs cases). lsp_perf, release, p90:
small 0.9 ms, uvm 1.9 ms (local member) / 10.0 ms (a library method,
whose references take ~300 ms), gen 0.6 ms (references there: 31 ms).

**What a user gets.** With the cursor on a name, its uses in the file are
highlighted, and its declaration differently. lsp-mode asks for this
after every cursor stop (`lsp-enable-symbol-highlighting`, on by
default, after `lsp-idle-delay`, 0.5 s), so it must be cheap.

**What exists.**
- `ReferencesProvider::findOccurrences` (`references.cpp:95`) does a
  whole-word search over every searched file, resolves each hit
  (`resolveSymbolsAt`), and keeps the hits in the cursor's override
  family. Macros go through `findMacroOccurrences`. An unresolved cursor
  returns nullopt (fail closed).
- Every occurrence already knows whether it is a declaration.

**Steps.**
- **S1: one file.** `findOccurrences` gains a path filter (only the
  requesting file), so it reads one text and resolves only its hits.
  `DocumentHighlightProvider` turns occurrences into highlights: `Write`
  for a declaration, `Text` for the rest.
- **S2: the request.** `documentHighlightProvider`, and a handler shaped
  like references' (`answer<>`, the open document's text).

**Decisions.**
- **D1: kinds.** Declarations `Write`, everything else `Text`
  (recommended). Telling assignments (`Write`) from reads (`Read`) needs
  statement knowledge the DB doesn't have (§6.50 "Later").
- **D2: an unresolved name** (a keyword, a number, an unknown name)
  gets no highlights (recommended, as references), not a lexical guess.

**Tests.** Unit: two functions with a same-named local (only one is
highlighted); a class member used bare and through `this.`; a method and
its override in the same file; a macro; a keyword (null). Emacs: the
highlights lsp-mode gets for a local and a member.

**Performance.** Tier point (it runs on every cursor stop). The search is
one file: expected ≤5 ms on gen for a class used across units (references
there: 31 ms). Rows: small, uvm, gen.

### 6.52 Go to Implementation: Method Bodies and Subclasses

**Status:** done 2026-12-06. S1-S3 with D1 (S3 now): schema **v28**
`symbols.implements` (and `v_classes.implements`), recorded for a class's
`implements` and an interface class's `extends` after the first.
`classSupertypes`, `directSubclasses`, `allSubclasses`
(`symbol_resolution.h`); `SymbolDatabase::classesNamingSupertype` /
`classesWithSupertypes` / `supertypeNamesOf`; `src/lsp/implementation.{h,cpp}`.
Changed from the plan: a method goes from *its own* class down (the
resolved row's class), not from its family root's class -- on an
override that is the override and what overrides it; a call through a
base handle resolves to the base method and gets every body. A written
supertype name is resolved only when the name is ambiguous (more than one
Class of it, or a typedef / type parameter of it). D2: no index;
`allSubclasses` reads the Class rows with a supertype once per request
(a first version scanned once per class visited: gen `super.build_phase`
331 ms). Tests: 9 unit cases (`test_implementation.cpp`, the listener
and the parse worker round trip, the v28 migration),
`test_72_implementation.sh` (3 Emacs cases). lsp_perf, release, p90: uvm
`uvm_component` (28 subclasses) 5.6 ms, `super.build_phase` 7.6 ms; gen
`uvm_env` 7.3 ms, `super.build_phase` (141 bodies) 15.2 ms.

**What a user gets.** `lsp-find-implementation`:
- on a method (its name, its prototype, or a call): the bodies that can
  run, namely the out-of-class body of an `extern` prototype and every
  override in a subclass, transitively. A `pure virtual` method has only
  the overrides.
- on a class: every class that extends it, transitively.
- on an interface class or its methods (S3): the classes that implement
  it and their bodies.

**What exists.**
- A Class row's `detail` is its base class as written, without
  parameters (`v_classes.base`). `Resolver::baseClassChain`
  (`symbol_resolution.cpp:706`) walks up; nothing walks down.
- `overrideFamilyRoot` (`symbol_resolution.h:188`) finds a method's
  topmost declaration.
- A Function/Task row with `end_line` 0 is a prototype (extern, pure
  virtual, interface class); one with a span is a body. Resolution picks
  the prototype for an extern method (`symbol_resolution.cpp:406`), so
  definition goes to it today.
- `implements` isn't recorded (the walker has no rule for it).
- There is no index on `symbols.detail`.

**Steps.**
- **S1: subclasses.** `subclassesOf(classRow)`: Class rows whose base
  (`detail`, its last `::` segment) is the class's name, kept only when
  their base resolves to that same row (two same-named classes in two
  packages), then repeated down with a visited set. Attached library DBs
  are included. A project class extending `uvm_component` is found from
  the library's class.
- **S2: the request.** `implementationProvider`. A method goes to its
  family's class, then that class and its subclasses' same-named Function
  or Task bodies (rows with a span), plus the extern body. A class goes
  to `subclassesOf`.
- **S3: interface classes.** The walker records `implements`
  (`class_declaration`'s interface class types) in a new
  `symbols.implements` column, '\x1F'-joined (schema v28). Implementation
  on an interface class, or on its pure virtual methods, includes the
  implementing classes.

**Decisions.**
- **D1: S3 now or later.** Now (recommended): UVM uses few interface
  classes, but user code does, and §6.53 wants them as supertypes.
- **D2: an index on `(kind, detail)`** only if S1 measures over 1 ms on
  UVM. Its ~1300 classes are expected to scan in well under that.

**Tests.** Unit: an extern body; overrides two levels down; pure
virtual; two same-named classes in two packages; a library class with
project subclasses; an interface class (S3). Emacs: implementations of a
virtual method.

**Performance.** Tier navigation. Rows: "implementation: uvm_object
(all subclasses)" on uvm, and a gen agent's base method. Expected below
references for the same name.

### 6.53 Type Hierarchy: Base Classes and Subclasses (Standard and lsp-treemacs)

**Status:** done 2026-12-06. S1-S3 as planned, D1 and D2 as recommended
(`src/lsp/type_hierarchy.{h,cpp}`, on §6.52's `classSupertypes` and
`directSubclasses`). An item's range is its name (lsp-treemacs asks again
at a child's range start). The old request is a generic handler; a
re-request for a file that isn't open reads it from disk. Tests: 3 unit
cases (`test_type_hierarchy.cpp`), `test_73_type_hierarchy.sh` (4 Emacs
cases; the lsp-treemacs one loads it from `~/.emacs.d/elpa` and is skipped
without it). lsp_perf, release, uvm p90: `uvm_component` subtypes (the old
request) 5.0 ms, prepare 3.1 ms.

**What a user gets.** `lsp-treemacs-type-hierarchy` shows a class's
subclasses (prefix 0), base classes (1) or both (2) as a tree that
expands on demand. Other editors (VS Code, Neovim) get the standard
version.

**What exists.**
- lsp-treemacs (`lsp-treemacs.el:935`) sends the pre-3.17
  `textDocument/typeHierarchy` with `{textDocument, position, direction,
  resolve}`. It expects one `TypeHierarchyItem` (`name kind uri range
  selectionRange`, optional `detail`, and nested `children` and
  `parents`; `lsp-protocol.el:728`), and asks again at a child's range
  start when it is expanded.
- The library generates the standard requests
  (`TextDocument_PrepareTypeHierarchy`, `TypeHierarchy_Supertypes`,
  `TypeHierarchy_Subtypes`). The old one needs a generic handler.
- Both use the one capability, `typeHierarchyProvider`.
- §6.52 S1 gives subclasses, `baseClassChain` gives bases, and the
  `extends` actuals are in `type_args` (§6.44 S6).

**Steps.**
- **S1: standard.** prepare gives the item for the class at the position:
  its name, or any name that resolves to a Class row. `data` holds the
  row's (path, line, column). supertypes gives the base, with
  `C #(my_item)` in `detail` from `type_args`; subtypes gives
  `subclassesOf`.
- **S2: lsp-treemacs's request.** A generic handler for
  `textDocument/typeHierarchy` on the same core: the class at the
  position, with `children` and/or `parents` filled `resolve` levels
  deep.
- **S3: interfaces.** §6.52 S3's `implements` adds supertypes.

**Decisions.**
- **D1: `resolve` depth.** Honoured, at most 5 (lsp-treemacs sends 1).
- **D2: a variable of a class type** gets no hierarchy (that is go to
  type, §6.59) (recommended).

**Tests.** Unit: both protocols, base and subclasses, two levels, a
parameterized base. Emacs: the old request through `lsp-request` (names
of children and parents), and `lsp-treemacs-type-hierarchy` opening its
buffer.

**Performance.** Tier point. Subtypes of `uvm_object` (hundreds) on uvm.

### 6.54 Call Hierarchy: Who Calls This, and What It Calls

**Status:** done 2026-12-06. S1-S3 as planned, D1-D3 as recommended
(`src/lsp/call_hierarchy.{h,cpp}`; `SymbolDatabase::scopeRowsOfFile`
gives a file's scope rows in an attached library DB too, so a library
caller is grouped). A whole-statement call is `;` next, and before the
name (past a receiver chain) `;`, `)` or a statement keyword (`begin`,
`else`, `fork`, `initial`, ...). Not done: D2's "initial" / "always"
detail -- a caller outside a subroutine is the module (or class,
package) itself. Tests: 4 unit cases (`test_call_hierarchy.cpp`),
`test_74_call_hierarchy.sh` (3 Emacs cases; lsp-treemacs as test_73).
lsp_perf gains `itemFrom` (a request on the item a prepare request
returns). Release p90: uvm incoming `get_full_name` 326 ms (270 calls),
outgoing `build_phase` 7.2 ms; gen outgoing 30 ms, incoming of an env's
`build_phase` ~1 s (141 callers) -- over the navigation budget, as is
references on that name (1.0 s): the search is the cost (measured: the
grouping adds ~10 ms). The full Emacs suite on this commit: 403/404,
test_37's included-file diagnostics case failing once and passing on its
own twice (a timing flake, watched).

**What a user gets.** `lsp-treemacs-call-hierarchy` shows the functions
and tasks that call the one at point (incoming), or with a prefix the
ones it calls (outgoing), expanding level by level.

**What exists.**
- The stored calls (`unit_checks` 'calls') are bare calls only: `f(`,
  `pkg::f(`, `C::f(` (`sv_tree_walker.cpp:1446`). `obj.m(` isn't
  recorded, and most UVM calls are dotted, so the stored calls can't be
  the source.
- `findOccurrences` resolves every written use, dotted ones included
  (`resolveSymbolsAt` handles receivers), with override families.
- Scope rows' spans give the enclosing Function/Task of a line.
- The keyword table (`sv_keywords.h`) and macro detection
  (`macro_resolution.h`) exist.

**Steps.**
- **S1: prepare.** The item for a Function/Task at the position: its
  declaration, prototype, body or a call. `data` holds the
  override-family root.
- **S2: incoming.** `findOccurrences(root)` without declarations. It
  keeps hits that are calls (the next non-blank character is `(`, or the
  name is a whole statement: a task called without parentheses) and
  groups them by the innermost Function/Task whose span holds them.
  `fromRanges` are the names.
- **S3: outgoing.** In the item's body span: identifiers followed by `(`
  (or a bare statement), minus keywords, `$` tasks and macros, resolved
  in one `resolveSymbolsAt` batch. It keeps Function/Task rows, grouped
  by callee.

**Decisions.**
- **D1: virtual calls.** Incoming of an override includes calls through
  its base, as references does (recommended), since such a call can run
  it. Exact-only would miss most UVM callers.
- **D2: callers outside functions** (`initial`, `always`, a module-level
  continuous assignment): grouped under the enclosing module, program,
  interface or block, with the detail "initial" or "always"
  (recommended), not dropped.
- **D3: constructors.** `new(` calls resolve to the class's `new`.
  Factory calls (`type_id::create`) are not followed.

**Tests.** Unit: a bare call, a dotted call, a call through a base
handle, a task without parentheses, a caller in `initial`, outgoing of a
function calling three others. Emacs: the standard requests through
`lsp-request`, and `lsp-treemacs-call-hierarchy` opening its buffer.

**Performance.** Tier navigation. Incoming costs a reference search
(uvm `get_full_name`: ~250 ms). Outgoing costs one file's resolution:
expected ≤10 ms. Rows on uvm and gen.

### 6.55 Code Actions: Quick Fixes

**Status:** done 2026-12-07, D1-D3 as recommended. S0: `ParseError.code`
set where diagnostics are published (the controller's return per check,
its cache-hit path, `storedDiagnostics`, `filterDiagnostics`);
`buildDiagnostic` adds `source` "svlsp". S1-S3 in
`src/lsp/code_actions.{h,cpp}` (`CodeActionsProvider`), offered only for
diagnostics with source "svlsp". S2 keys off the 'reference' check's
messages (the first quoted name); the import goes after the enclosing
module / interface / program / package's leading imports, else after its
header. S3 is one action per call, for every missing argument the context
holds. Tests: 7 unit cases (`test_code_actions.cpp`, 5; one each in
`test_diagnostics.cpp`, `test_lint_rules.cpp`, plus the controller's
code), `test_78_code_actions.sh` (4 Emacs cases, in
`fixtures/code_actions_proj`: the type check runs only in a project).
lsp_perf, release, p90: small (silence) 0.2 ms, uvm (missing import)
0.5 ms. The full Emacs suite: 413/413.

**What a user gets.** `lsp-execute-code-action` (lsp-modeline shows how
many there are) offers fixes for the diagnostic at point:
- silence a lint rule (or any check) on this line;
- add a missing `import`;
- qualify a name with its package;
- add missing arguments.

**What exists.**
- **Bug, found in this review and fixed 2026-12-06:**
  `DiagnosticsPublisher::buildDiagnostic` (`diagnostics.cpp:29`) mapped
  only severities 2 and 3, and everything else to Error. So a §6.50 rule
  with `"severity": "hint"` (4) was shown as an **error**. It is now
  Hint (unit `[diagnostics]`; Emacs test_70 "an override to hint
  publishes a hint").
- Published diagnostics carry neither `source` nor `code`, so a code
  action can't tell which check made one.
- The messages are fixed text: "missing required argument 'a' in call to
  'f'" (`compilation_controller.cpp:116`), "'x' is not declared in package
  'p'" (`:377`), and the declared-type check's "unknown type".
- Packages declaring a name: `findSymbolsByName` plus the scope rows.

**Steps.**
- **S0: diagnostics say where they come from.** `source` is "svlsp",
  `code` is the diagnostic's id (`diagnosticId`: a lint rule id, else the
  source's public name). lsp-mode shows the code next to the message.
  (Severity 4 as Hint is already done.)
- **S1: silence.** "Silence `<id>` on this line" inserts
  `// svlsp-disable-next-line <id>` above it, with the line's indentation.
  "Silence `<id>` in this file" inserts `// svlsp-disable <id>` on the first
  line.
- **S2: imports.** For an unknown type or name declared in packages P...:
  for each, "Import `P::name`", which inserts `import P::name;` after the
  scope's last import or at the start of the scope's body, and "Write
  `P::name`".
- **S3: missing arguments.** "Add the missing arguments" appends
  `.a(), .b()` when the call already binds by name or has no arguments.
  For a positional call, D3.

**Decisions.**
- **D1: `source` value.** "svlsp" with the check in `code` (recommended),
  or the check as `source`. Either works for the actions.
- **D2: `import P::name` or `import P::*`.** The single name
  (recommended); `*` as a second action.
- **D3: positional calls.** No action (recommended). Placeholders would
  compile into wrong calls.

**Tests.** Unit: S0's severities, source and code; each action's edit text
and position. Emacs: a hint rule shows as a hint; applying "silence"
removes the diagnostic; applying an import removes "unknown type".

**Performance.** Tier keystroke: lsp-mode asks on every cursor stop. Only
the diagnostics in the request's context are looked at; the package
lookup is one indexed query.

### 6.56 Inlay Hints: Argument Names in Calls

**Status:** done 2026-12-07, D1 and D2 as recommended. S1-S3 in
`src/lsp/inlay_hints.{h,cpp}` (`InlayHintsProvider`), on
`SignatureHelpProvider::formalsAtParen` (a macro's parameters, an
instance's ports, a `Type #(` override's header parameters, a call's
formals) and `formalsOfCallee`: every `(` in the range (from the
outermost call still open at its start) first, the calls' names resolved
in one `resolveSymbolsAt` batch. Exact resolution only, no name-only
fallback; a keyword header, a system task and a function or task's own
header get none. Tests: 4 unit cases (`test_inlay_hints.cpp`),
`test_79_inlay_hints.sh` (1 Emacs case). lsp_perf, release, p90, 60
lines: uvm 8.3 ms (30 ms before the batch), gen 37.7 ms (34 hints; 68 ms
before): above the ≤10 ms estimated, inside the keystroke budget. The
full Emacs suite: 414/414.

**What a user gets.** Positional arguments are labelled with their
formals: `f(a: 1, b: x)`, `` `uvm_info(ID: "drv", MSG: s, VERBOSITY:
UVM_LOW) ``, and an instance's positional ports and parameters. Turned on
with `(setq lsp-inlay-hint-enable t)` and `lsp-inlay-hints-mode`.

**What exists.**
- Signature help already parses a call at its `(` (`parseCallHeader`,
  `dottedCallName`, `resolveCallName`; `signature_help.cpp:83-159`) and
  an instantiation (`parseInstantiationHeader`).
- It counts top-level commas (`computeActiveParam`) and builds formals
  (`callableSignature`, `symbol_utils.h:207`).
- The `macros` table has each macro's parameters.

**Steps.**
- **S1: function and task calls.** In the requested range of the blanked
  text: every `name(` that isn't a keyword, resolved in one batch. Each
  positional argument gets `formal:` at its start. Named arguments
  (`.a(`) get none.
- **S2: macros.** `` `name( `` with the macro's parameters.
- **S3: instances.** Positional ports and `#(...)` parameters.

**Decisions.**
- **D1: an argument that is the formal's own name** (`f(a)` for formal
  `a`) gets no hint (recommended).
- **D2: empty slots** (`f(, x)`, a default used) get none.

**Tests.** Unit: each kind, named versus positional, nested calls, a
dotted method call. Emacs: the hints in a small buffer.

**Performance.** Tier keystroke: lsp-mode asks for the visible range
after each change. Expected ≤10 ms per screen on gen; the batch
resolution is the cost. Rows: uvm, gen (a screen of a driver).

### 6.57 Folding Ranges

**Status:** done 2026-12-07, D1 as recommended (the scanner).
`src/lsp/block_scanner.{h,cpp}` (`scanBlocks`, its own small lexer: it
needs the comments) and `src/lsp/folding_ranges.{h,cpp}`. Beyond the
plan's no-closer list: `with function` (a covergroup's `sample`),
`virtual interface`, `interface class` (the class opens), an assertion's
`property`/`sequence`, `default clocking cb;`, `extern module`; a
`` `define ``'s body is skipped. A closer matching an opener below the
top closes the ones above. A block folds to the line before its closer;
characters are sent unless the client says `lineFoldingOnly`. The
request is answered from the document store, with no compile awaited
and no DB lock. Tests: 4 unit cases (`test_folding_ranges.cpp`),
`test_80_folding.sh` (1 Emacs case through `lsp--get-folding-ranges`).
Perf: `scanBlocks` on a generated 4000-class package (519 KB, 12k
blocks), -O2: 8.6 ms. lsp_perf, release, p90: small 0.2 ms, uvm 0.2 ms.
The full Emacs suite: 415/415.

**What a user gets.** Modules, classes, functions, `begin`/`end` blocks,
`case`, `fork`/`join`, `` `ifdef `` regions, comment blocks and runs of
imports or includes can be folded. lsp-mode fetches the ranges, but the
folding commands come from lsp-origami (`lsp-origami-mode`), which isn't
installed here.

**What exists.** Scope rows have spans, but only for design units,
classes, functions and blocks that declare something or have a label
(`parse_record.h:36`). Unnamed blocks, `case`, `` `ifdef `` and comments
aren't in the DB.

**Steps.**
- **S1: a block scanner.** `src/lsp/block_scanner.{h,cpp}` makes one
  pass over the blanked live text and pairs openers with closers:
  - `begin`/`end`, `fork`/`join*`, `case*`/`endcase`, the design units,
    `class`, `function`, `task`, `package`, `covergroup`, `property`,
    `sequence`, `clocking`, `generate`, `specify`;
  - `` `ifdef ``/`` `elsif ``/`` `else ``/`` `endif ``.

  The things with no closer are skipped: `extern` and `pure virtual`
  methods, `import "DPI-C"`, prototypes in an interface class,
  `typedef class`, `disable fork` and `wait fork`. Because it reads only
  the text, it works while the file has syntax errors and needs no DB.
- **S2: comments and runs.** Block comments, runs of two or more line
  comments, and runs of imports or `` `include `` lines.
- **S3: the request.** `foldingRangeProvider`, honouring the client's
  `lineFoldingOnly`.

**Decisions.**
- **D1: the scanner, or the scope rows.** The scanner (recommended): the
  DB lacks most blocks, and lags behind typing.

**Tests.** Unit: each opener, nesting, the no-closer cases, an
unbalanced file (no crash, partial ranges). Emacs: the ranges for a small
file.

**Performance.** One pass over the text: the 4000-class file (§6.40 D7)
in ≤10 ms. Tier point.

### 6.58 Selection Ranges: Expand Selection

**Status:** done 2026-12-07, D1 as recommended.
`src/lsp/selection_ranges.{h,cpp}` (`SelectionRangesProvider`), from the
live text alone (no compile awaited, no DB lock): the word, the dotted or
`::` name, each enclosing bracket pair's contents then the pair, the
statement (back to a `;` or a block word, on to the next `;`, stepping
out of enclosing brackets; none when a block word comes first, as in
`if (ok) begin`), each `scanBlocks` block's body then the block, the
file. Tests: 2 unit cases (`test_selection_ranges.cpp`),
`test_81_selection_range.sh` (four `lsp-extend-selection` steps).
lsp_perf, release, p90: small 0.2 ms, uvm 0.2 ms. The full Emacs suite:
416/416.

**What a user gets.** Each `lsp-extend-selection` grows the selection:
- the word (with `a.b.c` and `pkg::x` as one name, D1);
- the contents of the enclosing brackets, then the brackets as well;
- the statement;
- the block's body, then the block;
- the enclosing function, class or module;
- the file.

**What exists.** `findEnclosingParen` (`symbol_utils.h:277`), and
§6.57's scanner.

**Steps.**
- **S1: the chain.** Built per position from bracket pairs, statement
  bounds (the previous `;`, `begin` or `end` to the next `;`) and the
  scanner's blocks.

**Decisions.**
- **D1: a dotted name** is one step after the word (recommended).

**Tests.** Unit: the chain inside a call inside an `if` inside a
function. Emacs: three `lsp-extend-selection` steps.

**Performance.** Trivial. Tier point.

### 6.59 Go to Type Definition, and Go to Declaration

**Status:** done 2026-12-07. S1 and S2 as planned, D1 as recommended
(`typeDefinitionOf`, `symbol_resolution.h`;
`DefinitionProvider::getTypeDefinition` / `getDeclaration`). The element
type is the last non-container layer of the declared type, its `#(...)`
dropped; a virtual interface's `intf.mp` goes to the interface, an
instance to its module. Tests: 4 unit cases (`test_type_definition.cpp`),
`test_75_type_definition.sh` (2 Emacs cases). lsp_perf, release, p90:
small 1.1 ms, uvm 1.3 ms, gen 1.9 ms.

**What a user gets.**
- `lsp-find-type-definition` on a variable, port, member or argument
  goes to its type: a class, typedef, enum, struct, or the interface of a
  virtual interface. A queue or array of `my_item` goes to `my_item`. On
  a function it goes to the return type.
- `lsp-find-declaration` on an out-of-class body goes to its prototype.

**What exists.**
- `firstTypeLayer` and `peelDimensionLayers` (`symbol_utils.h:169,245`)
  get a declared type from `detail`.
- `resolveReceiverType` (`symbol_resolution.h:138`) resolves a type name
  in scope, through typedefs and bound type parameters
  (`classMemberBindings`).

**Steps.**
- **S1: type definition.** Resolve the symbol at the position, take its
  element type, and resolve that from the declaration's scope. A bound
  type parameter (`req` in a driver of `my_item`) goes to the bound
  actual. Built-in types have no result.
- **S2: declaration.** A body goes to its prototype. Everything else is
  the same as definition.

**Decisions.**
- **D1: a typedef of a class** goes to the typedef (recommended): it is
  what was written, and definition on the typedef goes on to the class.

**Tests.** Unit: a class variable, a queue of a class, a virtual
interface, an enum typedef, a bound type parameter, a built-in type
(null). Emacs: `lsp-find-type-definition` from a variable.

**Performance.** Tier point, as definition (≤5 ms).

### 6.60 Document Links: `` `include `` File Names Open Their File

**Status:** done 2026-12-07. S1 as planned, D1 as recommended
(`src/lsp/document_links.{h,cpp}`; `SymbolDatabase::includesWrittenIn`:
the include sites a file writes, one per line, the unit compiled last
winning). The directive is found in the comment-blanked text (an
`` `include `` in a comment has no link), the name in the live text.
No index on `include_sites.includer_file_id`: the table has a row per
include (UVM: ~170). Tests: 1 unit case (`test_document_links.cpp`),
`test_76_document_links.sh` (1 Emacs case). lsp_perf, release, small
p90 0.2 ms; a `documentLink` row on uvm_src.

**What a user gets.** The file name in `` `include "file.svh" `` is a
link to the file that include resolved to. lsp-mode makes links
clickable by default (`lsp-enable-links`).

**What exists.** `include_sites` (the included file, the including
file, the line) and `include_directives` (the name as written, and what
it resolved to, per unit).

**Steps.**
- **S1: the links.** For the file's `include_sites`: the quoted (or `<>`)
  span on that line of the live text goes to the included file. An
  include that didn't resolve has no link (§6.35 already reports it).

**Decisions.**
- **D1: a file included by two units** whose include dirs resolve the
  name differently gets the resolution of the unit it was last compiled
  in (recommended).

**Tests.** Unit: two includes, one unresolved. Emacs: the links lsp-mode
gets.

**Performance.** One indexed query. Tier point.

### 6.61 Prepare Rename: Rename Checks First

**Status:** done 2026-12-07. S1 as planned (`RenameProvider::prepareRename`,
`ReferencesProvider::libraryDeclarationAt`). Refused with a
`RequestFailed` saying why: a keyword, a system task, `new`, a name with
no known declaration (a built-in method, an undeclared name), a macro
with no recorded `` `define `` (a command-line one), a symbol only a
library declares. Off an identifier (or in a comment) it is null. Tests:
3 unit cases (`test_prepare_rename.cpp`), `test_77_prepare_rename.sh`
(2 Emacs cases; test_11 and test_50's renames still pass with lsp-mode
asking first). lsp_perf, release, p90: small 0.4 ms, uvm 0.6 ms. The
full Emacs suite: 409/409.

**What a user gets.** `lsp-rename` prompts with the exact name. On
something that can't be renamed (a keyword, a library symbol, a built-in,
a command-line macro) it says why at once, rather than after a search
that finds nothing to edit.

**What exists.** `RenameProvider` searches with `includeLibraries`
off, and `libraryDeclPath` tells it the name is a library's.

**Steps.**
- **S1: the check.** `RenameOptions{prepareProvider = true}`.
  `prepareRename` resolves at the position, without searching for
  occurrences. It returns the name's range and placeholder, or a
  `RequestError` naming the reason ("declared in the library
  .../uvm_object.svh").

**Tests.** Unit: each refusal and a renamable local. Emacs: the
`prepareRename` reply through `lsp-request`.

**Performance.** One resolution. Tier point.

### 6.62 Linked Editing: End Labels Follow Their Names

**Status:** done 2026-12-07 (D1: last, as recommended).
`src/lsp/linked_editing.{h,cpp}` (`LinkedEditingProvider`), from
`scanBlocks` over the live text (no compile awaited, no DB lock): the
name (after `begin :` / `fork :`, else the header's last identifier
before its `(`, `;`, `#`, `@`, `=`, `extends` or `implements`, so
`function int C::f(` gives `f`) and the closer's `: label`. No label:
the name alone; a label that doesn't match its name: nothing. Tests: 1
unit case, 10 checks (`test_linked_editing.cpp`), and
`test_86_linked_editing.sh` (the request through lsp-mode; lsp-mode has
no live linked editing). lsp_perf, release, p90: uvm 0.2 ms. The full
Emacs suite: 421/421.

**What a user gets.** Editing the name in `class foo` also edits
`endclass : foo`; the same goes for `begin : blk` with `end : blk`, and
for modules, functions, tasks and fork labels. In Emacs this is
`lsp-iedit-linked-ranges`, which needs the iedit package (not installed
here). lsp-mode has no live linked editing; VS Code does.

**Steps.**
- **S1: the ranges.** At a name or an end label: §6.57's scanner gives
  the opener's name and the closer's label, if it has one.

**Decisions.**
- **D1: plan it at all.** Only if VS Code users matter (recommended:
  last).

**Tests.** Unit: each pair, and a closer without a label (one range).

### 6.63 Semantic Tokens: Highlighting by Meaning

**Status:** done 2026-12-07 as S1 only (D1: S2 and S3 not done). S0,
measured with a first S2 (every name of the range resolved in one
`resolveSymbolsAt` batch, exact only; a bare name once per scope): a 60-line
screen took 34 ms on uvm and 78 ms on gen (gen_tb's env: 106 names, 93
distinct, ~0.65 ms each in the resolver) -- over the 50 ms rule.
`src/lsp/semantic_tokens.{h,cpp}` (`SemanticTokensProvider`): the file's
own declarations from its rows (package, class, type, enum, enumMember,
parameter, typeParameter, variable, property, function, method, and a
custom `module` type; an enum typedef is told by its literals coming
just before its name) and every `` `macro `` use and `` `define `` name.
No modifiers: every name but a macro use is a declaration, and lsp-mode
gives `declaration` a face of its own. `semanticTokens/full` and
`/range` (lsp-mode asks for `full` unless ranged requests are turned
on); no deltas. Tests: 1 unit case (`test_semantic_tokens.cpp`: the
types, uses left alone, a range, the encoding), `test_85_semantic_tokens.sh`
(lsp-mode's faces on a class, a property and a macro). lsp_perf, release,
p90: uvm range 0.2 ms, full 0.2 ms; gen range 0.4 ms, full 0.4 ms. The full
Emacs suite: 420/420.

**What a user gets.** Names are coloured by what they are: classes and
typedefs, parameters as distinct from signals, ports, macros, enum
values, functions, packages, and static or local members. verilog-mode's
font-lock colours keywords already; what this adds is user types,
parameters and macros. lsp-mode has it off by default
(`lsp-semantic-tokens-enable`).

**What exists.** `resolveSymbolsAt` resolves a batch of positions. A
whole-file resolution of every identifier has never been measured.

**Steps.**
- **S0: measure.** In a scratch harness, resolve every identifier of
  the largest UVM file and of a gen driver. If a screen (~60 lines)
  takes over 50 ms, only S1 is done.
- **S1: declarations and macros.** From the file's rows (exact positions)
  and macro uses (text), with no resolution.
- **S2: uses.** `semanticTokens/range` for the visible range, by
  resolution. Token types: class, type, enum, enumMember, parameter,
  variable, property, method or function, macro, namespace (package),
  plus a custom `module` type.
- **S3: whole file and deltas.** `semanticTokens/full` and `full/delta`,
  but only if S0 shows the whole file fits the point tier.

**Decisions.**
- **D1: after S0**, whether S2 is worth its cost.

**Tests.** Unit: the token types of a small file, and the delta
encoding. Emacs: the faces lsp-mode puts on three names.

**Performance.** S2's range request ≤50 ms on gen, measured per screen.

### 6.64 Code Lens: Counts Above Declarations

**Status:** done 2026-12-07, D1 and D2 as recommended (opt-in; no
reference counts, S2 not done). `"codeLens": true` in `.svlsp.json`
(`ProjectConfig.codeLens`). `src/lsp/code_lens.{h,cpp}`
(`CodeLensProvider`): per class of the file, `allSubclasses` once, then
one name query per method; counts of 0 get no lens, and an extern
method's prototype and body one lens. Each lens's command is
`svlsp.showImplementations` [uri, position, locations] (VS Code's
showReferences shape); `docs/usage.md` shows an lsp-mode action handler
listing them, and without one the server's executeCommand opens the
first through `window/showDocument`. Tests: 1 unit case
(`test_code_lens.cpp`) and a manifest case; `test_84_code_lens.sh`
(lenses only with the key on; running a lens's command moves point to
the subclass). lsp_perf, release, p90: uvm 3.3 ms (`uvm_perf_tb.sv`
gained a subclass of `perf_env` at its end; the scenario's config turns
`codeLens` on). The full Emacs suite: 419/419.

**What a user gets.** Above a class, "3 subclasses"; above a virtual
method, "overridden in 5". Clicking shows them. **lsp-mode shows lenses
by default** (`lsp-lens-enable`) for any server that offers them, and
they push lines down, so this must be opt-in.

**What exists.** §6.52's `subclassesOf` and overrides (cheap). Reference
counts cost a reference search each (31-300 ms).

**Steps.**
- **S1: the counts.** A `codeLens` config key in `.svlsp.json` (off by
  default). Subclass and override counts for the file's classes and
  virtual methods. A click runs §6.52's implementation command.
- **S2 (optional): reference counts** through `codeLens/resolve`, one per
  lens shown. Only if measured within the point tier on gen.

**Decisions.**
- **D1: opt-in** (recommended), not on by default.
- **D2: reference counts**: left out (recommended), unless S2 measures
  cheap.

**Tests.** Unit: the counts. Emacs: the lenses appear only with the
config key set.

**Performance.** S1 is one query per class. Tier point.

### 6.65 Formatting Through an External Formatter

**Status:** done 2026-12-07, D1-D3 as recommended. `"formatter":
{"command", "rangeArgs"}` in `.svlsp.json` (`ProjectConfig.formatCommand`,
`formatRangeArgs`; not part of a compile's key). `src/lsp/formatter.{h,cpp}`:
`runProcess` (fork, chdir to the config's directory, exec; stdin, stdout
and stderr through pipes polled together; killed at 5 s; SIGPIPE blocked
in the calling thread), `lineDiffEdits` (common prefix and suffix, then
Myers' diff on line hashes; past 1000 differences one replacement), and
`FormattingProvider::format`. `textDocument/formatting` and
`rangeFormatting` read the command under the lock and run it on a thread
of their own; a failure is an Error `showMessage` with the formatter's
stderr. A region ending at a line's start doesn't take that line.
`docs/usage.md` "Formatting: `formatter`" says the command runs only when
the user formats (D3). Tests: 5 unit cases (`test_formatter.cpp`: the
diff; upper-casing, failing, too slow, exiting unread, missing and
unconfigured formatters; range arguments and the directory; a large
file's scattered changes) and one in `test_project_manifest_parser.cpp`;
`test_83_formatting.sh` (`lsp-format-region`, then `lsp-format-buffer`,
with a fake formatter). Perf: `lineDiffEdits` on uvm_component.svh
(3780 lines, every 10th re-indented, a line added every 97: 420 edits),
-O2: 3.2 ms; unchanged 0.5 ms. The full Emacs suite: 418/418.

**What a user gets.** `lsp-format-buffer` and `lsp-format-region` run
the project's formatter, for example `verible-verilog-format`, configured
in `.svlsp.json`:
```json
"formatter": { "command": ["verible-verilog-format", "-"],
               "rangeArgs": ["--lines", "{startLine}-{endLine}"] }
```
svlsp has no formatter of its own; writing one is a project in itself
(D1).

**What exists.** The config parser (`project_manifest_parser.cpp`).
svlsp already runs child processes (the parse worker).

**Steps.**
- **S1: whole document.** The command runs with the document's text on
  stdin and a 5 s timeout. Its output becomes the edits: a line diff, so
  the cursor and the user's markers stay put (D2). A failure is shown
  with `window/showMessage`, plus the command's stderr.
- **S2: range.** `rangeArgs` with the 1-based lines. Without them, no
  range formatting is offered.

**Decisions.**
- **D1: external only** (recommended).
- **D2: a line diff** (recommended), rather than one edit replacing the
  whole document.
- **D3: trust.** The command comes from the project's config. It runs
  only when the user formats, and the docs say so.

**Tests.** Unit: with a fake formatter script (upper-casing, failing, too
slow). Emacs: `lsp-format-buffer` with the fake formatter.

**Performance.** The formatter's own time. svlsp adds the diff (≤5 ms on
the largest file).

### 6.66 `` `include `` Paths Follow a Renamed File

**Status:** done 2026-12-07, D1 as recommended (filelists and `files`
are never edited). `src/lsp/file_rename.{h,cpp}` (`FileRenameProvider`)
and the `workspace.fileOperations.willRename` capability (files
`**/*.{sv,svh,v,vh,svi,svp,inc}` and folders). Each of this DB's include
sites of a renamed file (a folder's: the known files under it) gets its
written name rewritten relative to the directory it resolved through,
else relative to the includer's own; a name that still resolves is left
alone; a site neither reaches is left alone with a `window/showMessage`
warning naming it. Tests: 1 unit case, 7 checks (`test_file_rename.cpp`),
`test_82_will_rename_files.sh` (`rename-file` of an included file in a
temp directory rewrites its includer's buffer). Perf: one indexed query
per renamed file, plus one listing of the known files for a folder; no
lsp_perf row (the request names real paths). The full Emacs suite:
417/417.

**What a user gets.** Renaming or moving `foo.svh` in Emacs (lsp-mode
advises `rename-file`, so dired too; `lsp-mode.el:6880`) also updates
every `` `include "foo.svh" `` that resolved to it.

**What exists.** `include_sites` (who includes a file, on which line),
`include_directives` (the name as written), and the units' include dirs.

**Steps.**
- **S1: the edits.** The capability
  `workspace.fileOperations.willRename`, for `**/*.{sv,svh,v,vh,svi}`
  and folders. For each including site, the new name is written
  relative to the include dir it resolved through, in the same style.
  When no include dir reaches the new place, that site is left alone and
  a warning names it.

**Decisions.**
- **D1: filelists and `.svlsp.json` `files`** aren't edited (recommended;
  they are the user's build inputs), only warned about.

**Tests.** Unit: a rename within one include dir, and a move to one no
include dir reaches. Emacs: `rename-file` of an included file updates
its includer's buffer.

**Performance.** One indexed query per renamed file.

---

### 6.67 Class-Scoped Static Variables as Assignment Targets

**Status:** done 2026-12-07. S1: `variable_lvalue` and
`nonrange_variable_lvalue` take `class_scope | '$unit' '::'` in place of
`package_scope`. S2 needed no walker change: definition already resolved
the qualified name once it parsed. Tests: the parser case (LL and SLL),
`Definition: a class-scoped static variable as an assignment target`
(`test_definition_scoped.cpp`: `=`, `<=`, `+=` on a select, through an
import; the file compiles clean).

**Batch verification (§6.67-§6.70, 2026-12-08).** Unit 1488 cases
(debug and release), UVM corpus 4445 / 38 (the symbol count pinned in
`test_hover_uvm.cpp` 18736 -> 18745, documented 965 -> 969: the 9
Constraint rows), Emacs **421/421**, `make test-integration-uvm` 15/15
(release, v29 DB). UVM `--build-db` at v29: 4.2 s / 327 MB, 0
diagnostics, symbols as at v28 plus 9 Constraint rows, 29 `is_rand`;
swapped in as the corpus `uvm.db` (previous `uvm.db.v28.bak`). `make
perf-check`: small clean; uvm flags only "edit -> diagnostics" (server
21.4 ms against the stale 15.2 ms baseline the §6.51-§6.66 batch
already measured at 21.6-22.1 ms); the library shadowing costs nothing
measurable (references on get_full_name 297.7 ms against 284.9 ms,
"ok").

**What a user sees.** `pkg_a::b::c = 1'b1;` (a static variable of class
`b` in package `pkg_a`) is a syntax error: `mismatched input '1'b1'
expecting {'new', '$unit', IDENTIFIER}`. The parser read the name as the
start of a declaration or a call. `b::c = 0;` parses only because `b` is
taken for a package.

**Cause.** `variable_lvalue` and `nonrange_variable_lvalue`
(`grammar/Sv.g4:3615`) take `(implicit_class_handle '.' |
package_scope)?`, as IEEE 1800-2017 A.8.5 writes them. The BNF has no
`class_scope` there, but 8.23 lets a static member be named through its
class, and every simulator accepts it as a target.

**Steps.**
- **S1: grammar.** Both rules take `(implicit_class_handle '.' |
  class_scope | '$unit' '::')?`. As in §6.42 for `primary`, a
  package-scoped name goes to `class_scope` (`package_scope?
  class_identifier ...`), so `p::x` has only one alternative and LL has
  no tie to resolve. Regenerate; rerun the §6.33 grammar profile
  (`tools/grammar_profile.sh`) on UVM for SLL/LL fallbacks.
- **S2: the walker.** The lvalue's qualifier is recorded the way a
  qualified name in an expression is, so definition, hover, references
  and rename on `c` in `pkg_a::b::c = 1` reach the static member, and
  the type check sees `pkg_a::b`.

**Tests.** Parser: `class-scoped static variables parse as assignment
targets under LL and SLL` (`test_sv_parser.cpp`; drop `[!mayfail]`),
covering `pkg::C::s =`, `C::s =`, `<=`, `+=`, `++`, a select,
`C#(4)::s`, a concatenation target, `always_comb`. Add: definition on
`c` in `pkg_a::b::c = 1` lands on `static bit c`.

**Performance.** Grammar profile on the UVM corpus before and after; no
new LL ambiguity in `variable_lvalue`.

---

### 6.68 Duplicate Port Rows Cut a Signature Short

**Status:** done 2026-12-07, D1 (b). `unlessShadowed` in
`symbol_database.cpp`: a library arm of `queryAcrossAttachedDbs`,
`findSymbolsVisibleAt` (wildcard and specific-import parts) and the
supertype scan drops a row whose file the main DB, or an earlier library
DB, holds symbols for (a main file row kept only for diagnostics doesn't
count). The "also found" non-ANSI arguments: `enterTf_port_declaration`
records them as Port rows. Tests: the hover case, now with signature
help and one row from `findSymbolsInScope`; `a function with non-ANSI
argument declarations shows them all` (hover and signature help).

**What a user sees.** A VIP class's `set_config_int(string field_name,
int unsigned value, bit verbose = 0)`, called as `vip.set_config_int(`.
Definition goes to the VIP's function (right), but hover shows `void
set_config_int(string field_name)`: one argument. UVM's
`uvm_component::set_config_int` also starts with a string, which made it
look like a mix-up between the two. It isn't one: the scope is right
(`vip_pkg::vip_env_cfg`).

**Cause.** The VIP is in an attached library DB and also compiled into
the project DB (open in the editor, or listed in both). `portsOfScopes`
reads every schema, so each port row is there twice: same file, line and
column. `firstPortSet` (`src/db/symbol_database.cpp:874`) sorts by file
and line, then stops at the first repeated *name* (its way of keeping an
extern prototype's ports and dropping the out-of-class body's), so it
stops after the first port. Signature help (`signature_help.cpp:470`,
`:573`) reads the same list.

**Steps.**
- **S1.** Decide D1, then make the same declaration seen twice count
  once.
- **S2.** Signature help on `vip.set_config_int(` gets the same check.

**Decisions.**
- **D1: where to drop the duplicate.** (a) In `firstPortSet` only: drop
  rows with the same (file, line, col, name) before the cut. Small; fixes
  hover and signature help. (b) In `queryAcrossAttachedDbs`: a library
  row for a file the main DB also holds is dropped, so the open, newer
  copy wins everywhere (completion, references and workspace symbols
  could list such a symbol twice today). **Recommended: (b)**, with (a)
  as a guard; check with `lsp_perf` that the extra filter costs nothing
  measurable.

**Also found.** A function with non-ANSI ports (`function void f;
input string name; ...`) shows `f()` in hover: those ports aren't Port
rows. Separate, smaller fix.

**Tests.** `vip.set_config_int shows the VIP's own full signature, not
UVM's or a cut-short one` (`test_hover.cpp`; drop `[!mayfail]`): UVM's
real three-line extern prototype plus out-of-class body, a VIP in a
library DB; with the VIP only in the library DB (passes today) and also
compiled into the project (fails). Add the same for signature help.

**Performance.** (a) none; (b) one more condition per attached schema
in each cross-DB query.

*Measured (2026-12-08, A/B against d0a5597 on the uvm scenario,
interleaved runs).* As first written, the clause cost every library row
an index lookup: requests reading the UVM DB got 20-27% slower
(references / incoming calls on `get_full_name` 237 -> 299 / 251 -> 317
ms, over perf-check's threshold). `shadowClause` now adds it only for a
library that does share a file with the main DB or an earlier library,
cached per library and keyed on the connection's change count (a commit
by another connection clears it through `clearCaches`). The same A/B
found §6.70 S4's `isRandMember` querying every schema (plus a
`pragma_table_info`) for each empty-detail signal resolved, 1269 of
UVM's 4718: a library's rand members are now a set loaded once per
attach. Result: every request within noise of d0a5597 except references
/ incoming calls on `get_full_name`, ~+7 ms of ~240 (3%, under
perf-check's 25% and 5 ms); switching off each new fallback (§6.70
typedef chain, re-export lookups, shadowing, rand) didn't move it, and
without a profiler on this machine it is not pinned down.

---

### 6.69 `--build-db --log-files` Logs Nothing

**Status:** done 2026-12-07. `ProgressCounterBuf` takes the log as a
tee: every line goes to it as well as to the counter; `buildDb()` and
`lintProject()` pass `--log-files`'s stream. `docs/usage.md` says so.
Test: the real binary, `--build-db` and `--lint`.

**What a user sees.** `svlsp --build-db lib.f --output lib.db
--log-files parsed.log` creates `parsed.log` but writes nothing to it.

**Cause.** `main` opens the log (`src/main.cpp:334`) but only passes it
to the server. `buildDb()` gives `LibraryDbBuilder::build` a stream
whose buffer (`ProgressCounterBuf`) only counts lines for the progress
counter.

**Steps.**
- **S1.** `buildDb()` takes the log stream. A tee buffer sends each line
  to both the counter and the log, so the counter on stderr stays as it
  is. Nested `libraryDbSources` builds log through the same stream.
- **S2.** `--lint` builds a DB too: same wiring there.

**Tests.** `--build-db --log-files logs every file it parses`
(`test_library_staleness.cpp`; drop `[!mayfail]`): runs the real binary
on a two-unit library and checks each `[parsed] <path>` line. Add one
for `--lint`.

**Performance.** One line per file, only with `--log-files`.

---

### 6.70 Built-In Method Completion: Real Declarations

**Status:** S1-S5 done 2026-12-07; S6 waits on a `--log-requests` log
(D1). S1: a typedef's detail is a variable's layered tag (`typedef int
q_t[$];` is `$queue`); `Resolver::builtinThroughType` follows a type
name through typedefs (and a typedef's index layers, `q_t q; q[0].`).
S2: `$enum` for an enum data type, typedef'd or inline (semantic tokens
now read it for an enum typedef); `ENUM_METHODS`. S3: a struct member's
detail is layered as a variable's. S4: schema **v29** `symbols.is_rand`
(`rand`/`randc`, carried in the worker's flag byte with `isStatic`); a
`Constraint` row kind for a class's constraint and prototype (not an
extern body); `$rand_var` / `$constraint` (resolver-only tags) select
`rand_mode` / `constraint_mode`; constraint names are left out of
completion inside a constraint. S5: a Covergroup row is its embedded
instance (`cg.`), a variable of a covergroup type too
(`$covergroup`); `COVERGROUP_METHODS`. Tests: the six completion cases
(the gap ones now with a typedef of a typedef, a typedef'd queue of a
class indexed, an inline enum, `cgi.`, `this.cg.`), a listener case for
the tags, `is_rand` and Constraint rows, the v29 migration.

**What a user sees.** Built-in completion after `.` sometimes gives
nothing, and sometimes starts working only after a while.

**What works** (the new passing test compiles real source, unlike the
§6.13 tests, which hand the DB rows with their container tag): queues,
associative, dynamic and fixed arrays, `mailbox` (`#(T)`, bare,
`std::`), `semaphore`, `string`, `event`, `process`; as class members,
subroutine arguments and locals, module variables and block locals;
through `h.member.`, `this.`, an index (`q[0].`, `aa[1].`, `qq[0].`),
and with a prefix (`cq.pu`). A file with the half-typed `x.` in it
still compiles to the same rows.

**What doesn't.**
- **S1: through a typedef.** `typedef int q_t[$]; q_t q; q.` gives
  nothing; likewise `aa_t`, `typedef string str_t`, `typedef mailbox
  #(int) mb_t`. The receiver's type is a Typedef; follow it to the
  aliased type and use that type's container tag.
- **S2: enum methods.** `col.` on an enum variable gives nothing:
  `first`, `last`, `next`, `prev`, `num`, `name` (6.19.5). A new
  `ENUM_METHODS` table for a value whose type is an enum.
- **S3: struct members.** `st.sq.` (a queue member) and `st.ss.` (a
  string member) give nothing. A Member row with a container type gets
  the built-in methods, the same as a Signal row.
- **S4: `rand_mode`/`constraint_mode`.** `ci.r.` (a `rand` member) has
  no `rand_mode`; `ci.c1.` (a constraint) has no `constraint_mode`
  (18.8, 18.9).
- **S5: covergroups.** `cg.` offers nothing: `sample`, `get_coverage`,
  `get_inst_coverage`, `set_inst_name`, `start`, `stop` (19.8).
- **S6: "it took a while."** Completion reads the DB, which holds the
  last compile. A compile runs `debounceMs` (300) after the last change,
  so a variable declared while typing continuously isn't known until a
  pause plus the compile time (long in a UVM-sized unit). The unit tests
  can't show this. Decide D1 after a `--log-requests` log from a
  session where it happened.

**Decisions.**
- **D1: a declaration not compiled yet.** (a) Leave it: it works after
  the next compile. (b) When the receiver isn't in the DB, read its
  declaration from the live text of the enclosing block (the block
  scanner already finds the blocks) and take its type from there.
  **Recommended: (b)**, limited to the cursor's enclosing subroutine or
  block, if the log shows the compile delay is the cause.

**Tests.** `test_completion_scope.cpp`: `Built-in completion:
containers, mailboxes, ...` (passing, 32 forms); `... declared through a
typedef` (S1), `enum methods` (S2), `a struct member that is a queue or
a string` (S3), `rand_mode ... constraint_mode` (S4), `covergroup
methods` (S5), each `[!mayfail]` until its step is done.

**Performance.** S1-S5 add lookups only when a receiver's type isn't a
class; an `lsp_perf` row for `q.` on a typedef'd queue.

---

### 6.71 Several Projects Configured in One Directory (Future)

**Status:** future improvement, not scheduled. Decisions D1-D5 are
open; nothing below is built.

**What a user wants.** A multi-project repo keeps every project's
filelist in its root (`cpu.svlsp.f`, `soc.svlsp.f`, `tb.svlsp.f`), not
one config per sub-directory. Opening any file should use the project
that file belongs to.

**What happens today.** `ProjectRegistry::discoverConfigPath`
(`src/lsp/project_registry.cpp:31`) walks up from the file's directory.
At each level it checks five fixed names (`.svlsp.json`, `svlsp.json`,
`.svlsp.f`, `svlsp.f`, `files.f`) and the first one found is the project.
So:
- `cpu.svlsp.f` and similar names are never found.
- A directory holds at most one project; if it has several of the fixed
  names, the others are ignored.
- A file is attributed to the nearest config above it, not to the
  project whose filelist contains it.

Several projects in one repo already work when each has its own
directory. The registry keeps one `ProjectConfig` and one DB per config
path (`m_loaded`, `defaultDatabasePath`). Workarounds documented to
users:
- A one-line `<subdir>/.svlsp.f` containing `-F ../cpu.f`.
- `initializationOptions.svlsp.projectConfig` to pin one config for the
  editor session.

**Where discovery is used** (all need to agree on the new rule):
- `ProjectRegistry::configPathFor` and its callers: `server.cpp:517`
  (compile jobs), `:827`, `:836`.
- `--socket` preload (`main.cpp:566`): it preloads the single config it
  finds at the root.
- The file watcher globs (`server.cpp:1080`): `**/*.f` already covers
  `*.svlsp.f`, but a new manifest name would need adding.
- `docs/usage.md` "Root" section and the editor root-marker lists, which
  name the five files.

**Decisions.**
- **D1: which files count as configs.**
  - (a) Glob `*.svlsp.f` and `*.svlsp.json` at each level, alongside
    the five fixed names.
  - (b) Only an explicit list: a root `.svlsp.json` with a `projects`
    array naming each sub-config.
  - (c) Both.

  (a) needs no new manifest and is self-describing. (b) is explicit, and
  it avoids picking up stray `*.f` files that aren't svlsp projects.
  **Leaning (a)**, since the `.svlsp.f` suffix is already svlsp-specific.
- **D2: which project a file belongs to when a level has several.**
  - (a) The project whose resolved file set contains it (explicit files,
    plus `-y`/`-v` resolution and `` `include ``s once compiled).
  - (b) A per-project `owns`/directory glob in the config.
  - (c) Ask the user once and remember the answer (per workspace state).

  (a) requires parsing every candidate config before the first file can
  be served, and include-only files are known only after a compile. It
  needs a fallback for a file no project lists, see D3.
- **D3: a file in several projects, or in none.** Shared RTL
  (`common/`) is listed by every project.
  - (a) First config in a fixed order (alphabetical, or the order in
    D1(b)'s list).
  - (b) Most recently active project: the one the user last opened a
    file of.
  - (c) Serve it from every project that contains it, merging hover and
    definition results and de-duplicating diagnostics.
  - (d) A user-pinned default (`initializationOptions.svlsp.defaultProject`).

  (c) is the most correct, but every request path assumes one project
  per file today. (b) is cheap, but results then depend on history. A
  file in no project goes to the default (D3(d)) or to today's
  single-file mode.
- **D4: switching the active project explicitly.** Should there be an
  `svlsp.selectProject` command (with a status/progress notice naming
  the active project) for D3(b)/(d)? This is useful even if D2(a) is
  chosen, for shared files.
- **D5: `--socket` and preload.** One daemon per root today, preloading
  one config. Either preload every config found at the root (memory: each
  is a `--build-db` child, run sequentially), or preload none and load
  lazily on the first file. **Leaning:** preload all, sequentially, since
  the DBs are cached and the cost is paid once.

**Steps** (sketch, to be fixed once D1-D5 are decided).
- **S1.** Discovery returns all candidate configs at the nearest level
  that has any, not the first match (`discoverConfigPaths`).
- **S2.** When there is more than one candidate, `configPathFor` picks
  among them per D2/D3. A file→project cache is invalidated when a
  config, or a project's file set, changes.
- **S3.** Each caller listed above goes through the new rule; the socket
  preload follows D5.
- **S4.** D4's command, if chosen.
- **S5.** `docs/usage.md`: the new names, the ownership rule, and the
  editor root markers (which then need a glob, or `.git`).

**Tests.** Registry unit tests: two `*.svlsp.f` in one directory, a file
in each, a file in both, a file in neither; precedence against a fixed
`.svlsp.f` at the same level and against a config in a nearer
sub-directory (nearer still wins). An LSP test: definition from
`cpu/a.sv` and `soc/b.sv` resolves within each one's own project.

**Performance.** D2(a) parses every candidate filelist at the level
before the first answer. Filelists are cheap to parse, but `-y`
resolution isn't. Measure on a repo with ~5 projects; the per-file
ownership lookup must stay a map hit after the first call.

---

### 6.72 Covergroup `option` and `type_option` Members (LRM 19.7, Tables 19-1 to 19-4)

**Status:** S1-S6 done 2026-12-18 (decisions D1-D3 taken the same day:
the recommendations). Not done: S3's last bullet (completing `0`/`1` as
a `bit` option's value), and completion after a spaced dot
(`option . m`) -- `dotCompletionContext` reads no spaced dot for any
receiver; the spaced form parses and is checked.
- S1: `coverage_option : IDENTIFIER '.' member_identifier '=' expression`;
  the head is checked by S5. sv-tests: 0 regressions under LL and SLL
  (1007 / 1004 files pass both). `walk_dump` identical on all of UVM
  and ibex (0 errors). Parse time (`grammar_profile --sll --repeat 3`,
  cold / warm): UVM 1.67 / 0.26 s before, 1.68 / 0.26 s after; ibex
  (113 units, 1.5 M tokens, 21 more) 3.95-3.98 / 0.44-0.45 s before,
  3.99-4.03 / 0.44-0.46 s after.
- S2: `src/compiler/sv_coverage_options.h` -- the tables (name, type,
  default, levels, definition-only, description) and the resolver-only
  receiver tag `$cov_option/<level>/<d|p>` / `$cov_type_option/...`.
- S3: completion by level in a definition (`coverageLevelAt`, text
  only, in `block_context`), and through `inst.`, `inst.cp.`,
  `inst[0].`, `T::`, `T::cp::` without the definition-only members;
  `option`/`type_option` among a covergroup's bare names and after
  `inst.` / `inst.cp.` (with Table 19-5's coverpoint methods). A
  variable of a covergroup type now resolves to the Covergroup row
  (owner), not the bare `$covergroup` tag.
- S4: hover on a member (type, default, levels, definition-only, the
  LRM text) and on `option`/`type_option`; definition and hover give
  nothing for a member (no name-only fallback to an unrelated
  `weight`).
- S5: the walker's `coverage` check (code and diagnostics source
  `coverage`, carried through the parse worker in `ParseError::code`):
  bad head, unknown member, wrong level, set twice in one covergroup /
  coverpoint / cross, a definition-only member assigned procedurally
  (`x.option.per_instance = ...`, by the name alone).
- S6: `Coverpoint` / `Cross` rows (no schema change: a new build resets
  every file); ibex has 158 of them.
- Tests: parser (LL and SLL), listener (rows, the LRM's own examples
  clean, every S5 message), `test_coverage_options.cpp` (level scan,
  completion at each level and procedurally, hover, definition, the
  check's source through a cached recompile), Emacs `test_87` (4).
  Unit 1504 cases (debug); UVM corpus 4445 / 38; `make perf-check`
  small, uvm and uvm_src: no regression (uvm_src first diagnostics
  4469 -> 4511 ms, within noise).
- Perf fix (80d4bf3), found by the full suite after §6.74: S3's
  `coverageRowForQualifier` ran a scope-chain lookup of every `A::B`
  qualifier to ask whether `A` is a covergroup. gen_tb (same machine,
  960f5a2 vs 89f1552): documentHighlight 0.6 -> 8.3 ms, signatureHelp on
  `type_id::create(` 5.4 -> 10.9 ms; uvm, small and uvm_src didn't show
  it. An indexed `findSymbolsByName` check now gates the lookup: back to
  0.6 / 5.4 ms. Bisected: §6.73 and §6.74 add nothing measurable.

**What a user wants.** `option.` and `type_option.` inside a
covergroup, coverpoint or cross (and `cg_inst.option.`,
`cg_inst.cp.option.`, `cg_t::type_option.` in procedural code) behave
like any other member: they parse, complete, hover, take signature/doc
text from the LRM, and a wrong member or a member at the wrong level is
reported.

**The LRM's members.**

*Instance options* (Table 19-1, `option.<m> = expression`), with the
levels each is allowed at (Table 19-2):

| Member | Type | Default | covergroup | coverpoint | cross |
|---|---|---|---|---|---|
| `name` | string | unique name | yes | no | no |
| `weight` | int (non-negative) | 1 | yes | yes | yes |
| `goal` | int | 100 | yes | yes | yes |
| `comment` | string | `""` | yes | yes | yes |
| `at_least` | int | 1 | yes (default for coverpoints and crosses) | yes | yes |
| `auto_bin_max` | int | 64 | yes (default for coverpoints) | yes | no |
| `cross_num_print_missing` | int | 0 | yes (default for crosses) | no | yes |
| `detect_overlap` | bit | 0 | yes (default for coverpoints) | yes | no |
| `per_instance` | bit | 0 | yes | no | no |
| `get_inst_coverage` | bit | 0 | yes | no | no |

*Type options* (Table 19-3, `type_option.<m> = constant_expression`),
levels from Table 19-4:

| Member | Type | Default | covergroup | coverpoint | cross |
|---|---|---|---|---|---|
| `weight` | int (constant) | 1 | yes | yes | yes |
| `goal` | int (constant) | 100 | yes | yes | yes |
| `comment` | string literal | `""` | yes | yes | yes |
| `strobe` | bit | 0 | yes | no | no |
| `merge_instances` | bit | 0 | yes | no | no |
| `distribute_first` | bit | 0 | yes | no | no |

*Where each may be set* (19.7, 19.7.1):
- Setting the same option twice in one covergroup definition is an
  error.
- `per_instance` and `get_inst_coverage` only in the definition;
  `auto_bin_max` and `detect_overlap` only in the covergroup or
  coverpoint definition. Other instance options may also be assigned
  procedurally (`g1.option.comment = ...;`, `g1.a.option.weight = 3;`).
- `strobe` only in the definition. Other type options may be assigned
  procedurally, through the type: `gc::type_option.comment = ...;`,
  `gc::a::type_option.weight = 3;`.
- A type option's right-hand side in the definition is a constant
  expression (`type_option.weight = w;` with `w` a covergroup argument
  is an error).

**What happens today** (checked 2026-12-18 with `svlsp --lint` on a
scratch file):
- The grammar has `'option.'` and `'type_option.'` as single literal
  tokens (`grammar/Sv.g4:1533`). So:
  - `option . comment = "x";` (spaces around the dot) is a syntax
    error.
  - `gi.option.comment = "c";`, `gi.a.option.weight = 3;` and
    `g1::type_option.comment = "t";` in procedural code are syntax
    errors.
  - A user variable named `option` breaks: `s_t option; initial
    option.x = 1;` is a syntax error, since `option.` lexes as the
    covergroup token.
  - A `type_option.` line at covergroup level makes the following
    `a : coverpoint ... { option.auto_bin_max = 8; }` fail to parse too
    (cascade).
- No `option`/`type_option` knowledge anywhere else: no completion
  after `option.`, no hover, and `option.bogus = 1;` is accepted.
- Coverpoints and crosses aren't recorded (a Covergroup row is a leaf,
  `parse_record.h:49`), so `cg.cp.` and `cg.cp.option.` have nothing to
  resolve against. `COVERGROUP_METHODS` (§6.70 S5) only covers the
  covergroup level.

**Steps** (each ships alone, in this order).
- **S1. Grammar.** Drop the `'option.'`/`'type_option.'` tokens:
  `coverage_option : 'option' '.' member_identifier '=' expression |
  'type_option' '.' member_identifier '=' constant_expression`, with
  `option`/`type_option` as plain identifiers (they are not LRM
  keywords). Procedural access then parses as an ordinary hierarchical
  or class-scoped reference. Check the SLL/ambiguity profile
  (`build/grammar_profile`) on the UVM corpus, since a covergroup item
  starting with an identifier now overlaps `cover_point`'s optional
  `data_type_or_implicit`.
- **S2. A built-in member table.** `COVERAGE_OPTION_MEMBERS` and
  `COVERAGE_TYPE_OPTION_MEMBERS` in `sv_builtin_methods.h` (or a new
  `sv_coverage_options.h`): name, type, default, allowed levels
  (covergroup/coverpoint/cross bitmask), "definition only" flag, and
  the LRM description text for hover. One table drives S3-S5.
- **S3. Completion.**
  - `option.` / `type_option.` inside a covergroup body, a coverpoint's
    `{ }` or a cross body: the members allowed at that level (block
    scanner gives the level).
  - `cg_inst.option.` / `cg_inst.cp.option.` / `cg_t::type_option.`
    procedurally: the members allowed at that level, minus the
    definition-only ones.
  - `option` and `type_option` themselves after `cg_inst.` (alongside
    `COVERGROUP_METHODS`) and as identifiers inside a covergroup body.
  - The value of a `bit` option completes `0`/`1`.
- **S4. Hover.** On the member: `**Coverage option** `option.weight`
  → `int`, default 1, allowed at covergroup/coverpoint/cross`, then the
  LRM description. On `option`/`type_option`: what the member is
  (19.7 / 19.7.1). Signature help isn't needed (assignments, not calls).
- **S5. Diagnostics** (cross-file check pass, not lint rules; error
  unless noted):
  - Unknown member: `option.bogus` -- "'bogus' is not a coverage
    option".
  - Wrong level: `option.auto_bin_max` in a cross, `option.name` in a
    coverpoint, `type_option.strobe` in a coverpoint.
  - The same option set twice in one covergroup definition (same level
    and same coverpoint/cross).
  - A definition-only option assigned procedurally (`gi.option.per_instance
    = 1;`).
  - See D2 for the `type_option` constant-expression check.
- **S6. Coverpoints and crosses as rows** (needed for `cg.cp.` and
  `cg.cp.option.`). A labelled coverpoint/cross becomes a row under the
  covergroup (new kinds `Coverpoint`, `Cross`; a schema bump). They
  then get document symbols, hover, definition and `cg.cp.`
  completion (`get_coverage`, `get_inst_coverage`, `start`, `stop` --
  Table 19-5's coverpoint/cross column -- plus `option`/`type_option`).
  See D3.

**Decisions** (taken 2026-12-18: the recommendations).
- **D1: member table form.** (a) Static C++ table (like
  `COVERGROUP_METHODS`). (b) Parse a built-in SV stub declaring
  `option`/`type_option` as structs (what some simulators show). (a)
  carries levels and definition-only flags that a struct can't.
  **Decided: (a).**
- **D2: the constant-expression check on `type_option`.** (a) Skip. (b)
  Flag a right-hand side that names a covergroup argument or a
  non-parameter variable. (b) needs the resolver on the expression.
  **Decided: (a)**; (b) later if asked.
- **D3: S6 scope.** An unlabelled coverpoint (`coverpoint a_var;`) is
  named after its variable (19.5: "If the label is omitted and the
  coverage point is associated with a single variable, then the
  variable name becomes the name of the coverage point"; a generated
  name "cannot be used within the language"). An unlabelled cross has
  no name usable from outside. (a) Rows for labelled ones only. (b)
  Also an unlabelled coverpoint on a simple identifier, named after it.
  **Decided: (b)**, matching the LRM.

**Tests.**
- Parser (`test_sv_parser.cpp`): `option . x = 1;`, `gi.option.comment =
  "c";`, `gi.a.option.weight = 3;`, `g1::type_option.comment = "t";`,
  `g1::a::type_option.weight = 3;`, a struct variable named `option`.
  All parse with no diagnostics.
- Completion (`test_completion_scope.cpp`): at each of the three levels,
  for `option.` and `type_option.`, the exact member set of Tables 19-2
  and 19-4; procedural `gi.option.` without `per_instance`/
  `get_inst_coverage`.
- Hover on `option.at_least`, `type_option.merge_instances`.
- Diagnostics: one case per S5 bullet, and the LRM's own 19.7 and 19.7.1
  examples give none.
- UVM corpus: no new syntax errors, ambiguity count no worse.

**Performance.** Table lookups only; S1's grammar change is the risk.
Measure parse time on the UVM corpus before and after.

---

### 6.73 Functions Without a Return Type (LRM 13.4)

**Status:** S1-S4 done 2026-12-19 (decisions D1, D2 and the S2 note
taken 2026-12-18: the recommendations; D2's warning stays off).
- S1: `isImplicitReturnType` / `implicitReturnType` (`symbol_utils`);
  `displayDetail` shows `logic`, `logic [7:0]`, `logic signed [3:0]` --
  hover, completion details and document symbols read it; the resolver
  types a call's value the same way. Stored details unchanged (D1(b)).
  Signature help's label never shows a return type, so it has nothing
  to change.
- S2: hover adds " (implicit return type, LRM 13.4)".
- S3: the walker's `return` check (source and code `return`, beside
  §6.72's `coverage`): `return;` in a non-void function, a value in a
  void function, a task or a constructor; a randsequence's `return` is
  not checked. UVM `--lint`: 0 diagnostics; ibex: 0 errors.
- S4: hover on the function's name inside its own body, not called,
  adds "here: the function's return value variable (LRM 13.4.1)"; it
  already resolved to the function.
- Tests: listener (every message, the LRM's 13.4 / 13.4.1 examples
  clean), `displayDetail`, hover (three implicit forms, a written type,
  the return variable), the controller storing `return` through a
  cached recompile, Emacs `test_88` (2). Unit 1509 cases (debug); UVM
  corpus 4445 / 38; `make perf-check` small, uvm and uvm_src: no
  regression.

**The question.** Is `function f(int x); ... endfunction` (no return
type) legal, and what does it return? The guess was that the return
type follows the `return` statement's expression, or `void` if there is
no `return`.

**What the LRM says.** Legal, but the type is not inferred.
- Syntax 13-2: `function_data_type_or_implicit ::= data_type_or_void |
  implicit_data_type`. The implicit form is only signing and packed
  dimensions (`function signed [7:0] f`, `function [15:0] f`), and it
  may be empty.
- 13.4: "When the implicit syntax is used, the return type is the same
  as if the implicit syntax had been immediately preceded by the
  `logic` keyword. In particular, the implicit syntax can be empty, in
  which case the return type is a logic scalar."
- So `function f(...)` returns `logic` (1 bit), `function [15:0] f`
  returns `logic [15:0]`, `function signed [3:0] f` returns `logic
  signed [3:0]`. It is never `void` unless written `void`, and the
  `return` expression doesn't change it (the value is converted to the
  return type, as in an assignment).
- 13.4.1: a non-void function has an implicit variable named after the
  function, of the return type; assigning to it sets the return value.
  A `return` in a non-void function shall have an expression. With no
  statements at all, the function returns the implicit variable's
  current value. Calling a non-void function as a statement is legal
  but warns (cast to `void` to silence it).
- Class methods use the same rule (`class_method` → `function_declaration`),
  except `new`, which has no return type at all (8.7).

**What happens today.**
- It parses (checked with `svlsp --lint`: no diagnostic for
  `function f1(int x); return x; endfunction` or `function [7:0] f2`).
- The tree walker stores the written text as the return type
  (`sv_tree_walker.cpp:756`): `""` for an empty implicit type,
  `"[7:0]"` for `function [7:0] f2`, `"signed[3:0]"` (getText drops the
  space).
- Hover, signature help and completion show what was written: `f1(int
  x)` with no type, `[7:0] f2(int x)`. Receiver typing through
  a call (`f().`, `symbol_resolution.cpp`) sees `""` and gives up, where
  `logic` would at least say "not a class".
- No checks on `return` (a bare `return;` in a non-void function, or
  `return expr;` in a `void` one, is accepted).

**Steps.**
- **S1. Show the implicit return type** (per D1(b), at read time).
  `displayDetail` (and whatever hover, signature help, completion and
  call-receiver typing read) turns a Function's implicit detail into
  `logic` + signing + packed dimensions, spaced like other details
  (`logic`, `logic [7:0]`, `logic signed [3:0]`). Implicit means the
  stored detail is empty or starts with `[`, `signed` or `unsigned`.
  Leave `new` untouched. No stored change and no schema bump; at the
  next schema bump the walker stores the normalised type instead.
- **S2. Hover note** (decided 2026-12-18: yes). For an implicit type,
  hover adds "(implicit)" so the user can tell it wasn't written:
  `**Function** `logic f1(int x)` (implicit return type, 13.4)`.
- **S3. Diagnostics** (cross-file/semantic pass; error unless noted):
  - `return;` with no expression in a non-void function (13.4.1).
  - `return expr;` in a `void` function or a task.
  - (warning, D2) A non-void function with no `return` and no assignment
    to its name: it returns the implicit variable's initial value, which
    is legal but almost always a mistake.
- **S4. Implicit variable.** Definition/hover on `f2` inside `f2`'s
  body (`f2 = x;`) resolves to the function and says it is the return
  variable; it currently resolves to the function row by name, check
  that it isn't flagged or mis-resolved in a class method.

**Decisions** (taken 2026-12-18: the recommendations).
- **D1: old DBs.** (a) Bump the schema so every DB recompiles. (b) Apply
  the rule at read time (`displayDetail`) for a Function whose detail is
  empty or starts with `[`/`signed`/`unsigned`, no stored change. (b) is
  cheaper and needs no rebuild. **Decided: (b)**, then (a) at the next
  schema bump anyway.
- **D2: the "no return value" warning.** (a) Off. (b) A warning. (c) A
  hint. It needs statement-level analysis the DB doesn't have (§6.50
  "Later"). **Decided: (a)** until that linter exists.

**Tests.** Listener: `function f`, `function [7:0] f`, `function
signed [3:0] f`, `function void f`, `function int f`, a class method
`function m();`, `function new();`. Hover and signature help text for
each. Diagnostics: `return;` in `function f`, `return 1;` in `function
void f` and in a task; none for the LRM's 13.4/13.4.1 examples.

**Performance.** None measurable (string rewrite per function row).

---

### 6.74 `bind`: Names in the Bound Instance Resolve in the Target Scope (LRM 23.11)

**Status:** S1-S3, S5 and S6 done 2026-12-19; S4 and S7 skipped (nothing
to build on yet). Decisions D1-D3 taken 2026-12-18 (the recommendations).
- S1: `BindRecord` (walker `enterBind_directive`, through the parse
  worker), the `binds` table (schema v30: target, instance form, the
  `: u1, u2` list, bound type and instance name, the directive's span).
  A module-name target owns the bound Instance row (`pushIdInScope`);
  an instance-path target keeps it where the bind is written.
- S2/S3: `SymbolDatabase::bindTargetUnit` (a module / interface /
  program, else an instance path followed through the instances'
  types, from a top-level unit or the bind's scope; library DBs too).
  The resolver's bare lookups (`resolveAt` step 4, `receiverType`'s
  head) in a bind's span use the target's end -- the start of the
  `endmodule` line, or before its end for a one-line target -- and
  drop `$unit` rows; the target, a listed instance and the bound type
  stay the bind's own. Completion after the directive's first `(`
  lists the target's names (`bindTargetAt`). Definition, hover,
  signature help, document highlight, references and rename follow.
  The declared-type check (§6.21) looks a bind's parameter value up in
  the target too (ibex's `#(.PMPEnable(PMPEnable))` had 3 warnings).
- S4 skipped: there is no `.*` navigation to extend.
- S5: references and rename needed nothing more (they resolve every
  hit).
- S6: `CompilationController::refreshBindDiagnostics`, source and code
  `bind`: unknown target (Warning), a name the target declares or
  another bind adds (Error), a module/program into an interface
  (Error). All binds are rechecked on every commit (a project has few)
  and in `refreshDeferred` after a load; a file whose rows changed is
  republished. Held back while indexing, like `library`. The
  "undeclared connection name" check is skipped (no general undeclared
  check exists).
- S7 skipped: there is no design-hierarchy view yet; the bound Instance
  row under the target is what one would read.
- Tests: listener (module, list and path targets; the Instance row's
  scope), `test_bind.cpp` (storage, definition incl. the target's
  wildcard import, its port, a one-line instance-path target and no
  `$unit`; hover; completion in port and parameter connections;
  references; the checks and their refresh; the type check), the v30
  migration, Emacs `test_89` (2). Unit 1518 cases (debug).
- ibex `--lint`: 9 -> 6 warnings (the bind's three parameter values),
  no `bind` diagnostics (both binds' targets known, names new).
- Performance: a request outside a file with a bind costs a set lookup
  (`bindFiles`, cached until a bind or file changes); a commit with no
  bind and no stored `bind` row skips the check. ibex, the same binary
  with and without `core_ibex_fcov_bind.sv` (`lsp_perf.py`, 10 runs):
  references on `PMPEnable` 21.2 -> 22.3 ms p50 (7 hits, the bind's
  among them, vs 6); `instr_valid_id` 17.9 / 18.1 ms; hover, completion
  and edit -> diagnostics unchanged. `make perf-check` small, uvm and
  uvm_src: no regression.
- Full suite after the §6.72 perf fix (80d4bf3, release, AC): small,
  uvm, uvm_src, gen_tb and uvm_src_db no regression; refresh gen / uvm
  every step "same as a fresh build". Baselines refreshed at 80d4bf3:
  `gen_tb`, `uvm_src_db`, `refresh_gen`, `refresh_uvm` (the old ones
  were from 43832fa, §6.34 S5, and flagged unrelated drift). New numbers:

  | Measure | Old baseline | 80d4bf3 |
  |---|---|---|
  | gen_tb open -> first diagnostics | 1.8 s | 0.39 s |
  | gen_tb open -> indexed | 10.9 s | 5.1 s |
  | gen_tb signatureHelp p90 | 7.5 ms | 5.4 ms |
  | gen_tb documentHighlight p90 | (no row) | 0.6 ms |
  | gen_tb references (across units) p90 | 48.0 ms | 31.1 ms |
  | gen_tb edit -> diagnostics p90 | 433 ms | 441 ms |
  | uvm_src_db open -> first diagnostics | 100 s | 4.7 s |
  | uvm_src_db references get_name p90 | 382 ms | 291 ms |
  | uvm_src_db edit -> diagnostics p90 | 622 ms | 583 ms |
  | uvm_src_db peak / end RSS | 2956 / 57 MB | 395 / 395 MB |
  | refresh gen: full / edit / switch | 8.4 / 1.9 / 5.0 s | 4.6 / 0.5 / 2.5 s |
  | refresh uvm: full / edit / switch | 98.6 / 98.4 / 96.3 s | 4.7 / 5.0 / 5.4 s |

  Timings on battery run about 3x slower on this machine: measure on AC.

**What the LRM says** (23.11).
- `bind target_module inst_type inst_name (ports);` inserts the
  instance into every instance of `target_module` (or only the listed
  ones with `bind m : u1, u2 ...`, or one instance with
  `bind top.u1 ...`).
- "All actual ports and parameters in the bind_instantiation refer to
  objects from the viewpoint of the bind_target_instance": `.a(sig)`
  means `sig` in the target module, not in the scope the `bind` is
  written in ("completely distinct from any objects named a, b, and c
  that are visible in the scope that contains the bind directive").
- The effect is as if the instance were written at the very end of the
  target scope: its declarations and its imports (including wildcard
  import candidates already imported there) are visible; `$unit`
  declarations are not; a `bind` can't cause a wildcard import.
- `.*` connects by name from the target scope.
- Type names used to override type parameters must be visible in both
  the bind's scope and the target scope.
- The bound instance name must not clash with names in the target's
  module namespace (including names added by other binds).
- `bind` may appear in a module, an interface, or the compilation unit.
- Binding an interface target allows only an interface or checker
  instantiation.

**What happens today.**
- The tree walker has no `bind_directive` handling. The nested
  `module_instantiation` goes through `recordInstantiations`
  (`sv_tree_walker.cpp:2284`), so the Instance row is put in the scope
  the `bind` is written in (often `$unit` or a `*_bind` module), not in
  the target module.
- Identifiers in the port and parameter connections are resolved from
  the cursor's position, i.e. the bind's own scope. So definition,
  hover, references and completion on `.a(sig)` look for `sig` in the
  bind file's scope and miss the target's `sig` (or find an unrelated
  one of the same name).
- References to a target signal don't include its uses in a bind.
- `bind` was listed out of scope in §6.30; §6.39 G3 fixed its parsing.

**Steps** (each ships alone, in this order).
- **S1. Record the bind.** In `enterBind_directive`, record the target
  (scope name, or the hierarchical instance path, plus the instance
  list) with the instantiation. Either a new `binds` table (bind file
  and line, target module, target instances, instance name, type), or a
  `bind_target` column on the Instance row (see D1). The Instance row's
  scope becomes the target module, so `u_tgt.inst_name` and document
  symbols of the target know it; the bind file keeps a reference to it.
- **S2. Resolution scope for connections.** When the cursor is inside a
  bind's port or parameter list, the resolver uses the target module's
  scope (its declarations, its imports, then the normal fallbacks other
  than `$unit`) instead of the bind's scope. Covers definition, hover,
  references, completion, signature help (a function call in a
  connection: `f1({v1, 1'b0}, v2)` in the LRM's example) and document
  highlight.
- **S3. Instance targets.** `bind top.u_cpu ...` and `bind cpu : cpu1,
  cpu2 ...`: resolve the instance path to its module type (instances
  are recorded with their type), then as S2. With several listed
  instances they share one module type, so one scope.
- **S4. `.*`.** Hover/definition on the bound type's ports that `.*`
  connects show the target signal of the same name, if one exists
  (implicit connections are otherwise not navigable; skip if no
  existing `.*` support is there to reuse).
- **S5. References and rename.** A target signal's references include
  the connections in every bind into its module, and rename edits them.
- **S6. Diagnostics.**
  - A bind target that names no known module, interface or instance
    (warning, like an unresolved instantiation; library-aware as in
    a7b2f6f).
  - A connection name that isn't declared in the target scope (only if
    the general "undeclared identifier" check exists by then; otherwise
    skip).
  - An instance name clashing with a name in the target module (error,
    23.11).
  - Interface target with a module/program instantiation (error,
    footnote 4 of Syntax 23-9).
- **S7. Design hierarchy views.** Bind targets as edges (noted as
  missing in the hierarchy page section): the bound instance shows under
  the target module.

**Decisions** (taken 2026-12-18: the recommendations).
- **D1: storage.** (a) A `binds` table. (b) Columns on the Instance row
  (`bind_target`, `bind_instances`). (a) keeps the bind's own location
  and the target separate, and one bind with several target instances
  is one row. **Decided: (a)**, with the Instance row placed under
  the target module and pointing back to its bind.
- **D2: target in another unit or a library DB.** The target is usually
  in RTL, the bind in the testbench. Resolution has to search the whole
  project and attached library DBs for the target module, the same way
  instantiation resolution does. **Decided:** a target found in no DB
  falls back to today's behaviour (bind scope) and S6 reports the
  warning.
- **D3: parameterized targets / generate blocks.** A target with
  several specializations or a signal declared inside a generate block
  of the target: (a) use the module's declarations ignoring generate
  conditions (as elsewhere), (b) only the top level. **Decided: (a)**,
  matching how other module-scope lookups treat generate blocks.

**Tests.**
- Listener: `bind m chk u(.a(x));` at `$unit`, inside a module, with an
  instance list, and with a hierarchical target; the recorded target and
  scope.
- LSP: target module `m` with `logic sig;`, a bind file whose own scope
  also has a `sig`: definition on `sig` in `.a(sig)` goes to `m`'s;
  hover shows `m`'s type; completion in the connection lists `m`'s
  signals, not the bind scope's; references on `m.sig` include the bind
  connection; a target-package wildcard import is visible, a `$unit`
  declaration is not.
- Diagnostics: unknown target, name clash, interface target with a
  module instantiation.
- ibex corpus: `core_ibex_fcov_bind.sv`'s connections resolve into
  `ibex_core`.

**Performance.** One extra scope lookup when the cursor is inside a
bind; a bind lookup on references for a module-scope signal. Measure
references on a signal of a module with binds in the ibex corpus.

---

### 6.75 LL Type-or-Value Ties: Names an Expression and a Type Both Took

**Status:** done 2026-12-20. Asked for by the user: "do the §6.42 LL
type-or-value ties before S3" (§6.47: after S3 a grammar change that
needs a walker change spans two repos). §6.42's "not attempted" item.

**Measured first** (release, all of UVM preprocessed, LL, profiled):
prediction 3.05 s, of which these ties -- every LL fallback an ambiguity,
each one the parse already gave to the lower alternative:

| decision | share | ties | sample |
|---|---|---|---|
| `data_type` | 11.9% | 6947 | `uvm_hdl_data_t value`: class_type, `type_identifier packed_dimension*` and `ps_covergroup_identifier` all took a bare name |
| `system_tf_argument` | 8.5% | 1004 | `$bits(value)`: expression or data_type |
| `param_expression` | 6.2% | 874 | `#(uvm_object)`: expression or data_type |
| `class_new` | 5.5% | 172 | `new("name")`: the constructor call or `'new' expression` with a parenthesized expression |
| `constant_primary` | 2.2% | 99 | `UVM_STREAMBITS`: parameter, specparam, genvar, formal port, enum constant |
| `ps_parameter_identifier` | 1.0% | 99 | a bare name in both alternatives (zero generate blocks) |

The walker reads `data_type`'s alternatives (`class_type` /
`type_identifier`) and `param_expression`'s; it reads no
`system_tf_argument`, `class_new`, `constant_primary` or
`ps_parameter_identifier` structure. As in §6.42, taking the overlapping
inputs out of the higher alternative leaves every tree as it was.

**Change** (`grammar/Sv.g4`):
- `data_type`: the `type_identifier` alternative needs packed dimensions
  (`T [3:0]`, which class_type can't take); a name, `pkg::T`, `C::T` and
  `C #(X)::T` are class_type's. `ps_covergroup_identifier` dropped (a
  bare name class_type already took; the rule is gone, and the walker's
  dead branch in `bareTypeIdentifier`).
- `type_only_data_type`, new: the data types no expression also reads --
  the keyword types, struct/union/enum, `string`, `chandle`, `event`, a
  virtual interface, `type(...)` and `parameterized_class_type` (new: a
  class type whose last name has its `#(...)`, `C #(X)`, `A #(Y)::B
  #(X)`). It replaces `data_type` in `param_expression`,
  `constant_param_expression`, `system_tf_argument` and
  `type_reference`'s second alternative. A name there, even a class's,
  is the expression's, as the parse already had it.
- `class_new`: a shallow copy (`new src`, IEEE 1800-2017 8.12) takes
  `shallow_copy_source` -- a call, a name, `this`/`super`, `$unit::` /
  `local::` / class-scoped names -- never `( ... )`. No longer accepted:
  `new` followed by an arbitrary expression (`new a + b`).
- `constant_primary`: the specparam, genvar, formal-port and enum-constant
  alternatives are gone (each a name the `ps_parameter_identifier`
  alternative took first). `ps_parameter_identifier`'s generate-block
  alternative needs at least one block, and `p::x` is a one-segment
  class_scope as in `primary` (§6.42): only `$unit::` keeps its own.
- Walker: `recordTypeArg` reads `type_only_data_type` (a
  `parameterized_class_type` or a virtual interface is a type for certain,
  as before; everything else was already a `mintypmax_expression`);
  `recordTypeRef` takes a `Parameterized_class_typeContext` through the
  class-type code (`recordClassTypeRef`).

**Outcome** (paired, release, all of UVM): LL warm 1.82-2.07 ->
**0.80-0.87 s**, cold 3.08-3.66 -> 1.99-2.27 s (prediction 3.05 -> 1.84
s); SLL unchanged (cold 1.7-2.0 s, warm 0.29 s); a typo in the UVM unit
(two-stage parse and walk, `walk_dump`) 3.8-4.5 -> 3.05 s (after the
first class header) and 4.5-5.0 -> 3.5 s (line 80043).

**Left open** (LL on UVM after this): `expression`'s operator loop (22%,
7066 fallbacks, 349 ties: `a && f(x) != "*"`, an `==`/`!=` operand after
`&&` -- precedence, not type-or-value); `statement_else` (19%, 640
fallbacks: the dangling `else`, §6.39); `expression_or_cond_pattern`
(11%, SLL lookahead: `if (... matches ...)`); `ps_class_identifier` (2%,
755 ties: `uvm_pkg::C` as a package scope or a class `uvm_pkg` with a
nested `C` -- `interface_class_type` shares the rule and the walker reads
its `package_scope` in four places); the `MyClass x;` net/data tie at
module level (handoff's grammar quirks, by design).

**Verified:** `walk_dump` identical to the old grammar's (5723900) on all
of UVM (two-stage and LL), all 113 ibex files (preprocessed from
`.svlsp.json`, UVM on the include path; two-stage and LL) and two UVM
copies with a typo (two-stage and LL) -- 232 dumps, 0 differ;
`tools/sv_tests_compare.sh` 0 regressions under LL (1007 / 13) and SLL
(1004 / 16, the same files fail with both grammars); unit `[ll-ambiguity]`
"type-or-value names" (every narrowed form parses under LL and SLL, and
LL finds no tie in the 8 rules; the old grammar has ties in all of them);
unit 1514/1514 (release, and debug with ASan + UBSan), corpus 4445 / 38
(`build/release/corpus_2026-12-20.log`), Emacs 429/429, `make perf-check`
small / uvm no regression (a first run flagged incomingCalls p90 338 vs
256 ms; the rerun 276 ms, ok -- a DB query the parse doesn't touch).

### 6.76 LSP Feature Review (2026-12-20): Fallbacks, Shared Structures, Tests

**Status:** S1-S5 done 2026-12-21, with D1 and D3 as recommended and D2 (b)
(the user: "diagnostic should not guess. but if you have a file that is
unknown the hover and hints can do the guess"). S1's rule changed while it
was being done: see "Outcome". The review below is from 2026-12-20. It
answered a full review of the LSP features: what is missing, whether the
features use the same structures, how the fallbacks make them differ,
and whether every feature has tests. Two findings were bugs, both
confirmed with throwaway unit probes (since removed).

**Outcome (2026-12-21).**
- **Diagnostics never guess (checked, no change).** References' search
  isn't used by any check. The missing-argument check (`resolveCallees`)
  takes exact callees only. The type check (`checkTypeRefs`) reports
  what isn't in scope. Its name-only searches only stay quiet for a
  qualifier it can't follow, or add "declared in X" to a message. The
  import check's name search only adds that hint too.
- **S1 (rename).**
  - Rename and prepareRename refuse a target found only by its name.
    The error says it "could not be resolved here".
  - `ResolvedSymbol::declaredLater` / `proven()`: a bare name with no
    visible declaration whose declaration sits further down a scope
    around the use (a module's signal written in an `initial` above it,
    allowed by the declare-before-use rule) is no guess. Rename takes it,
    and `test_50`'s "a project symbol still renames" needs it.
  - **The rule changed while S1 was done.** Dropping every guessed use
    made `get_full_name`'s UVM rename skip 42 of its 709 uses: macro
    bodies (`OBJ.get_full_name()`, `RVALUE.`, `this.`), `with (item.)`
    iterators and a few locals. The rename would have been incomplete.
    Instead, a use goes with what go-to-definition takes it to:
    `Occurrence::exact` (what rename edits) is set when the target is
    `proven()` and the use is proven or its guess is in the target's
    override family. `pa`'s rename takes `h.pcnt` when definition on it
    lands on `pa::pcnt`, and `pb`'s rename then doesn't. The corpus's
    "rename edits every reference" holds again (709 = 709).
- **S2 (built-in receivers).** `isBuiltinType` (`symbol_utils`): a `$`
  tag, a built-in class (`mailbox`, `semaphore`, `process`), or a scalar,
  string or event keyword. The resolver's member step gives nullopt for
  such a receiver, never `fallback`.
- **S3 (built-in members).**
  - `builtinMemberAt` / `builtinMemberParams` (`symbol_resolution`): a
    built-in type's member, or a class's randomize-family method the
    class chain doesn't declare.
  - Hover shows "**Method** `insert(index, item)` built in, of *queue*",
    and `$name` from `sv_system_tasks.h` ("**System task**").
  - Signature help for `x.m(` on a built-in type; inlay hints too, via
    `formalsOfCall`.
- **D2 (b).** `SignatureHelpProvider::guessCallee` is signature help's
  one name-only guess (a bare, unresolved call). `formalsOfCall` gives
  inlay hints the same answer. A qualified or dotted call that can't be
  followed gets no guess in either.
- **D3 (a).** Code lens counts overriding bodies only (`endLine > 0`), as
  implementation lists them.
- **S4.** `ServerState` reads `workspace.{semanticTokens,inlayHint,codeLens}
  .refreshSupport`. `LanguageServer::requestViewRefresh` sends the
  supported refresh requests, coalesced by `m_viewRefreshDebouncer`
  (200 ms), after a committed compile outside a load and once at a
  load's end. lsp-mode advertises the code-lens refresh by default, the
  semantic-tokens one only with `lsp-semantic-tokens-honor-refresh-requests`,
  and never the inlay-hint one.
- **S5.** `src/lsp/cancellation.{h,cpp}`: a thread-local token
  (`cancellation::Scope`, `throwIfRequested`).
  - `LanguageServer::answerCancellable` runs references, rename,
    incomingCalls and workspace/symbol on their own thread under a
    token. Before, they ran on the message thread, so a cancel couldn't
    even be read.
  - `$/cancelRequest` sets the token. `findOccurrences` checks it per
    file and incomingCalls per occurrence, and the request answers
    `RequestCancelled` (-32800). lsp-framework is unchanged.
- **Tests.**
  - Unit: `test_fallback_consistency.cpp`, 13 cases covering every
    probe shape and each feature's guess rule: rename refusal and its
    definition rule, declared-later, references and highlight, hover and
    definition, call/type hierarchy and implementation on a guess,
    built-in hover / definition / references / rename / signature help
    / inlay hints, `builtinMemberParams`, the unimported call across
    hover / signature help / inlay hints / the missing-argument check, a
    qualified or dotted call with no guess, code lens against
    implementation, cancellation of the search.
  - Server: `test_server_debounce.cpp` "$/cancelRequest answers a pending
    references request RequestCancelled" (the compile held by a
    `SourceGate`) and the refresh requests with and without the
    capabilities; 15 runs, no flake.
  - Emacs: `test_90_fallbacks.sh` (9 cases, `svlsp.refresh` among them,
    and the code-lens refresh through lsp-mode).
- **Verified.** Unit 1295/1295 (debug; release too); corpus 38/38,
  4445 assertions (`build/release/corpus_2026-12-21.log`); Emacs 438/438
  with test_90 then reworded and rerun 9/9; `make perf-check` no
  regression (inlayHint on the testbench 13.4 vs 9.0 ms, within the
  rule: the guess's name query for unresolved bare calls).

**What is answered.** 33 requests, plus `executeCommand` (`svlsp.refresh`,
`svlsp.waitForIndexing`, `svlsp.showImplementations`), `willRenameFiles`,
`didChangeWatchedFiles`, pushed diagnostics, and lsp-treemacs's
pre-3.17 `textDocument/typeHierarchy`. The earlier review's "not
planned" list still holds. Missing beyond that list:
- `$/cancelRequest` is ignored: `third_party/lsp-framework` has no
  handling for it, so a slow references search or incomingCalls can't
  be cancelled.
- No `workspace/semanticTokens/refresh`, `inlayHint/refresh` or
  `codeLens/refresh`. Tokens, hints and lenses stay as computed until
  the buffer is edited, even after indexing finishes or another file
  changes.
- Left open on purpose: §6.63 S2/S3 (semantic tokens for uses, not just
  declarations) and §6.64 S2 (reference-count lenses).
- No hover for a system task (`$display`) or a built-in method
  (`s.len()`), though signature help has the `$` table
  (`sv_system_tasks.h`) and completion has the method tables
  (`sv_builtin_methods.h`). No signature help for a built-in method
  call (`q.push_back(`).

**One resolver, three answers to "not understood".**
`resolveSymbolAt` returns `exact = false` (`Resolver::fallback`, the
best same-named row anywhere) when it can't follow a qualifier, a
receiver or a bare name (`symbol_resolution.cpp:1561-1666`). Each
feature then takes one of three positions:

| Feature | Entry point | A non-exact result |
|---|---|---|
| hover, definition, declaration, typeDefinition, implementation | `resolveSymbolAt` (+ `typeDefinitionOf`, `implementationsOf`) | used as if exact (by design, §6.26 / declare-before-use follow-up) |
| prepareCallHierarchy, outgoingCalls, prepareTypeHierarchy | `resolveSymbolAt` / `resolveSymbolsAt` | used |
| references, documentHighlight, rename, incomingCalls | `findOccurrences` | target: used; a hit: kept, and the override-family filter skipped (it runs only when both are exact) |
| prepareRename | `libraryDeclarationAt` | not checked |
| signature help | `resolveCallName` | refused, then its **own** name-only fallback for an unqualified call (`findSymbolsByName` + `hasSignature` + `pickBestSymbol`, `signature_help.cpp:443-447`) |
| inlay hints | `formalsOfCallee` | refused, no fallback |
| missing-argument check | `resolveCallees` | refused (as its header comment and handoff say) |
| completion | `dotCompletionContext` + `resolveReceiverType`, `findSymbolsVisibleAt` | no name fallback; an unknown receiver gives nothing |
| code lens | `allSubclasses` + a name query in subclass scopes | n/a; counts a subclass's prototype too, where implementation lists bodies only |
| semantic tokens, folding, selection, linked editing, document links | the file's rows / text scanners | no resolution |

Example (probe): with `qf` declared in a package that isn't imported,
`n = qf(1, 2);` gets a hover and definition for `qp::qf`, signature help
for `qp::qf`, no inlay hints, and no missing-argument check. That is
four features giving three different answers for one call.

**Bug 1: rename goes through the name-only fallback.**
`findOccurrences` keeps non-exact hits, and rename applies every hit:
- Renaming from `h.pcnt`, where `h`'s type is unknown, renames the
  unrelated `pa.pcnt` and `pb.pcnt` and their declarations.
- Renaming `pa`'s own `pcnt` declaration also edits the guessed
  `h.pcnt`.
- Renaming `qbag::size` (a class method) edits `q.size()` on an
  `int q[$]` (Bug 2's fallback seen from the other side).

`prepareRename` lets all three through. None of the rename or
references tests has a non-exact target or hit.

**Bug 2: a built-in receiver falls back by name.** On `q.size()` with
`int q[$]`, hover and definition land on an unrelated
`qbag::size`. `receiverType` understands `q` (builtin
`$queue:int`, no owner), but `if (!type || !type->owner) return
fallback(word);` treats an understood built-in receiver as if nothing
was understood. Only an unresolvable type name should fall back. A
known built-in (`$`-tag, `string`, `mailbox`, `semaphore`, `process`,
`event`) has nothing to fall back to.

**Tests per request.** Every request has at least one unit file and one
Emacs script. Exceptions:
- `svlsp.refresh`: unit only.
- `svlsp.waitForIndexing`: Emacs only, but 11 scripts use it.

`svlsp.showImplementations` runs from `test_84`'s lens command. The
legacy type hierarchy and semantic tokens are covered by `test_73` and
`test_85`. The UVM corpus covers 7 requests: completion, definition,
hover, documentSymbol, references, rename, doc comments. Weak spots:
- No test takes a non-exact path, in rename, references, prepareRename,
  call or type hierarchy, or implementation. This hid Bug 1.
- No test checks that signature help, inlay hints and the
  missing-argument check agree on the same call.
- Hover and definition on a built-in method call aren't tested (Bug 2).
- Declaration, typeDefinition, implementation, documentHighlight,
  prepareRename, codeAction and codeLens each have one unit file and one
  Emacs script, with no corpus case.

**Steps (proposed):**
- **S1 (Bug 1).** Rename and prepareRename refuse a non-exact target.
  Rename drops non-exact hits: a rename edits only what the resolver
  proved. References and documentHighlight keep them (D1). Unit tests:
  the three probe shapes, plus prepareRename on `h.pcnt`.
- **S2 (Bug 2).** An understood built-in receiver gives nullopt, or the
  built-in method (S3), never `fallback`. Unit tests: hover,
  definition, references and rename on `q.size()` beside a class with
  `size`.
- **S3.** Hover from the built-in tables for `$name` and for a built-in
  method. Signature help for a built-in method call, from
  `sv_builtin_methods.h`.
- **S4.** Send `semanticTokens/refresh`, `inlayHint/refresh` and
  `codeLens/refresh` when indexing or a dependency's recompile finishes,
  if the client says it supports them (`workspace.*.refreshSupport`).
- **S5.** `$/cancelRequest`, in lsp-framework: a cancelled request
  answers `RequestCancelled`, and the long searches check a flag
  between files.

**Decisions:**
- **D1.** References and highlight with non-exact hits: (a) keep them,
  as now, so a search shows guesses (recommended: a reference list is
  read, not applied); (b) drop them, like rename; (c) list them last.
- **D2.** Inlay hints for an unqualified call that only signature help's
  fallback finds: (a) no hints, as now (recommended: hints show without
  being asked, so a guessed formal would mislead); (b) match signature
  help.
- **D3.** Code lens's override count: (a) count bodies only, as
  implementation does (recommended: then the lens and the list it opens
  agree); (b) keep counting any declaration.

**Recommended order:** S1, S2, S3, S4, S5.

---

### 6.77 Names the LRM Allows: Escaped Identifiers, `std`, `begin_keywords (LRM 5.6, 22.14)

**Status:** S1-S4 and S6 done 2026-12-22 (outcome at the end of this
section); S5 waits on D1. Tests: `lib/svfront/tests/test_identifiers.cpp`,
the `[escaped]` / `[identifiers]` cases at the end of
`tests/unit/compiler/test_sv_listener.cpp`, the `[begin-keywords]` cases
in `tests/unit/db/test_compilation_controller.cpp` and
`test_include_diagnostics.cpp`, `[escaped]` in `test_sv_preprocessor.cpp`,
`test_rename.cpp` and `test_hover.cpp`.
Asked for by the user: "check the systemverilog LRM for variable names
that matches systemverilog defined names. at least the big simulators
allow this. make a tests that tests this case. then plan a fix for it."

**What the LRM says.**
- Only the reserved keywords of Annex B (Table B.1) are off limits (§5.6.2).
  Everything else the LRM gives a meaning to is an ordinary identifier:
  built-in method names (`size`, `delete`, `randomize`, `sample`, `find`,
  `sum`, ...), built-in classes (`process`, `semaphore`, `mailbox`),
  covergroup `option` / `type_option`, the `std` package name, time units,
  and the letters used inside number, edge and UDP-table literals.
- An escaped identifier (§5.6.1) starts with `\`, holds any printable
  characters, and ends at white space. The backslash and the terminating
  white space are not part of the name, so `\cpu3 ` is the identifier
  `cpu3`.
- A keyword written with an escape is not a keyword (§5.6.2): `\logic ` is a
  name. This is how a design uses a reserved word as a name, and every
  simulator accepts it.
- `` `begin_keywords "<version>" `` / `` `end_keywords `` (§22.14) select the
  reserved words of an older version for a region. So `soft`, `checker` and
  `let` (1800-2009 keywords) are names under `"1800-2005"`, and `logic` and
  `bit` are names under `"1364-2001"`. Simulators also offer a
  command-line language version that does the same for whole files.

**What svlsp does (checked 2026-12-22).**
- The grammar's reserved words match Annex B exactly (all 248, `incdir`
  aside), and every non-keyword name in the first group above already
  parses. The single letters and time units are tokens only inside
  literals. That stays true, and `test_identifiers.cpp` keeps it so.
- **Escaped identifiers don't lex.** `fragment ESCAPED_IDENTIFIER : '\\'
  [^ \t\n\r] ;` (`grammar/Sv.g4:4088`) is not a negated set in ANTLR. It is
  the set {`^`, space, tab, CR, LF}. So `\cpu3 `, `\a+b `, `\bus[0] ` and
  every escaped keyword are a lexer error followed by a parse error, and
  the declaration's record is lost or wrong (`\abc ` is recorded as `abc`
  only by accident of the recovery).
- **`std` is reserved.** The three `('std' '::')? randomize_call`
  alternatives (`Sv.g4:3240`, `3468`, `3523`) make it a literal token, so
  `int std;` is a syntax error.
- **`begin_keywords is ignored.** `CompilerDirectiveStripper` records it
  (`DirectiveKind::BeginKeywords`, with the version and the line) and blanks
  it. Nothing reads the record, and included files' records are dropped
  (`sv_preprocessor.cpp:830`). The parse always uses 1800-2017's keywords.

#### Steps

**S1 -- escaped identifiers lex.**
- `fragment ESCAPED_IDENTIFIER : '\\' ~[ \t\n\r\f\u000B]+ ;`. The white
  space stays outside the token, as §5.6.1 says.
- The preprocessor must not split one: check that macro argument
  splitting, `` `" `` stringification and the line-continuation `\` at the
  end of a `` `define `` line leave `\name ` alone. Add a
  `test_sv_preprocessor` case for an escaped name in a macro body and in an
  argument.
- Checks: the `[escaped]` cases in `test_identifiers.cpp` pass, plus the
  grammar checks every lexer or grammar change gets (handoff "grammar
  edits"): `tools/sv_tests_compare.sh` (sv-tests has escaped-identifier
  tests in chapter 5; expect *fixed*, no regressions), and `walk_dump`
  identical on UVM and ibex.

**S2 -- names: one function for a token's name.**
- `svfront::identifierName(std::string_view tokenText)`, beside the parse:
  - for `\` + a simple identifier that is not a keyword, strip the `\`
    (`\cpu3` -> `cpu3`);
  - otherwise keep the text as written (`\a+b`, `\logic`, `\bus[0]`). Those
    names can only be spelled with the escape, so the escape is part of how
    a user finds them.
- The walker takes every name through it: its ~100 `IDENTIFIER()` /
  `getText()` sites, best behind one local helper. So does the text side
  of references and rename (`symbol_resolution`, `block_scanner`, the
  word-at-cursor scan, `semantic_tokens`), where a word may start with `\`
  and runs to white space.
- Rename to or from an escaped name writes `\name` plus a space.
- Checks: the `[escaped]` cases in `test_sv_listener.cpp`; a references /
  rename case with `\cpu3 ` and `cpu3` used interchangeably; hover on
  `\a+b `.

**S3 -- `std` is an identifier.**
- Replace `'std'` in the three alternatives with the predicate the grammar
  already uses for `randomize`: `({_input->LT(1)->getText() == "std"}?
  IDENTIFIER '::')? randomize_call`.
- `std::randomize(...)` now also fits the `(package_scope | class_qualifier)
  dotted_identifier ...` alternative. The randomize alternative is listed
  first, so it should win, but check for an LL tie the §6.75 way
  (`grammar_profile.sh -- --profile --sort ctx`), under LL and SLL.
- Checks: "std is an identifier outside std::" and "std::randomize still
  parses" (`test_identifiers.cpp`), "a variable named std is recorded", then
  sv-tests and walk_dump.

**S4 -- `begin_keywords.**
- *Regions.* The preprocessor already walks the compiled file and its
  includes in output order. It keeps the `begin_keywords stack (§22.14:
  nested, each `end_keywords pops one, and a stack still open at the end of
  the compilation unit closes there). It returns `keywordRegions`
  (output-line ranges with a version) in `PreprocessorResult`. Inputs:
  - the compiled file's `StripResult::directives`;
  - each included file's, which `sv_preprocessor.cpp:830` drops today.

  A directive at (file, line) takes effect from the next output line of
  that file.
- *Keywords per version.* A table in svfront: for each word of Annex B,
  the first version that reserves it. The versions are 1364-1995,
  1364-2001, 1364-2001-noconfig, 1364-2005, 1800-2005, 1800-2009, 1800-2012
  and 1800-2017; 1800-2023 adds none. Source: §22.14's tables (22-2 to
  22-9).
- *Parse.* `parseSource` takes the regions. After `CommonTokenStream::fill()`
  and before the parse, it rewrites the type of every keyword token inside
  a region whose version doesn't reserve that word to `SvLexer::IDENTIFIER`.
  The parser then sees a name. This costs nothing outside regions, and
  neither the grammar nor SLL changes.
- An unknown version string is a preprocessor diagnostic (§22.14 says it is
  an error), and the region then keeps the default keywords.
- Checks: the `[begin-keywords]` cases (`test_compilation_controller.cpp`),
  a nested-region case and an included-file case.

**S6 -- the config words are names outside a `config` block (D2).**
`cell config design endconfig include instance liblist library use` are
reserved (Annex B, from Verilog-2001's configurations, §33) but mean
something only in a `config` block or a library map file. The user found
`instance` as a variable name in a design their simulator accepts. The way
to do it is the same token rewrite as S4: outside `config ... endconfig`,
retype these to IDENTIFIER. `parseSource` knows the regions from the
tokens themselves: a `config` token at the top level, up to `endconfig`.
`config` itself stays a keyword where a top-level item starts. Test:
"the config and library-map words are names outside a config block"
(`test_identifiers.cpp`); the guard is "a config block still parses".

**S5 (optional, D1) -- a project default version.** A project option
(`"keywordVersion": "1800-2005"`) or filelist flag that sets the region for
files without their own `begin_keywords. This matches a simulator's
language-version switch, and goes through the same token rewrite.

**Decisions.**
- D1: S5 -- whether projects need it. It is cheap after S4.
- D2: the config/library-map words. Recommended: lenient (S6), because a
  real design uses `instance` as a name and its simulator accepts it. Under
  `"1364-2001-noconfig"` they are names anyway (S4).

**Order:** S1, S2 (S1 alone records `\cpu3` under the wrong name), S3, S6
(the case found in a real design), S4, then S5 if D1 says so.

#### Outcome (2026-12-22)

- **S1.** `ESCAPED_IDENTIFIER : '\\' ~[ \t\n\r\f\u000B]+`. In the
  preprocessor, a macro argument keeps an escaped name whole (its `,` `(`
  `)` are part of it) and keeps the space that ends it when trimmed
  (`` `M(\a+b )`` into `wire n;` is `wire \a+b ;`, not the name `\a+b;`).
- **S2.** Not ~100 walker sites: one token pass in `parseSource`
  (`retypeTokens`, `lib/svfront/src/sv_parse.cpp`), after `fill()` and
  before the parse. An escaped token whose text after the `\` is a simple
  name that is not a keyword (`svfront::plainEscapedName`,
  `<svfront/keywords.h>`) gets that text, and its start and column move
  past the `\`. So the walker, the DB and every lookup see `cpu3` at the
  `c`, and the text side needs nothing for it: an identifier scan already
  finds `cpu3` inside `\cpu3`. A name only an escape can spell (`\a+b`,
  `\logic`) keeps its escape. The text side covers those:
  `escapedSpanAt` (`src/lsp/symbol_utils.cpp`) in `wordAtPosition` and
  `Resolver::resolveAt`, and `findIdentifierOccurrences` takes `\...` as one
  name. Rename accepts an escaped new name (`\cpu3` is written `cpu3`),
  replaces a written `\` with the old name, and adds the space that ends
  the new one when the next character isn't white space. A keyword as the
  new name is refused with "write \\logic to use it as a name".
- **S3.** Not the predicate: it was planned, and it worked, but at the
  start of an alternative a predicate is evaluated in every prediction of
  a primary that starts with a name -- SLL on UVM went 1.72 -> 1.88 s
  (+9%, measured head to head). The grammar keeps its `'std'` token, and
  the token pass retypes it to IDENTIFIER unless `:: randomize` follows,
  which costs the parse nothing. `packageScopeName` drops the `std`
  qualifier, so `std::mailbox` is recorded as the built-in `mailbox` (it
  was a syntax error before, which the recovery happened to record that
  way).
- **S4.** The regions are not passed as line ranges. The stripper keeps
  `` `begin_keywords``/`` `end_keywords`` lines, the preprocessor keeps
  them in its output (checking the version and the nesting there, with
  `` `ifdef`` honoured and across includes), and a hidden-channel lexer
  token `KEYWORDS_DIRECTIVE` carries them to the token pass, which keeps
  the stack. No plumbing through the walker, the parse worker or the
  library resolver. An unknown version and an unmatched `` `end_keywords``
  are 'preprocess' Errors on their line (under a project, like the other
  preprocess rows); the region keeps the default keywords. The keyword
  table (`lib/svfront/src/keywords.cpp`): each of Annex B's 248 words with
  the first version that reserves it, plus the ten config words that
  `"1364-2001-noconfig"` leaves out; checked against Table 22-2 to 22-9
  (102, 123, 124, 221, 244, 248 words).
- **S6.** In the same pass: `cell config design endconfig include instance
  liblist library use` are identifiers outside a `config <name> ;` ...
  `endconfig` block. "a config block still parses" guards it. One fixture
  changed with it: `test_symbol_resolution.cpp`'s `kCtorCtx` has a method
  `use`, which was a syntax error while `use` was a keyword, and the test
  passed through that recovery; it also declared `CxW w = new(new(4));`
  after statements in a body, which the LRM doesn't allow. It now declares
  `w` first.
- **Checks.** `tools/sv_tests_compare.sh`: 2 fixed
  (`5.6.1--escaped-identifiers`, 11 -> 0 errors; `5.6.1--nonescaped-access`,
  4 -> 0), 0 regressions (the grammar tools use the generated parser
  without `parseSource`, so this covers the lexer and grammar, not the
  token pass). walk_dump on the UVM slice (LL, SLL) and the whole UVM (LL,
  two-stage): identical. Profile: 0 context sensitivities.
- **Performance.** Head to head with HEAD's grammar: SLL on UVM 1.72-1.75
  s against 1.75-1.76, LL on the slice 0.41-0.42 against 0.41-0.43, LL on
  UVM the same. `make perf-check` (small, uvm): no regression. One fix on
  the way: `escapedSpanAt` in `Resolver::resolveAt`, run on every lookup,
  cost references / incomingCalls on a UVM library method +4% / +6% (head
  to head, 248 -> 259 ms); it now runs only on a `\` or on a word with
  something other than white space before it, and they are back at 250 /
  264 ms (HEAD 248 / 260).
- **S5** waits on D1.

### 6.78 A Syntax Error Stays on Its Line, and Says What Is Wrong

**Status:** S1, S2 and S4 done 2026-12-22 (outcome at the end of this
section); S3 not needed (the sweep). Tests: the `[error-lines]` cases at the end of
`lib/svfront/tests/test_sv_parse.cpp` and of
`tests/unit/compiler/test_sv_error_recovery.cpp`. The guard case "other
errors before ';' stay on their own line" passes today and must keep
passing. Asked for by the user: "if an error exists in a line that is
concluded by a semicolon, make a test to check if the following lines also
show an error even if there is none. plan a way to fix this or give a good
error message pointing to the line with the actual error".

**What happens (checked 2026-12-22).**
- The pattern is a missing operand before the `;`: `logic d = 1 +;`,
  `assign a = b & ;`, `a = b + ;`, in a module, a class or a procedural
  block.
- ANTLR's `DefaultErrorStrategy` repairs it with *single-token deletion*:
  it deletes the `;` ("extraneous input ';' expecting {...}"). The
  expression then continues into the next line.
- So the next, correct line gets a second error ("mismatched input 'b'
  expecting SINGLE_QUOTE", "no viable alternative at input 'int b'"), and
  the declaration on it is swallowed: its record is lost, so outline,
  hover and completion lose a symbol that is fine.
- Other errors already stay on their line: a missing `)` or `]`, an extra
  token, a bad identifier, unknown words, `x = ;`.
- The message is useless too: the expected set lists a few hundred tokens
  (554 characters for `1 +;`).

**The case found in a real design: a prototype without a return type.**
`pure virtual function name_func();` (the user's case, "missing void").
- A function *with a body* may leave the type out (§13.4, implicit
  `logic`; plan.md §6.73), and `function name_func();` followed by a body
  parses cleanly in a module, class or package.
- A prototype may not (A.2.6 `function_prototype ::= function
  data_type_or_void function_identifier ...`).
- For `pure virtual`, A.1.9's `method_qualifier ::= [pure] virtual` makes
  the line also the start of a function *with a body*. When the prototype
  alternative fails, that one is still viable, so the parser reads the next
  lines as the body up to the next `function` keyword. The error lands
  there (line 5 for a prototype on line 3), and the correct `int b;` in
  between is recorded as a local of `name_func`, not a member of the class.
- `extern`, interface-class, DPI-import and modport-import prototypes
  report on the right line, but as "missing IDENTIFIER at '('", and they
  record a function named `<missing IDENTIFIER>`.
- S1 does not change this case (tried); S4 is its fix.

**Tried (2026-12-22, a scratch build against the generated parser).** A
`DefaultErrorStrategy` subclass whose `singleTokenDeletion` returns null
when the current token is `;`. With it, all five missing-operand cases give
exactly one error, on the right line. The rest of the recovery
(`recoverInline` -> mismatch -> `recover`, which resyncs at the `;`) does
the rest.

#### Steps

**S1 -- never delete a `;` to repair the input.**
- `svfront::SvErrorStrategy : antlr4::DefaultErrorStrategy` in
  `sv_parse.cpp`. Its `singleTokenDeletion` returns null when the current
  token is `;`, which ends the construct the error is in.
- `parseSource`'s LL stage (`sv_parse.cpp:97`) and `ParsePrediction::LL` /
  `SLL` use it. The SLL first stage keeps `BailErrorStrategy`, so a file
  without errors costs the same as now.
- Whether other closers (`end`, `endmodule`, `endclass`, `endfunction`,
  `join`, ...) should get the same rule (D1): measure first. Deleting a
  stray `end` is sometimes the right repair. Use the cases below plus a
  sweep: break each UVM file at every `;` with `1 +`, then count errors not
  on the broken line before and after.
- Checks: the two `[!shouldfail]` parse cases and the two record cases
  pass. The guard keeps passing. The unit suite has error-position cases
  (`test_sv_error_recovery`, the diagnostics tests): their lines stay, and
  their messages may change in S2. Also `sv_tests_compare.sh` (it counts
  errors per file; a file's errors may drop), and walk_dump on UVM (no
  errors there, so identical).

**S2 -- a message that says what is wrong.**
- `SvErrorStrategy` overrides `reportUnwantedToken`, `reportInputMismatch`,
  `reportNoViableAlternative` and `reportMissingToken`:
  - With a small expected set (8 tokens or fewer), keep ANTLR's text
    ("missing ')' at ';'" is already good).
  - With a large set, name the category. If the set holds the tokens that
    start an expression (IDENTIFIER, the number literals, `(`): "expected an
    expression before ';'". If it holds IDENTIFIER and the type keywords: "expected
    a type or a name". Otherwise: "unexpected '<token>'".
  - "no viable alternative at input 'module bad {'" becomes "syntax error
    at '{'". The input text of the whole decision is noise; the column
    already points at the token.
- Checks: "the error for a missing operand says what is missing, not every
  token" (`test_sv_parse.cpp`), and the unit cases that match message text,
  updated.

**S4 -- a prototype without a return type: parse it, then say so.**
- Grammar: `function_prototype : 'function' data_type_or_void?
  function_identifier ('(' tf_port_list ')')? ;` -- the same leniency as
  §6.73 gave function bodies. Then `pure virtual function f();` parses as
  the prototype, the next lines are members again, and the name is
  recorded (no `<missing IDENTIFIER>`).
- `function IDENTIFIER (` vs `function type IDENTIFIER`: two tokens of
  lookahead tell them apart. Check for an LL tie the §6.75 way, and with
  sv-tests and walk_dump, as for any grammar change.
- The prototype's return type is then implicit `logic`, as for a function
  with a body (§13.4, plan.md §6.73): its stored detail, hover and
  signature help show `logic`, and an out-of-block body without a type
  matches it.
- A check reports, as a **Warning**, on the prototype's line, that the LRM
  requires the type here (A.2.6 `function_prototype` has
  `data_type_or_void`, not §13.4's implicit form): "a function prototype
  should have a return type: `logic` is assumed; add `void` or a type
  before 'name_func'". It goes beside §6.73's `return` check (`source/code`
  `prototype-type`).
- Checks (all in, `[!shouldfail]`): the `[prototype]` cases in
  `test_sv_error_recovery.cpp`, "the prototype-type check: a prototype
  without a return type is a warning" (`test_sv_listener.cpp`: Warning,
  code `prototype-type`, lines of `pure virtual`, `extern` and DPI
  prototypes, no syntax error) and "Hover: a prototype without a return
  type shows as logic" (`test_hover.cpp`, an `extern` prototype -- a
  `pure virtual` one hovers right today by accident of the misparse). The
  guard "a function with a body may leave out its return type" passes
  today.

**S3 (if a cascade is left) -- point at the real error.**
- If the sweep in S1 finds patterns that still put an error on a later,
  correct line, give the second error a note instead of hiding it. The
  strategy knows when it repaired by deleting or inserting a token. An
  error reported after such a repair, on a later line and within the same
  statement, gets "(after the error on line N)" and the LSP
  `relatedInformation` to that position.
- A per-line "first error only" filter was considered and is not
  recommended: a later line can have its own real error.

**Decisions.**
- D1: the closer keywords in S1, decided by the sweep.
- D2: S2's message wording -- the user's call once examples are in front of
  them.
- D3 (decided 2026-12-22 by the user): S4's check is a Warning, and the
  type is implicit `logic` as for a function with a body. "since no type
  equals logic in functions ... make it a warning".

**Order:** S4 first (the case found in a real design), then S1, S2, and S3
only if S1's sweep shows a remaining cascade.

#### Outcome (2026-12-22)

- **S4.** `function_prototype : 'function' function_data_type_or_implicit
  function_identifier ...`. The walker records the implicit type as
  `logic` and reports the Warning "a function prototype should have a
  return type: logic is assumed; add void or a type before 'f' (LRM
  A.2.6)", source `prototype-type` (`walkerCheckError` takes a severity
  now).
- **S1.** `SvErrorStrategy` (`lib/svfront/src/sv_parse.cpp`): the LL stage,
  and `ParsePrediction::LL`/`SLL`, use it; the SLL first stage keeps
  `BailErrorStrategy`.
- **S2.** The same class rewords ANTLR's four reports. A set of 8 or fewer
  tokens keeps ANTLR's text. A longer one is named by what it starts: "an
  expression" (it holds a number or string literal), "a type or a name"
  (IDENTIFIER and `logic`), "a name" (IDENTIFIER). So `x = y + ;` is
  "expected an expression before ';'", and "no viable alternative at
  input 'module bad {'" is "syntax error at '{'". D2: the wording is for
  the user to judge from these examples.
- **The sweep (S1, D1).** 250 statements of the preprocessed UVM broken as
  `... = expr + ;` (10 parses of 25 breaks each, at least 40 lines apart):
  errors on lines that weren't broken, ANTLR's recovery 65 (49 of them on
  the line after the break), `SvErrorStrategy` 2. Neither of the 2 is a
  cascade onto later lines: one is reported two lines *before* its break
  (`system_map = item_map.get_root_map() + ;`, the first statement in an
  `else begin` block, reported at the `else`), the other on the next code
  line after a prototype the sweep broke as `f(... = "") + ;`. So S3 is not
  needed, and D1 (other closers) has no case to fix: none of the 250
  needed one.

---

## Appendix A — Technology Stack Summary

| Concern | Choice | Rationale |
|---|---|---|
| Language | C++20 | Performance; ecosystem for ANTLR4 and SQLite |
| Build system | CMake ≥ 3.20 | Industry standard for C++ |
| Unit test framework | Catch2 v3 | Header-friendly, good output, widely used |
| LSP framework | lsp-framework (pending evaluation) | Header-only, modern C++ |
| Parser generator | ANTLR4 (C++ runtime) | Mature, well-supported, grammar available |
| Database | SQLite3 (amalgamation) | Zero-dependency, sufficient for single-server use |
| Documentation | Markdown + Pandoc | Plain text, version-control friendly |
| Functional test client | Emacs daemon + lsp-mode | Real client; scriptable via emacsclient |

---

## Appendix B — Git Workflow

```
for each function/feature:
  1. Write unit test(s) — red
  2. Implement function — green
  3. Write functional/Emacs test (for all LSP features)
  4. git commit: "feat(<module>): <what the function does and why>"
  5. Update docs/ to reflect new capability
  6. git commit: "docs(<module>): document <feature>, test procedure, usage"
```

Branch strategy:
- `main` — always buildable and all tests (unit + functional) green.
- `phase/<N>-<short-name>` — work branches per phase.
- Merge to `main` only when unit tests and functional tests pass.

---

## Appendix C — Open Questions (to resolve in Phase 2)

1. Is there a C++ LSP framework more suitable than lsp-framework?
2. Is Catch2 preferred over GoogleTest for this project?
3. Should the grammar be taken verbatim or patched for SystemVerilog 2017/2023 compliance?
4. Should the server support TCP transport in addition to stdio (useful for remote development)?
5. ~~Should a `compile_commands.json`-style project file be used, or a custom project manifest?~~
   **Resolved (2026-07-09):** both — a custom `.svlsp.json` manifest and a VCS/Questa/
   Xcelium-style `.f` filelist, both producing one shared `ProjectConfig`. See §6.2 above
   and `/home/martin/.claude/plans/fluffy-hatching-popcorn.md`.
