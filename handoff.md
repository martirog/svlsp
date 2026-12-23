# svlsp — Handoff Document

**Last updated:** 2026-12-23 (§6.77 S1-S4, S6 done: escaped identifiers, `std`, `begin_keywords, the config words as names; 2026-12-22: §6.77, §6.78 planned with their tests; 2026-12-21: §6.47 S4 done: the grammar tools in `lib/svfront/tools/`, svlsp wrappers, `tools/walk_dump.sh`; 2026-12-20: §6.47 S3 done: `lib/svfront/` in-tree -- own CMake, `namespace svfront`, `<svfront/...>` headers, `svfront_tests`, builds alone; §6.76 done: rename no longer follows a guess (a use goes with what definition takes it to), built-in members never a same-named method, built-in/system-task hover and signature help, inlay hints guess as signature help does, workspace/*/refresh, `$/cancelRequest`; §6.75 done: LL type-or-value ties narrowed out of the grammar -- LL on UVM warm 1.9 -> 0.85 s, walker dumps identical; 2026-12-19: §6.47 S0-S2 done: the parse apart from the walk; perf fix 80d4bf3 for a §6.72 lookup on every `A::B`, baselines `gen_tb`/`uvm_src_db`/`refresh_gen`/`refresh_uvm` refreshed; §6.74 done: `bind` -- connections resolve in the target, the `bind` checks, schema v30 `binds`; §6.73 done: implicit return types shown as `logic`, the `return` check; 2026-12-18: §6.72 done: covergroup `option`/`type_option` -- grammar, completion, hover, the `coverage` check, Coverpoint/Cross rows; 2026-12-08: §6.67-§6.70 done: re-exports, class-scoped lvalues, library/project duplicate rows, `--build-db --log-files`, built-in completion; 2026-12-07: §6.51-§6.66 done: every LSP request in plan.md's "LSP Coverage Review"; 2026-12-05: §6.49 done: completion inside `with` blocks, constraints and assertions; §6.48 done: §6.21 leftovers -- name ranges, `#(...)`/cast names, re-flagging at a live compile (schema v26 `unit_check_names`) -- with §6.12 `debounceMs` and the §6.22 rename corpus tests; 2026-12-04: §6.46 done: function/task signatures in hover, completion `labelDetails` and document symbols, plus §6.45's leftover, bound types in completion items; 2026-12-03: §6.45; 2026-11-30: §6.44 done: completion after `::`, `static` (v24), trigger characters, qualified dot heads, out-of-block bodies, class type parameters bound from `#(...)` (v25); 2026-11-29: §6.20, §6.43).

This file covers only **current state, what's next, and what you need to know
to work in the repo**. The full design and implementation history of every
finished section lives in `plan.md` (each §6.x has its own **Status:** line and
write-up) — read the relevant section there rather than looking for it here.

---

## Current state

**§6.47 S3 is done** (2026-12-20; plan.md §6.47 "S3 outcome"). The
preprocessor, grammar and parse live in `lib/svfront/` with their own
CMake project, `namespace svfront`, `<svfront/...>` includes and
`svfront_tests` (`ctest -R svfront`); svlsp takes it through
`add_subdirectory`. Fixtures moved to `lib/svfront/tests/examples/`
(`SV_EXAMPLES_DIR` in the Emacs scripts). **§6.76** (2026-12-21, plan.md §6.76 "Outcome"):
the features' name-only guesses made consistent. Rename refuses a guessed
target and edits a guessed use only where go-to-definition takes it;
diagnostics never guess (checked); a built-in type's member is never a
same-named user method; hover, signature help and inlay hints cover
built-in members and system tasks; workspace/*/refresh after a compile;
`$/cancelRequest` for references, rename, incomingCalls, workspace/symbol
(`answerCancellable`, `src/lsp/cancellation.h`).

**§6.77 is done** (2026-12-23; plan.md has the outcome).
- Escaped identifiers lex (`\cpu3` is cpu3; `\a+b` keeps its escape),
  `std` is a name outside `std::randomize`, `begin_keywords regions
  (nested, in includes, an unknown version is a 'preprocess' Error), and
  the config words (`instance`, ...) are names outside a `config` block.
  All but S1's lexer rule is one token pass in `parseSource`
  (`retypeTokens`, `lib/svfront/src/sv_parse.cpp`), with the keyword table
  in `<svfront/keywords.h>`. The `std` predicate the plan proposed cost SLL
  9% on UVM; the token pass does it for nothing. LSP: `escapedSpanAt`,
  rename to `\name ` (a keyword is refused with that hint). S5 (a project
  default version) waits on D1.
- Checks (with §6.78): unit 1310, svfront 251 (debug, release); sv-tests 2
  fixed, 0 regressions; walk_dump identical; grammar timings equal to
  HEAD; `make perf-check` clean; corpus 4445 / 38
  (`build/release/corpus_2026-12-23.log`).

**Planned 2026-12-22, tests in (`[!shouldfail]`), not started:**
**§6.78** an error stays on its line -- `x = y + ;` gets its `;` deleted by
ANTLR's single-token deletion, so the next, correct line gets a second
error and loses its record; S1 (never delete a `;`) was tried in a scratch
build and fixes all five cases. The case found in a real design is a
prototype without a return type (`pure virtual function f();`): the
parser takes it as the start of a function with a body, so the error lands
on the next `function` line -- S4 (parse it as implicit `logic`, then a Warning says "add `void` or a type"; decided 2026-12-22). When a `[!shouldfail]` case starts passing,
Catch fails it: drop the tag.

**§6.75 is done** (2026-12-20; plan.md §6.75 has the write-up). §6.42's
LL type-or-value ties, done before §6.47 S3 because they needed the walker
too: a name an expression and a type both took is now in one alternative
only (`data_type`'s class_type, `type_only_data_type` in `#(...)`,
parameter defaults, `$bits(...)` and `type(...)`; `class_new`'s shallow
copy never `( ... )`; one name alternative in `constant_primary`). The
walker reads `type_only_data_type` in `recordTypeArg`. LL on UVM warm
1.82-2.07 -> 0.80-0.87 s, a typo'd UVM unit 3.8-5.0 -> 3.0-3.5 s; SLL
unchanged; `walk_dump` identical on UVM, ibex and two typo files. Left
open in LL: `expression`'s operator precedence, the dangling `else`,
`ps_class_identifier`'s package-or-class tie.

**§6.72 is done** (2026-12-18; plan.md §6.72 **Status:** has the
write-up and numbers). `option`/`type_option` are identifiers in the
grammar now (the `'option.'` tokens broke `x.option.m`, `T::type_option.m`
and any variable named `option`); one table,
`src/compiler/sv_coverage_options.h`, drives completion (by level,
`coverageLevelAt` in `block_context`), hover and the walker's `coverage`
check (diagnostics source and code `coverage`; the walker's
`ParseError::code` now crosses the parse worker). New row kinds
`Coverpoint` / `Cross`, scoped `<covergroup scope>::<covergroup>`; a
covergroup-typed variable's receiver is now the Covergroup row. Unit
1504 (debug), Emacs `test_87`, corpus 4445 / 38, `make perf-check`
small / uvm / uvm_src clean.

**§6.73 is done** (2026-12-19). A Function's stored detail is still
what was written; `displayDetail` (and the resolver's call typing) turn
an implicit one into `logic ...` (`isImplicitReturnType`). The walker's
second check, `return` (source/code `return`), shares §6.72's path:
walker `ParseError`s with a code are stored under it (the controller
lists the codes: `coverage`, `return`). Unit 1509, Emacs `test_88`,
corpus 4445 / 38, perf-check clean.

**§6.74 is done** (2026-12-19; S4 `.*` and S7 hierarchy skipped: nothing
to build on). Schema **v30**: the `binds` table (`BindRecord` from the
walker, `SymbolDatabase::replaceBinds/bindAt/allBinds/bindTargetUnit`).
A module-name target owns the bound Instance row. The resolver's bare
lookups inside a bind use the target's end (`Resolver::bindContextAt`,
no `$unit` rows), completion uses `bindTargetAt`, and the §6.21 type
check looks a bind's parameter up in the target. The checks
(`refreshBindDiagnostics`, source/code `bind`) rerun over all binds at
each commit and after a load; held back while indexing. Unit 1518,
Emacs `test_89`, ibex lint 9 -> 6 warnings, perf-check clean.

**Perf after §6.72-§6.74** (2026-12-19): the full suite (not just
small/uvm/uvm_src) found a §6.72 cost: every `A::B` qualifier got a
scope-chain lookup to ask whether `A` is a covergroup (gen_tb
documentHighlight 0.6 -> 8.3 ms, signatureHelp 5.4 -> 10.9 ms). Fixed in
80d4bf3 with an indexed name check first. Every scenario and both
refresh workloads are clean; the four stale baselines are refreshed at
80d4bf3 (numbers in plan.md §6.74 Status). Measure on AC: on battery
this laptop runs ~3x slower and every row looks regressed.

**§6.67-§6.70 are done** (2026-12-07/08; plan.md has each write-up and
the batch numbers under §6.67), plus the re-export fix before them
(bff2c4a: `import PB::a_t` / `PB::a_t` of a name PB re-exports).
§6.67: `pkg::C::s = ...` parses (`variable_lvalue` takes `class_scope`).
§6.68: a library DB's copy of a file the project DB holds symbols for
is ignored (`unlessShadowed`, via `shadowClause`); non-ANSI subroutine arguments are Port
rows. §6.69: `--build-db`/`--lint` honour `--log-files`. §6.70: built-in
completion through typedefs, enum methods (`$enum`), struct members,
`rand_mode`/`constraint_mode` (schema **v29** `symbols.is_rand`, a
`Constraint` row kind), covergroups. **Open: §6.70 S6** (a declaration
not compiled yet isn't seen by completion until the next compile): wants
a `--log-requests` log from a session where it happened before choosing
D1. Corpus `uvm.db` is v29 (previous `uvm.db.v28.bak`). Perf A/B
against d0a5597 (interleaved): the first §6.68 cut cost library-reading
requests 20-27%; `shadowClause` (the clause only for a library that
shares a file, cached) and a per-attach set for library rand members
bring all within noise but references / incoming calls (~+7 ms of ~240,
3%; plan.md §6.68 "Measured"). Unit 1488 (debug, release), corpus 4445 /
38 (`build/release/corpus_2026-12-08.log`). `make perf-check` still
wants `make perf-baseline SCENARIO=uvm` (stale "edit -> diagnostics").

**§6.51-§6.66 are done** (2026-12-06/07, a `feat(lsp)` and a
`docs(plan,handoff)` commit each; plan.md "LSP Coverage Review", each
section's **Status:** has its write-up and numbers): document highlight,
implementation (schema **v28** `symbols.implements`), type and call
hierarchy (and lsp-treemacs's pre-3.17 `textDocument/typeHierarchy`),
type definition / declaration, document links, prepareRename, code
actions (diagnostics now carry `source` "svlsp" and their id as `code`),
inlay hints, folding and selection ranges (a text-only block scanner,
`src/lsp/block_scanner.h`), willRenameFiles, an external formatter
(`"formatter"` in `.svlsp.json`), code lens (opt-in `"codeLens"`),
semantic tokens (S1 only: declarations and macros; resolving every name
measured 78 ms per gen screen) and linked editing. Emacs tests test_71 to
test_86. Batch verification: unit 1470 cases, Emacs **421/421**, UVM
corpus 4445 / 38, `make test-integration-uvm` 15/15 (release, v28 DB).
UVM `--build-db` at v28: 4.4 s, 0 diagnostics, symbols identical to
`uvm-v19.db`; swapped in as the corpus `uvm.db` (previous
`uvm.db.v16.bak`). `make perf-check`: small clean; uvm flags "edit ->
diagnostics" server 15.2 -> ~22 ms, but the pre-batch binary (42e779f)
measures the same 21.6-22.1 ms on this machine now: the baseline is
stale, not a regression (refresh it with `make perf-baseline
SCENARIO=uvm`). Over budget, as noted in plan.md: call hierarchy's
incoming calls on gen (~1.2 s, the references search).

**§6.33 C2 is committed** (8028b9f code, e353b36 docs, d514915 the
`uvm_src` perf baseline). The grammar is SLL-clean on UVM and the parse is
two-stage (plan.md §6.33 C2 has the full write-up). Measured, release:
`--build-db` of UVM 14:13 / 6.96 GB -> **119 s / 2.96 GB**; the corpus
suite ~14 min -> 117 s; `uvm_src` first open -> diagnostics 916 ->
**120 s**, edit -> diagnostics 12.0 -> **2.0 s**, peak 6871 -> 2953 MB.
The new `uvm_src` baseline records typing completion at 32 ms (machine
state; the old 10.9 ms one was a quieter machine).

C2's two recording gaps are fixed and committed (a3468cd): a paren-less
`t;` leading a block is recorded as a call, a `const`-first class property
as a Signal.

**§6.33 C4 is committed** (d43bdea; plan.md C4 has the write-up):
bare-name lookups fetch only the rows of the name they look up
(`findSymbolsVisibleAt(path, pos, name, chain)`,
`findSymbolsInScope(scope, name)`), instead of the whole visible set.
Corpus references(`get_name`) 3653 -> 571 ms; uvm_src p90:
references(`get_name`) 2856 -> 540 ms, edit -> diagnostics 2118 -> 745 ms,
typing completion 35 -> 14 ms. Changes: `src/db/symbol_database.{h,cpp}`,
`src/lsp/symbol_resolution.cpp`, 1 unit case (test_compilation_controller.cpp),
plan.md. Verified: unit **1048/1048**, Emacs 309/309,
`make test-integration-uvm` 13/13, corpus 1563 / 31, `make perf-check`
small / uvm / uvm_src no regression.

The `uvm` and `uvm_src` perf baselines are refreshed on C4 (70c7da4,
measured at 921598b): `uvm` open -> diagnostics 1513 -> 640 ms, most
point/navigation p90s ~2x faster, typing completion p90 18.8 -> 24.7 ms
(noise vs. cost unresolved; within budget); `uvm_src` open -> diagnostics
110.5 s, references(`get_name`) 541 ms, edit -> diagnostics 769 ms,
typing completion 23 ms, peak 2953 MB.

**§6.33 C8, library locations, is fixed** (a5757cf; plan.md C8
has the write-up). `processInclude` no longer tries a relative
`` `include `` against the working directory: only beside the includer and
in the include dirs, the hit `lexically_normal()`ed. A library DB built
from inside its own directory had stored every included file cwd-relative
(the corpus `uvm.db` always was), and providers absolutized those against
the server's cwd. Changes: `src/compiler/sv_preprocessor.cpp`, 3 unit
cases (test_sv_preprocessor.cpp), the corpus fixture (compiles `uvm.sv`
by absolute path, no `chdir`; `uriForRelPath`/`expectedUriPath` give
absolute paths), a definition check in `make test-integration-uvm`
(failed on the old DB: `/tmp/svlsp-uvm-completion.*/base/...`). Corpus
`uvm.db` rebuilt from the corpus dir: 166/166 paths absolute, 18441
symbols, 0 diagnostics (old one `uvm.db.relpaths.bak`). Verified: unit
**1051/1051**, Emacs 309/309, `make test-integration-uvm` **14/14**,
corpus 1563 / 31 (log `build/release/corpus_2026-10-26.log`), `make
perf-check` small / uvm no regression. Library DBs built before the fix
keep relative paths until rebuilt.

**§6.33 C9, didChange blocking the message loop, is fixed** (f9de8f7;
plan.md C9 has the write-up). A compile holds
`m_dataMutex` only for `CompilationController::prepare` (DB reads) and
`commit` (DB writes), not across `parse`; `m_compileMutex` keeps compiles
one at a time (`LanguageServer::compileCurrent`). `uvm_src` typing at
350 ms/char: completion median 3830 -> 4.8 ms, p90 3858 -> 59 ms.
Changes: `src/db/compilation_controller.{h,cpp}`, `src/lsp/server.{h,cpp}`,
`src/lsp/request_log.h` (`reportSince`), 2 unit cases. Verified: unit
**1053/1053**, Emacs 309/309, `make test-integration-uvm` 14/14, corpus
1563 / 31 (log `build/release/corpus_2026-10-26b.log`), `make perf-check`
small / uvm / uvm_src no regression.

**§6.33 C10, references search the attached library DBs** (0523751;
plan.md C10 has the write-up): when the target's override-family
root (a macro: a `define`) is declared in a library file, references also
search the library DBs' files (`SymbolDatabase::libraryFilePaths`).
Rename never edits a library (`includeLibraries=false`). Families are
keyed by root declaration, not row id (`overrideFamilyRoot`). `uvm`
references(`get_full_name`) 1 -> 726 locations in 320 ms. Changes:
`src/lsp/references.{h,cpp}`, `src/lsp/rename.cpp`,
`src/lsp/symbol_resolution.{h,cpp}`, `src/db/symbol_database.{h,cpp}`,
new `tests/unit/lsp/test_references_library.cpp` (6 cases), a references
check in `make test-integration-uvm` (5 locations / 0 in the library
before). Verified: unit **1059/1059**, Emacs 309/309, `make
test-integration-uvm` **15/15**, corpus 1563 / 31 (log
`build/release/corpus_2026-10-26c.log`), `make perf-check` small no
regression, uvm only references(`get_full_name`) (the new results).

**§6.30 leftovers are done** (b66bd5d named blocks; 0eb00f2 modports / clocking
blocks / `$root`; plan.md §6.30 "Follow-up: the
receivers' leftovers"). New kinds `Modport` / `Clocking`, members listed
in `detail` and resolved as views of the enclosing scope; a modport-typed
handle offers only what the modport exposes; `$root.` paths. Verified:
unit **1067/1067**, Emacs **318/318** (test_49 new), corpus 1563 / 31,
`--build-db` identical, `make test-integration-uvm` 15/15, `make
perf-check` small / uvm no regression (on AC; a run on battery at 800 MHz
flagged ~1.8x on several uvm rows for the old binary too -- run perf
checks on AC, `energy_performance_preference` = balance_performance).

**Rename fails closed on a library declaration** (plan.md §6.33 C10,
"Follow-up: rename fails closed"): a symbol whose declaration (override
family root, or a macro's `define`) only an attached library DB has is
refused with a `RequestFailed` error naming the library file, instead of
renaming only the project's uses. Verified: unit **1070/1070**, Emacs
**321/321** (test_50 new: builds a small library DB with `--build-db`).

**§6.21 step 1, type parameters, is done** (plan.md §6.21, "Revised
steps" and "Step 1: type parameters"): `parameter type` / `localparam
type` / `#(type T = ...)` are rows of the new kind `TypeParameter`
(detail = default type), and keyword-less parameter ports (`#(int W = 8)`,
`#(W = 8)`) are recorded as Parameters. A value of a type parameter's type
resolves through its default (`REQ req; req.` -> `uvm_sequence_item`).
Verified: unit **1077/1077**, Emacs **326/326** (test_51 new), corpus
1563 / 31 (symbol pin 18441 -> 18737; log
`build/release/corpus_2026-10-30.log`), `--build-db` 0 diagnostics, +288
TypeParameter / +8 Parameter rows, the rest identical (corpus `uvm.db`
swapped in, previous `uvm.db.c10.bak`), `make test-integration-uvm`
15/15, `make perf-check` small / uvm no regression (uvm hover/definition
+1.2-1.5 ms server, under threshold).

**§6.21 step 2, type references, is done** (plan.md §6.21 "Step 2"):
`WalkResult::typeRefs`, one `TypeRefRecord` per user type written at a
declaration site, at its name. Not consumed yet. Verified: unit
**1083/1083**, Emacs 326/326, `--build-db` identical, `make perf-check`
no regression; UVM's only undeclared referenced names are `process`,
`semaphore`, `mailbox` and one macro-expanded phantom.

**§6.21 is done** (plan.md §6.21 "Step 3"): in a project, a declared type
no visible declaration covers is a Warning (`source = 'reference'`), with
strict visibility (a missing import is flagged). UVM `--build-db`: 0
warnings; the check costs 294 ms on the full UVM unit. Verified: unit
**1096/1096**, Emacs **328/328** (test_52 new), corpus 1563 / 31, `make
test-integration-uvm` 15/15, `make perf-check` small / uvm no regression;
`uvm_src` flagged references(`get_name`) 540 -> 914 ms, fixed below.

**The references(`get_name`) slowdown is fixed** (plan.md §6.21
"Follow-up: the references(`get_name`) slowdown"): a `uvm_src` bisect put
it on §6.21 step 1 (515 -> 1125 ms; not the §6.30 leftovers, as assumed),
whose TypeParameter lookup ran a visible-set query in every
`resolveTypeName`. It now runs only for a name some TypeParameter row has
(`Resolver::isTypeParameterName`). `uvm_src` references 540 -> 385 ms,
edit -> diagnostics server 463 -> 294 ms; corpus 624 -> 411 ms. The +6
results (318 -> 324) are correct calls through a type parameter's
default. Verified: unit 1096/1096, Emacs 328/328, corpus 1563 / 31, `make
perf-check` small / uvm / `uvm_src` no regression. The `uvm_src` baseline
is still C4's (refresh it with `make perf-baseline SCENARIO=uvm_src` when
convenient) -- done 2026-11-02 at 3c58e39: open -> diagnostics 100.6 s,
references(`get_name`) 391 ms, edit -> diagnostics 593 ms (server 292),
typing completion p90 13.7 ms, peak 2956 MB.

**§6.24, the warning audit, is done** (plan.md §6.24 "Outcome"): 12
distinct warnings from from-scratch debug + release builds, none a bug; 6
first-party fixed, 6 in vendored code silenced (ANTLR runtime
`DISABLE_WARNINGS`, lsp-framework `-w`, both include dirs SYSTEM). The
build is warning-free with g++-13. ANTLR's shared runtime is no longer
built. Debug builds now use `-Werror` (decided 2026-11-03).

Next steps:
1. **plan.md §6.34 done** (2026-11-07, all stages; S8 measured): background
   project loading, a file-backed project DB that `--build-db` can build
   before the editor starts, and an incremental refresh from per-file
   fingerprints (branch switches; also closes §6.19's staleness question).
   It covers C9's leftovers: the commit holds the data mutex (up to
   ~300 ms on `uvm_src`), and didOpen / didSave compile on the message
   thread. Worse: the first didOpen compiles the whole project inside
   `prepare` (`configFor` -> `loadProject`). Decisions D1-D4 are taken
   (2026-11-07): the DB is opt-in, with the XDG cache as the later default;
   a second server copies the DB into memory and never writes it;
   cross-file checks re-run from stored type refs / call records after a
   refresh that changed declarations; branch switches arrive through
   `didChangeWatchedFiles` + `svlsp.refresh`. **S0 (baselines) is done**
   (2026-11-07; plan.md §6.34 S0 has the tables):
   - new `tools/gen_perf_project.py` (a ~120-unit UVM testbench) and its
     `gen_tb` scenario;
   - `lsp_perf.py` gained `duringLoad` requests and an `open -> indexed`
     phase from `$/progress`;
   - new `tools/refresh_perf.py` / `make perf-refresh`: reruns of
     `--build-db` after an edit or a branch switch, checked against a fresh
     build.

   Findings: requests during the load wait out the whole compile (`gen_tb`
   8.4 s, `uvm_src` 99.5 s). A `--build-db` rerun misses edits to included
   files and branch switches (confirmed: stale rows, at once). File-backed
   builds are mostly fsync (`gen`: 59 s on ext4, 8.9 s on tmpfs).

   **S1 (file identity, schema v17) is done** (2026-11-07; plan.md §6.34
   S1). A compile is reused only when its fingerprint matches (`inputs_fp`:
   the config's defines and settings, the include context, the primary
   text, each file it read). Every `include` must also still resolve the
   same way (`include_directives`); the include-dir list is not in the
   key. A content hash is SHA-256 now. `--build-db` reruns are correct
   after edits and switches, apart from the rows of files the config no
   longer lists (S2). On `gen`, a 29-file switch takes 5.3 s against a
   52 s full build. Unit 1118/1118, Emacs 329/329, corpus 1563 / 31,
   `test-integration-uvm` 15/15, `perf-check` (small / uvm / gen_tb /
   uvm_src) no regression.

   **S2-S6 are done** (2026-11-07; plan.md §6.34 has each outcome):
   - S2: `ProjectRefresher` (`src/db/project_refresher.h`), schema v18
     (`project_info`, `project_units`, `unit_checks`). Removed files go,
     library units are kept fresh, and cross-file checks re-run only for
     names that changed. `--build-db` is a refresh.
   - S4: every compile runs on `CompileQueue`. A project loads in the
     background, ordered by a text pre-scan. Cross-file diagnostics are
     held back while indexing, and progress is reported. A request on a
     document waits only for its own compile, answered off the message
     thread. `svlsp.waitForIndexing` exists, and the Emacs helper
     `svlsp-test/wait-for-lsp` calls it.
   - S3: `"database"` / `-svlsp_db` / `initializationOptions.svlsp.database`.
     Modes: writer (`DbLock`), read-only while a `--build-db` runs, a
     memory copy beside another server (D2). WAL. `--build-db` gained
     `--wait`.
   - S5: one transaction per commit (savepoints); requests on a file DB
     read through a second connection.
   - S6: `didChangeWatchedFiles` (500 ms coalescing), `svlsp.refresh`
     (`--rehash`), and docs/usage.md (indexing, the project DB, watching,
     a `post-checkout` hook).

   Numbers: `gen_tb` first diagnostics 8.4 -> 1.8 s; `gen` `--build-db`
   on disk 59 -> 8.4 s; every `refresh_perf` step on `gen` and `uvm`
   matches a fresh build. Open: the whole `gen_tb` load is 10.9 s against
   8.4 s (queue overhead, S8 candidate). Unit 1141/1141, Emacs 335/335
   (test_54, test_55 new), corpus 1563 / 31, `test-integration-uvm`
   15/15, `perf-check` no regression.

   **S7 is done** (2026-11-07): `checkLibraryDb` (stat first, hash only
   what changed). A stale `libraryDbSources` cache is rebuilt from a copy
   and re-attached. A stale `libraryDbs` archive is warned about once.
   `svlsp --build-db ... --check` is for CI. Unit 1145/1145, Emacs
   335/335.

   **S3b is done** (2026-11-07): a project without `"database"` gets
   `$XDG_CACHE_HOME/svlsp/<hash>.db`, and `":memory:"` opts out. The unit
   tests (a Catch2 listener), `emacs-test-daemon.sh` and `lsp_perf.py` each
   give the server a fresh cache of their own. The shared Emacs server now
   runs on a file DB, through the S5 reader. Unit 1146/1146, Emacs
   335/335, `perf-check` no regression.

   **S8 measured** (2026-11-07): `--build-db --jobs N` parses units in
   parallel. The parses are checked before each in-order commit, and the
   result equals a serial build row for row. The default is 1, because
   commits are the bottleneck: on `gen` that is 4.8 s of commits, mostly
   cross-file checks, against 4.2 s of parsing, so 4 jobs reach only
   8.4 -> 7.4 s. The content-addressed cache is not built (too large for
   the gain). Unit 1147/1147, Emacs 335/335, corpus 1563 / 31.
   Possible next steps, in plan.md §6.34 S8:
   - defer a first load's cross-file checks to its end and run them on
     several readers;
   - profile the server load's per-unit overhead (10.3-10.9 s against
     8.4 s on `gen_tb`).
2. **plan.md §6.35 done** (2026-11-08, P0-P4): include errors
   as diagnostics. Before it, a missing, cyclic or unreadable `` `include ``
   was silent: the preprocessor's errors were position-less strings that
   nothing published. Decisions I1-I4 (2026-11-08):
   - Error for not found, a cycle, the depth limit or an unreadable file;
     a malformed directive was a Warning until §6.36 made it an Error;
   - nothing reported for files outside a project;
   - the other preprocessor errors came in P4;
   - the range covers the directive.

   Stages: P0 counts the errors on the corpus first, P1 gives them
   positions, P2 makes them diagnostics with source `'include'`, P3 is an
   Emacs round trip, and P4 (optional) covers the other preprocessor
   errors.

   **P0 is done** (2026-11-08; plan.md §6.35 "P0 outcome"): 0 include
   errors on UVM, `gen` A / B, the four fixture projects and `uvm_tb.sv`.
   UVM's only other errors are 19 "undefined macro" hits on
   `` `ifndef `` / `` `endif `` / ..., from conditionals inside `` `define ``
   bodies (the known gap). P4 now fixes that gap first, then reports the
   other errors (decided 2026-11-08). Before P1, the `[include-errors]`
   unit cases (`test_sv_preprocessor.cpp`) pin every include error kind.
   They found that guarded headers including each other are reported as a
   cycle, a false Error once P2 lands.

   **P1 is done** (2026-11-08; plan.md §6.35 "P1 outcome"): every
   preprocessor error is a `PreprocessorError` with kind, file, line and
   range, and a file may be on the include stack twice, so guards work.
   Unit 1159/1159, Emacs 335/335. `test_37` is flaky in full runs (2 of 3
   failed, passes alone).

   **P2 is done** (2026-11-08; plan.md §6.35 "P2 outcome"): under a
   project config, include errors are `'include'` diagnostics on the file
   holding the directive, over the directive (Error; Warning when
   malformed). That needed **schema v19**: `diagnostics.end_col` /
   `ParseError::endColumn`, a real range for the first time. No change on
   UVM / `gen`. Unit 1169/1169, Emacs 335/335, `test-integration-uvm`
   15/15, corpus 1563 / 31, `perf-check` no regression.

   **P3 is done** (2026-11-08): `test_56_include_errors.sh` covers the
   missing include, the file written, then the file deleted, and
   docs/usage.md has an "Include errors" section. Emacs **338/338**. **P4
   is next**: evaluate conditionals inside `` `define `` bodies (UVM's 19
   false "undefined macro" sites), then report the other preprocessor
   errors as `'preprocess'` diagnostics.

   **P4 is done, so §6.35 is done** (2026-11-08; plan.md §6.35 "P4
   outcome"):
   - conditionals in `` `define `` bodies are evaluated at each use, and
     macros are no longer expanded inside string literals;
   - UVM's 19 errors are gone, and so is one phantom Signal (corpus symbol
     pin 18737 -> 18736);
   - the other preprocessor errors are `'preprocess'` diagnostics, all
     Errors (an undefined macro too, decided 2026-11-08).

   Unit 1187/1187, Emacs 339/339, `test-integration-uvm` 15/15, corpus
   1563 / 31, `perf-check` no regression.
3. **plan.md §6.36 is done** (2026-11-08): `` `include `MACRO `` is
   expanded with the macros defined at the directive, function-like ones
   included. An undefined macro, or an expansion that isn't one file name,
   is an Error over the reference. Every include error is an Error now,
   since I1's malformed Warning is gone. The S1 cache needed nothing new.
   Unit 1198/1198, Emacs 340/340, `test-integration-uvm` 15/15, corpus
   1563 / 31, `perf-check` no regression.
4. **plan.md §6.37 is done** (2026-11-14, 4eba985): `import
   p::x;` / `export p::x;` of a name `p` doesn't provide is an `'import'`
   Warning over the name ("'x' is not declared in package 'p'"), and an
   unknown package is one over the package name. Found on the user's
   `policy` project, where only the uses were flagged. It needed rows for
   `sequence` / `property` / `let` / `checker` (new leaf kinds) and
   `nettype` (a Typedef), and `export *::*` recorded (package `*`).
   Unit 1212/1212, Emacs 342/342 (test_57 new), `test-integration-uvm`
   15/15, corpus 1563 / 31, UVM `--build-db` 0 diagnostics. `perf-check`
   uvm flags edit -> diagnostics against its 2026-10-26 baseline, but HEAD
   measures the same: refresh the baseline.
5. **plan.md §6.38 is done** (2026-11-15, 602e419): `svlsp --socket` (what the
   editor starts) relays stdio to a per-project server on
   `/tmp/svlsp-$UID/<hash>.sock`, starting one (`svlsp --daemon`) if none
   listens. The server outlives the editor (24 h idle timeout), one editor
   at a time. Plain `svlsp` is stdio as before. Unix socket only, no TCP
   (user's decision). Unit 1230/1230, Emacs 346/346 (test_58 new).
6. **plan.md §6.39 is done** (2026-11-19): tested on lowRISC ibex
   (`~/src/ibex`, a UVM testbench; `.svlsp.json` from `ibex_dv.f`),
   333 false diagnostics -> 6 Warnings. Preprocessor: `/* */` across
   lines, `//` inside macro calls and continued defines, empty arguments
   take defaults, string defaults. Grammar: cross bins `;`, `q[1:$]`,
   top-level `bind`, `1'b 0`, `foreach (a[i][j])`, hierarchical cross
   items. An unresolved instantiation in an if/case generate branch is a
   Warning (schema **v20**); no "different scopes" note on macro-only
   headers. Load time: untyped ports (`input clk_i,`) no longer fail SLL,
   and `generate_item` / `continuous_assign` lost their overlapping
   alternatives: ibex load 155 -> 73 s, `--build-db` 149 -> 63 s. Unit
   1251/1251, Emacs 346/346, corpus 1563 / 31, UVM `--build-db` 0
   diagnostics, `test-integration-uvm` 15/15, `perf-check` ok. Follow-up:
   a time literal is one token (`1ns`, unit touching the number), so SLL
   no longer reads `##1 a` as `##(1a)` -- 0 SLL errors on ibex and UVM.
Second follow-up:
   a name's dots belong to `hierarchical_identifier` alone (no `.member`
   in select, no `primary '.'`), so SLL stops reading at every `a.b` --
   cold ibex parse 49 -> 40 s, UVM 103 -> 72 s, `--build-db` 63 -> 55 s.
   `tools/sv_tests_compare.sh` (sv-tests, old vs new grammar) for every
   grammar change: 0 regressions here. Then system calls take one
   argument list and `##` a number/name/`( ... )`: ibex cold parse 37.9 ->
   26.4 s, `--build-db` 38 s. Then `if` and `action_block` share one
   `else` rule (`statement_else`), no else-if loop: ibex 27.4 -> 19.7 s,
   `--build-db` 30 s. Then nets get their own data type rule
   (`net_data_type_or_implicit`), so no `#` follows a data_type: UVM cold
   parse 48.8 -> 7.2 s (2.6 GB -> 348 MB), ibex 20.8 -> 13.6 s. Then
   calls are tf_call only (a name takes parens only when dotted) and casts
   a `cast_tail`: ibex 15.1 -> 5.9 s, UVM 7.5 -> 2.9 s, ibex `--build-db`
   10.9 s. Then an implicit data type needs `var` (a block's `x = 1;` is a
   statement, not a declaration) and mintypmax shares its expression: ibex
   6.0 -> 4.9 s, `--build-db` 9.6 s / 164 MB. Left open
   (plan.md §6.39): cold prediction is now flat (top decision ~0.36 s of
   ~4 s on ibex). Then `property_expr` implications share one alternative
   (adds `#-#`) and SVA/let formal port types are optional rather than
   empty, fixing an SLL failure on untyped ports: ibex 4.78 -> 4.17 s,
   `--build-db` 8.8 s / 151 MB. Untried: the `( ... )` overlap in SVA.
7. **plan.md §6.40, debugging** (2026-11-20..24): D1 library DB attaches
   reported (missing / unusable ones warned, never created empty); D2
   `saveWaitTimeoutMs`; D5 a note at an `include whose file has errors;
   D6 symlinks resolved inside svlsp (`pathnames::canonical`, URIs back
   through `clientUri`); D8 pre-includes (`-svlsp_preinclude`,
   `"preincludes"`); **D9** (2026-11-24): a commit re-checked every
   `'reference'` / `'import'` warning in the project -- a user's big
   project ran 12 h at 100% CPU (found with `tools/svlsp-sample.sh`). Now
   only the warnings naming what the unit declares (all with an `export`),
   and a load's commits defer that to one `refreshDeferred()` in
   `ProjectRefresher::finish`. Generated 400-unit project: `--build-db`
   162 -> 1.3 s. Open: D3 `svlsp.status`, D4 `find-cxx20.sh` diagnostics,
   D7 documentSymbol size in Emacs.
8. **plan.md §6.41 done** (2026-11-24): `` `pragma protect `` envelopes
   (and VCS `` `protected ``) are blanked in pass 1 instead of being a
   syntax error; each is recorded with its scope (schema **v21**,
   `protected_regions`, also in library DBs). A name that doesn't resolve
   while one is in reach is an Information note ("...; it may be declared
   in protected code (ip.sv:2)") -- types, imports, instantiations; off
   with `initializationOptions.svlsp.protectedNotes: false` /
   `--build-db --no-protected-notes`. Next (user's intent): build the
   encrypted IP into a library DB.
9. **plan.md §6.42 done** (2026-11-25, 6d6ef4a): LL cost on files with a syntax
   error. Three ties the parse already broke to the lower alternative
   were narrowed out of the higher one (`subroutine_call`'s name form,
   `variable_decl_assignment`'s class / dynamic-array forms without `new`,
   `primary`'s `package_scope`): LL on all of UVM 8.0 -> 2.1 s, one typo in
   the UVM unit 11.5-12.7 -> 4.4-5.2 s; walk_dump identical on UVM and
   ibex, sv-tests 0 regressions, unit 1303/1303, Emacs 357/357, corpus
   1563 / 31, `test-integration-uvm` 15/15, `perf-check` ok. Left: type-or-value ties on a bare name
   (`data_type`, `system_tf_argument`, `param_expression`; 2.6 s of LL
   prediction on UVM), which the walker reads. Profile with
   `tools/grammar_profile.sh -- --profile --where D`.
10. **plan.md §6.43 done** (2026-11-29): one macro scope for the project,
   in compile order. A listed file starts from the macros the files
   before it left (config defines, then each earlier file's effect), for
   `ifdef` and expansion alike. A `define in a package outlives
   `endpackage`; a guarded header is read by the first includer only.
   Each unit stores its macro reads (`macro_reads`, schema **v23**) and
   effect (`unit_checks` 'macro_effect'). A later unit recompiles only
   when a read's answer changes; that covers reordering and several files
   sharing one guard. Definition / hover / signature help open the define
   in effect at the use (`inheritedMacroAt`). ibex: same diagnostics,
   +6 correct symbols (INC_ASSERT seen by later files), build 8.2 s (was
   8.9). Verified: unit 1318/1318, Emacs 360/360 (test_65 new), corpus
   1563 / 31, perf-check small / uvm ok. Not confirmed on the reporter's
   own project (not available).
11. **plan.md §6.20 done** (2026-11-29): external read-only DB access.
   Schema **v22** adds seven `v_*` views (`v_design_units`, `v_instances`,
   `v_ports`, `v_classes`, `v_class_members`, `v_imports`,
   `v_diagnostics`), the stable interface for other programs, documented
   in docs/db-schema.md. `tools/svlsp_graph.py` reads a DB or a project
   config and writes one HTML page: RTL hierarchy, testbench, UVM
   structure, class hierarchy. It classifies testbench vs RTL and each
   class's UVM role, and shows why. Tests: unit `[db-views]`, `make
   test-tools` (new target). Verified: unit 1308/1308, Emacs 356/357
   (test_37 flaked once in the full run, 3/3 alone), corpus 1563 / 31. The DB holds no port connections, so the page
   shows instantiation, not nets.

What §6.42 changes for other work:
- In `subroutine_call`, an undotted name with call parens or nothing after
  it is only a `tf_call` / `paren_less_tf_call`; in `primary`, `p::x` is only
  the class_scope alternative (`$unit::` aside). A new form there must not
  tie with those again: unit `[ll-ambiguity]` counts LL ambiguities per
  rule (`llAmbiguities`) -- add the form to its source.
- `variable_decl_assignment`'s `class_variable_identifier` /
  `dynamic_array_variable_identifier` alternatives exist only with their
  `= new`; a bare name is always `variable_identifier`.
- An undotted call with `with` (`f(1) with (...)`) is a syntax error.

What §6.43 changes for other work:
- A file of a config's list is compiled with `SvPreprocessor::inherit`
  (the macros the files before it left), not `define(name, value)` per
  config define. Its result depends on the files before it. Tests that
  compile listed files one by one with `ctrl.compile` see what earlier
  *stored* units left (a unit never compiled leaves nothing).
- Every macro lookup in the preprocessor goes through `MacroMap::find` /
  `count` (they record reads). A new lookup site must use them, not the
  raw map, or a dependency is missed.
- `inheritedMacros` leaves out the macros the file defines itself (its own
  guard). Don't "fix" that: it keeps a listed header's records.
- After any commit, call `takeMacroDependents()` and compile those units
  (the refresher and the server do). A new compile loop must too.
- A config's file order is now an input: reordering recompiles the units
  whose reads change.

What §6.20 changes for other work:
- Schema **v22**: `db::VIEWS_DDL` / `VIEWS_DROP` (schema.h). `initSchema`
  drops the views before migrating and re-creates them after, so a
  migration may change a column a view reads. A test that reshapes a DB
  with `ALTER TABLE ... DROP COLUMN` must run `db::VIEWS_DROP` first
  (SQLite refuses to drop a column a view reads).
- The views' names and columns are a promise to external tools: add
  columns at the end or new views, never rename or remove. A change to
  `symbols`/`instantiations`/`files` that a view reads needs the view
  updated in the same change; unit `[db-views]` pins their rows.
- `ProjectRegistry::defaultDatabasePath`'s formula is now documented
  (docs/db-schema.md) and pinned by a unit case; changing it breaks
  external readers.

What §6.41 changes for other work:
- Schema **v21**: `protected_regions(file_id, line, end_line, scope)`,
  written per unit file at commit. `StripResult` and `PreprocessorResult`
  have a new last member (`protectedRegions`): structured bindings of
  them need one more name.
- A new check that reports an unresolved name should ask
  `SymbolDatabase::protectedRegionReaching` and `markProtected`, as the
  type, import and instantiation checks do. A note's message carries
  `isProtectedNote`'s marker.

What §6.38 changes for other work:
- A daemon builds a **fresh `LanguageServer` per session**; anything
  that should survive a reattach lives in `main` (the `ParseWorker`) or
  on disk (the project DB). Its destructor must stay prompt: a
  reconnecting editor waits at most 5 s for the old session's teardown.
- The daemon blocks SIGTERM / SIGINT / SIGHUP in every thread; a new
  child process that should get signals must unblock them before `exec`
  (the parse worker does it in `main`).
- SIGPIPE is ignored in every server mode: a write to a gone client is
  an `lsp::io::Error`.

What §6.37 changes for other work:
- New kinds **`Sequence`, `Property`, `Let`, `Checker`** (leaf rows, not
  Value / Callable / TypeLike); a `nettype` is a `Typedef`. Anything
  switching on kind strings must consider them.
- `ImportRecord` has `column` / `pkgColumn` (last members; in
  `parse_worker.cpp`'s encoding). `export *::*` is an ImportRecord with
  package and item `"*"`.
- Diagnostics have the source `'import'` (Warning, subject `"p::x"`, held
  back while indexing); `unit_checks` kind `"imports"`. It runs only with
  a TypeChecker set, like §6.21's. `SubjectDiagnosticRow` has `message`.
- The inputs key's `types` field is `types+imports`: every unit compiled
  before misses the cache once.

What §6.35 changes for other work:
- Diagnostics have the sources `'include'` and `'preprocess'` (neither
  held back while indexing), written only under a project config.
- `ParseError::endColumn` / `diagnostics.end_col` (schema v19) give a
  diagnostic a range; 0 keeps the old one-character range. A new
  `ParseError` field goes into `parse_worker.cpp`'s encoding, and no
  comment may sit between the last two `diagnostics` columns in the DDL
  (SQLite's `DROP COLUMN` rewrites that text).
- A preprocessor error is a `PreprocessorError` with a `Kind` and a
  position; a file may be on the include stack twice (include guards).
- `make test-integration-uvm` needs an absolute `SVLSP_BIN`.

What C2 changes for other work:
- **Grammar edits are checked with the harness**: `tools/grammar_profile.sh
  [--grammar FILE] [--input slice|uvm|FILE] [-- --sll --profile --sort ctx
  --where D]` (time, errors, decision table with context sensitivities)
  and `tools/walk_dump.sh` (svlsp's walker on that grammar; diff two
  dumps; was `--walk-dump` before §6.47 S4). The scripts live in
  `lib/svfront/tools/`; svlsp's `tools/` ones are wrappers. A
  grammar change must stay SLL-clean: under SLL a tie goes to the lowest
  alternative and a rule end assumes the global FOLLOW, so the greedy
  alternative goes first and must be able to finish what it starts (plan.md
  C2, *Why SLL went wrong*). Unit case "[sll]" pins the known shapes.
- `SvTreeWalker::walk` takes `ParsePrediction` (default `TwoStage`; `LL` /
  `SLL` for tools and tests). A file with a syntax error is parsed twice
  (SLL up to the error, then LL), with exactly LL's errors and records.
- Calls: `tf_call` is undotted and needs parens; `paren_less_tf_call` is a
  call statement without them; a dotted call is a primary name with call
  parens (no Tf_call); `class_scope` spells out its class type
  (`classScopeName`, not `classTypeName(cs->class_type())`).
- A subroutine body ended early by a syntax error keeps its scope to its own
  `endfunction` / `endtask` (`bodyStop`).

What the symlinked-path fix changes for other work:
- Turn a stored path into a URI only with `pathToUri`, never
  `lsp::FileUri::fromPath` (it resolves symlinks, so the URI wouldn't
  match the client's). Since plan.md §6.40 D6: stored paths are
  canonical; a URI sent to the client goes through `clientUri` (the
  client's own name), `pathToUri` only for the server's own keys; a new
  handler taking a document URI calls `toInternal` first; a new path
  from a config or an include goes through `pathnames::canonical`.

What the fail-closed callee check changes for other work:
- The missing-argument diagnostic is only as good as `resolveSymbolAt`:
  a call it can't resolve exactly is not checked. A resolver gap now
  hides a check instead of risking a false warning.

What §6.24 changes for other work:
- The build is warning-free (g++-13, debug and release), and debug
  builds use `-Werror`: a new warning fails the debug build. Release
  doesn't, so check a release log with `grep -c warning:` too.
- A new vendored or generated target gets `-w` and, if svlsp code
  includes its headers, `svlsp_system_includes(<target>)` (CMakeLists.txt).

What §6.21 step 3 changes for other work:
- `'reference'` diagnostics (Warnings, severity 2, subject = the written
  type name) are written only for files compiled under a project config,
  and refreshed across files after every commit
  (`refreshTypeRefDiagnostics`); `commit` / `compile` report the files it
  changed in `refreshedFiles`, which the server republishes. A new caller
  that publishes a compile's diagnostics must republish them too.
- A new controller (production, or a test expecting the warnings) must
  `setTypeChecker(checkTypeRefs)`, as `setCalleeResolver`.
- New kind **`Covergroup`** (leaf row). New type-declaring kinds must join
  `KindFilter::TypeLike` or every use of them is flagged.
- `SymbolDatabase::scopeSpansOf` / `scopeAt` must stay in step with
  `scopeAtPosition` (a unit case compares them at every position).

What §6.21 step 2 changes for other work:
- `WalkResult::typeRefs` is the last member; a new WalkResult member goes
  after it (the listener tests' structured bindings list them in order)
  and into `parse_worker.cpp`'s encoding.
- A new declaration site that writes a type must call `recordTypeRef`, or
  step 3 never checks it. Never record from a generic `data_type`
  listener (`$bits(sig)`, `#(.W(N))`, `arr[SIZE]` parse as data_types).

What §6.21 step 1 changes for other work:
- New kind **`TypeParameter`**: anything switching on kind strings must
  consider it. It is not a value (`KindFilter::Value` excludes it);
  `resolveTypeName` follows its detail (the default type) where it is
  declared -- and so does a `T::` qualifier through `resolveQualifierScope`
  (`T::type_id` resolves into a class default; fails closed for `int`).

What the §6.30 leftovers change for other work:
- New kinds **`Modport`** and **`Clocking`**: their `detail` lists their
  members ("input data, import drive, clocking cb"; `viewMemberNames`),
  which are *not* rows -- resolve a member through `Resolver::memberOf` /
  `viewMembers` (the enclosing scope's row), never
  `findSymbolsInScope(<view scope>)`.
- `resolveTypeName(..., valueType=true)` returns the Modport row for
  `intf.mp` when there is one.
- A `$root` receiver is `ReceiverType{nullopt, "$root"}`.

What C9 changes for other work:
- A server compile goes through `compileCurrent`: never call
  `CompilationController::compile` while holding `m_dataMutex` (it would
  hold it across the parse again), and take `m_compileMutex` before
  `m_dataMutex`, never the other way round.
- Between a compile's prepare and its commit, requests and notifications
  run against the previous compile's DB state; a new controller step that
  reads the DB belongs in `prepare` or `commit`, not `parse`.

What C4 changes for other work:
- A resolver lookup of one name passes it down: `findSymbolsVisibleAt`
  and `findSymbolsInScope` take an optional `name`. Leave it out only
  where every row is wanted (completion).
- `findSymbolsVisibleAt` sorts stably: rows that tie on (scope length,
  name) keep the arms' order (the cursor's file, the chain's packages,
  the rest).

What the worker changes for other work:
- Nothing in the server parses any more unless `--in-process-parse`; the
  ANTLR statics live in the worker. Unit tests and `--build-db` parse
  in-process (`CompilationController` without a walker).
- A new WalkResult / ParseRecord / ParseError / ... field must be added to
  the encoding in `parse_worker.cpp` (put/get pairs), or it is silently
  dropped by the worker; the round-trip unit test only covers fields the
  fixture sets.
- unit_tests depends on the svlsp target (SVLSP_EXE) for the worker tests.

Verified 2026-10-24 (C1 final): unit 1041/1041, Emacs 309/309, `make
test-integration-uvm` 13/13 (release), perf-check small + uvm no
regression, uvm_src as in plan.md. (C7 + C5: UVM corpus 1563 / 31, log
`build/release/corpus_2026-10-23.log`; the corpus parses in-process, so C1
doesn't touch it.)

Main findings: the library-DB workflow is cheap (55 MB, all p90 <= 15 ms);
the old "completion response size" item was Emacs GC (closed); a live
compile of UVM costs ~14 min and 6.8 GB **and the server keeps 6.6 GB**
-- all in ANTLR full-LL prediction and its static caches (the grammar's
`primary` ambiguities). C1 (done) bounds the server's resident memory;
C2 (done 2026-10-25) cut the compile time ~8x and the peak to 2.9 GB.

For code reviews: `make perf-check` (small + uvm against
`tests/perf/baselines/`, same machine for timings); refresh a baseline
on the base commit with `make perf-baseline SCENARIO=...`. Before a
resolver or completion change lands, also run
`PERF_SCENARIOS="small uvm uvm_src gen_tb uvm_src_db"` (gen_tb's many
packages and classes show qualifier costs the others don't), and on AC.

What the receivers change (2026-10-21) needs other work to know:
- New kind **`Instance`** (module/interface/program instance; scope = the
  enclosing unit, detail = type, `$fixed_array:` per unpacked dim). It
  maps to SymbolKind Object / CompletionItemKind Module, shows in
  document symbols and completion. Not a declare-before-use subject.
- Signal/Port/Typedef/Function details now carry interface types:
  `intf` or `intf.mp` for `virtual [interface] intf[.mp]` and ANSI
  interface ports (`interface` for a generic one). Strip `.mp` before
  resolving (`resolveTypeName(..., valueType=true)` does).
- `Resolver::typeOfRow` returns `ReceiverType{owner, builtin}` (public in
  `symbol_resolution.h`; `resolveReceiverType` exports the chain walk).
  The owner can be a Class, a struct Typedef, an inline-struct
  variable/member, a design unit or a Block -- not only a Class.
- Dot completion uses `resolveReceiverType`; `resolveChain`,
  `resolveFirstSegment`, `resolveMemberSegment`, `membersAcrossChain` are
  deleted. `splitLayers` / `isContainerDimensionTag` are public in
  `symbol_utils.h`.
- A bare name exactly at a recorded declaration's position resolves to it
  (exact) even when no lexical chain reaches it (struct members).
- Disclosed then, closed 2026-10-27 (§6.30 leftovers): modports / clocking
  blocks, `$root`, named blocks after a module receiver.

Finished and committed 2026-10-19 (4e8a10d): `typedef class` rows +
declare-before-use (plan.md
§6.30, "Follow-up: forward typedefs and declare-before-use", with its
*Performance* and *Verification* bullets). Forward typedefs are fallback
Typedef rows (detail = the keyword); `findSymbolsVisibleAt` ends with
`keepDeclaredBefore`, which drops names declared after the cursor in the
compilation unit's include order. Performance: an instrumented A/B showed
the filter's own time was the whole overhead (a `std::set` of copied
pairs for every row); after rewriting it to mark-then-compact with
forward-row-only key sets, references(`get_name`) on the corpus is
3.66 s -> 3.85 s (+5%, was +17%). Verified: unit 1016/1016, Emacs
295/295 (test_46), UVM corpus 1563 / 31 cases, `--build-db` +201 Typedef
rows (18440 symbols; corpus `uvm.db` swapped in, the previous one is
`uvm.db.v16.bak`), `make test-integration-uvm` 13/13.

What the 2026-10-15 session did on top of the 2026-10-13 tree:
- The 2 failing UVM corpus cases were not bugs. The `uvm_comp` prefix
  case's 21 "non-prefix" items are legitimate fuzzy (subsequence) matches
  from the rest of `uvm_pkg` (`uvm_port_component`, `UVM_TLM_COMPLETED`,
  ...), now visible through "Part 1b"; the case now checks that every
  item fuzzy-matches and prefix matches rank first. The empty-prefix
  case's anchor (line 59, column 0) is now before the class name, in the
  package: it moved into the class body (line 60, pinned 1042), and a new
  package-level case pins line 59 column 0 (795). Both lists diffed.
- Found by the `--build-db` check and fixed: an included file with no
  tokens of its own (UVM's wrapper files `tlm1/uvm_tlm.svh`,
  `comps/uvm_comps.svh`, ...) got include scope `''` even inside
  `package uvm_pkg`, so opening one would have compiled its includees
  unscoped. The walker now gives such a file the common prefix of the
  scope stacks at the tokens around its lines (`visitTerminal` /
  `scopeGapBefore`, seed scope at the ends); unit case "a file with no
  tokens of its own gets the scope it is included in".

Verified 2026-10-15: unit **1004/1004** (debug); Emacs **292/292**; UVM
corpus **1903 assertions / 31 cases**, all passing (log
`build/release/corpus_2026-10-15b.log`); `--build-db` symbols identical
(18239), v16, 165 include_sites rows (146 `uvm_pkg`, 19 file-level macro
files + `uvm_pkg.sv`); corpus `uvm.db` swapped in (the previous one is
`uvm.db.blocks.bak`); `SVLSP_BIN=$PWD/build/release/svlsp make
test-integration-uvm` **13/13** (probe-empty now 1067 items).

Committed 2026-10-08: block scopes (5bea2b8 + c14574c; plan.md §6.30,
"Follow-up: block scopes"). `begin`/`end`, `fork`/`join` and generate
blocks and for/foreach loops are scopes (kind `Block`, no schema change),
and loop variables are recorded. Verified: unit 986/986, Emacs 285/285
(test_44), UVM corpus 1147 / 30 cases (pinned symbol count 15731 ->
18239), `--build-db` +2508 rows (1872 Block, 636 loop variables; corpus
`uvm.db` rebuilt, the v14 one before blocks is `uvm.db.v14.bak`), `make
test-integration-uvm` 13/13.

**Latency benchmarks (2026-10-19, fc48120):** `tools/lsp_perf.py`
(svlsp alone) and `tests/perf/emacs_perf.sh` (through lsp-mode) time the
same scenarios (`tests/perf/{uvm,small}.json`) against budgets from the
response-time literature (`tests/perf/README.md`). UVM testbench on the
library DB: every request's p90 is under 100 ms in both; the slowest is the
1067-item empty-prefix completion (server 9 ms, 155 KB; Emacs 47 ms raw,
85-90 ms through capf). Edit -> diagnostics is 370 ms standalone, 860 ms in
Emacs (lsp-mode's breadcrumb flushes the delayed didChange at 0.5 s idle)
and **1.35 s with the breadcrumb off** (lsp-mode's 1.0 s full-sync delay)
-- over the 1 s flow budget; incremental sync would avoid that delay.
Found while writing them:
- **Library locations point at the wrong file** -- fixed 2026-10-26
  (plan.md §6.33 C8; see "Current state").
- **didChange blocks the message loop during a compile** -- fixed
  2026-10-26 (plan.md §6.33 C9; see "Current state").

**Closed 2026-10-22: completion response size** (plan.md §6.33, F2/T3):
the server is fast (9 ms); the Emacs cost was garbage collection at the
default `gc-cons-threshold`; with 100 MB the 1067-item completion is
22 ms through capf. Compacting `data` saves < 1 ms -- not done.

Committed 2026-10-06: the small §6.30 follow-ups (e719dcd; plan.md
§6.30, "Follow-up: the constructor and out-of-class completion gaps") --
`return new(...)` and `new` passed as an argument resolve to the right
constructor (hover/definition/references/signature help), `super.`
inside a constructor offers `new`, and bare-name completion in an
out-of-class body in another file offers the class's own members.
Verified: unit 948/948, Emacs 276/276, `make test-integration-uvm` 13/13
(release), UVM corpus 1145 / 30 cases (unchanged). No walker change, so no
`--build-db` rerun.

Committed 2026-10-05/06: function/task arguments as dot receivers
(2fd1afa), the opt-in Emacs UVM completion test (7a784d9), docs
(1837759) -- plan.md §6.30, "Follow-up: a function/task argument is a
dot receiver" and "Emacs test against the UVM library DB". Verified:
unit 942/942, Emacs 273/273, `make test-integration-uvm` 13/13 (debug
and release), UVM corpus 1145 / 30 cases, `--build-db` changed only
in 190 Port details (dims added).
- Run the UVM Emacs test with `make test-integration-uvm`; profile with
  `SVLSP_BIN=$PWD/build/release/svlsp make test-integration-uvm`. Its
  default library DB is `<corpus>/uvm.db`, rebuilt 2026-10-30 with
  type parameters (§6.21 step 1; before it `uvm.db.c10.bak`, 2026-10-26
  with absolute paths, C8; before that `uvm.db.relpaths.bak`, 2026-10-19 with
  forward typedefs; v16 before them `uvm.db.v16.bak`; v14 with block scopes `uvm.db.blocks.bak`, before
  blocks `uvm.db.v14.bak`, v13 `uvm.db.v13.bak`, v11 `uvm.db.v11.bak`);
  rebuild it after any
  change to what the walker records.
- Port details now carry unpacked dims after `PARAM_DEFAULT_VALUE_SEP`:
  test for a default with `portHasDefault`, read the type with
  `portValueType`, display with `displayDetail` -- never test for the
  separator alone.

Committed 2026-10-05: dot completion filters `local`/`protected` members
by the cursor's class (f80648e + a2a7af6; its corpus case passed 2026-10-06).

Committed 2026-10-05: completion skips an ancestor's `local` members,
schema v13 (plan.md §6.30, "Follow-up: an ancestor's `local` members
aren't offered by completion"). Verified: unit 935/935, Emacs 272/272,
UVM corpus 1127 assertions / 28 cases (the empty-prefix case lost
exactly the 7 ancestor `local` members, 331 → 324, now pinned),
`--build-db` unchanged apart from size. Also fixed with it: test_39's
multi-level `::` case read diagnostics after a fixed `sit-for 2` while
its fixture compiles in ~2.7 s under ASan; it now polls (up to 15 s).

Committed 2026-10-04: the missing-argument check resolves callees with
`resolveSymbolAt` (plan.md §6.30, "Follow-up: the missing-argument check
resolves callees with `resolveSymbolAt`"). Committed 2026-10-01:
per-source diagnostics, schema v12 (plan.md §6.21, "Prerequisite done";
047c71d + c0a6300) -- a live edit no longer wipes `LibraryResolver`'s
"unresolved instantiation" diagnostics. Verified together: unit 930/930,
Emacs 271/271, UVM corpus 1132 assertions / 28 cases, `--build-db`
unchanged (see baselines below).

Committed 2026-10-01: signature help resolves callees with
`resolveSymbolAt` (72a0b75 + b651a58; corpus 1132/28 passing).

Committed 2026-09-30, in order: the whole-`::`-qualifier
fix with multi-level `::` Emacs tests (340f590 + 9d4a8da), then the
typedef-scope fix and helper merges (0ffe00c + 9dbee21).

In short: a call's recorded qualifier (`CallRecord::calleeScope`,
signature help's `CallHeader::scope`) is now the whole qualifier,
`T::type_id`, not just `type_id`, so `BUSTYPE::type_id::create` (type
parameter) fails closed instead of resolving to the calling file's own
`type_id`. Not covered: a bare `type_id::create(...)` in a file with
several classes still uses the same-file tie-break. Emacs tests for
multi-level `::` (none existed) were added with it, and exposed a resolver
gap now fixed too: a class-scoped typedef as a middle segment
(`pkg::C::type_id::create`) is followed to its class, and definition on
that `type_id` lands on the typedef. A review follow-up (plan.md §6.30,
"Follow-up: a typedef's aliased type resolved where the typedef is
declared") fixed `baseClassChain` resolving a typedef's bare aliased type
by name instead of from the typedef's scope, and merged duplicated helpers
(`SymbolDatabase::scopeChain`, `pickSameFilePreferred`,
`Resolver::classInScope`). Then signature help moved onto `Resolver`
(72a0b75 + b651a58).

§6.31 (doc comments on declarations) is done and committed (plan.md §6.31,
"Implementation").

- Committed on `main`: everything through §6.30 and §6.29, including
  macro hover/definition/references/rename, and the comma-shorthand
  parameter fix (`function f(input int a, b)` now records `b` as
  `input int`; LRM 13.3 inheritance in `enterTf_port_item`), and
  constructors (recorded, resolved by context), typedef aliases followed
  to their class, inherited members in bare-name completion, and
  signature-help trigger characters (`(`, `,`; retrigger `;`), macros
  in workspace symbols, no completion inside comments/strings, and doc
  comments (§6.31) in hover, signature help and completion resolve.
- Test baselines:
  - unit: **1147 cases**, all passing (2026-11-07, §6.34 S8; 1146 with S3b; 1145 with S7; 1141 with S2-S6; 1118 with S1 file identity; 1100 on 2026-11-03, symlinked paths; 1098 with the fail-closed callee check; 1096 on 2026-10-31, §6.21 step 3; 1083 with step 2; 1077 with step 1; 1070 on 2026-10-27, library rename fails closed; 1067 with the §6.30 leftovers; 1059 with C10; 1053 with C9; 1051 with C8; 1048 on 2026-10-25, C4; 1047 with the C2 gap fixes; 1046 with C2; 1041 on 2026-10-24, C1; 1040 before the idle policy; 1031 with C7; 1029 on the receivers tree;
    1016 at 4e8a10d) (no `[!shouldfail]` known gaps left
    -- the `` `define `` references case passes since the macro follow-up)
  - Emacs functional: **335/335** (2026-11-07, test_54 / test_55 new and 3 §6.34 cases; 329 on 2026-11-03, test_53 new; 328 on 2026-10-31, test_52 new; 326 on 2026-10-30, test_51 new; 321 on 2026-10-27, test_50 new; 318 with test_49 new and 2 test_47 cases; 309 on 2026-10-23, test_48 new; 305 with test_47)
  - `make test-integration-uvm` (opt-in): **15/15** (2026-10-26: library definition and references checks)
  - UVM corpus (opt-in): **1563 assertions / 31 cases**, all passing
    (unchanged by the receivers change, 2026-10-22).
    (1903 -> 1563 with declare-before-use: in-class empty prefix
    1042 -> 714, package-level 795 -> 467, each dropped name checked to
    come later in include order; symbols pin 18239 -> 18440, docs 965.)
    (1147 -> 1903 with column-granular scopes + include context: the
    in-class empty-prefix list 325 -> 1042 (all of `uvm_pkg` visible),
    checked item by item, and a new package-level case at 795; diffed.)
    (+2: the `class` keyword in the empty-prefix list, 324 -> 325.)
    (+18: the dot-access case, 11, and the argument-receiver case, 7.)
    (1132 → 1127: the empty-prefix completion list lost the 7 ancestor
    `local` members, 331 → 324, diffed; then +2 for the pinned count's
    `m_inst_id`-absent / `m_inst_count`-present checks.)
    (+10: three §6.31 doc-comment cases -- prototype/body fallback, a
    tag-only method with no doc, and the corpus doc count pinned at 960.)
    (+16: the workspace-symbol macro case -- 4 fixed checks plus 2 per
    result for the 6 `uvm_info*` macros.)
    (1018 → 1106: +8 two definition cases -- typedef qualifier and
    `super.new`; +80 inherited items in the empty-prefix completion list,
    251 → 331, diffed.)
    (1031 → 1018 with constructors: the empty-prefix completion list lost
    13 leaked constructor arguments/locals, 264 → 251 items, diffed.)
    (499 at §6.30 step C → 388 at step D: the empty-prefix completion
    case checks each item and step D's (name, kind) dedup removed 124
    duplicates; +10 for §6.29 part A; +633 for the macro follow-up, whose
    references case checks each of its 313 locations.)
  - UVM corpus `--build-db`: **0 diagnostics since C2 (1 before), 119 s /
    2.96 GB since C2; 18737 symbol rows since §6.21 step 1 (288
    TypeParameter; 18441 before it, 18440 before the C2 gap fix) (1872
    Block, 511 Typedef incl. 201 forward), 553 macro rows, 166 files, 165
    include_sites rows, 965 symbol docs + 30 macro docs; 5.32 MB (5320704
    bytes), 14 min / 6.9 GB RSS**; identical after the receivers change
    (2026-10-22) (v16 before forward typedefs: 18239
    rows, 5.31 MB, `uvm.db.v16.bak`) (v14 before the
    include context: 163 files, 5.27 MB; before block scopes: 15731 rows,
    4.51 MB; 4.30 MB with `--no-doc-comments`) (~17 min, ~7 GB RSS; don't run it at the same
    time as the corpus tests, and a laptop suspend pauses either; when
    waiting on one from a script, don't `pgrep -f` its command line --
    the waiting shell's own command line matches)

**What §6.30 changed that other work must know about:**
- Hover/definition/references/rename all go through
  `src/lsp/symbol_resolution.h` (`resolveSymbolAt`, `resolveSymbolsAt`,
  `overrideFamilyId`). References and rename share
  `ReferencesProvider::findOccurrences`.
- `symbols.detail` for Signal/Parameter/Class keeps type qualifiers:
  `pkg_b::Item`, `base_p::Base`, `p::Outer::Inner`, `$unit::T`
  (`#(...)` dropped). Split layered details with `splitLayers`/
  `firstTypeLayer` (single `:` only), never a naive `:` split.
- `baseClassChain` accepts qualified names.
- A block's leading assignment (`x = 1;`) is no longer recorded as a local
  Signal declaration (`isMisparsedAssignment`) — 2514 phantom rows gone
  from UVM.
- New symbol kinds (step C): `Typedef`, `EnumLiteral`, `Member` (struct/
  union field, scoped `<chain>::<variable-or-typedef>` — never on a lexical
  chain), `Genvar`. Anything that switches on kind strings must consider
  them.
- Out-of-class method bodies (step D): `function void C::m()` is recorded
  in the class's scope (`p::C`, next to the extern prototype) and its body
  scope is `p::C::m`. So a prototype and its body share one Function name
  and one Port scope: collect a method's parameters with
  `SymbolDatabase::portsOf(scope)` (first declaration only), never a raw
  `findSymbolsInScope` + Port filter. `enclosingClassNameAt` and the
  resolver fall back to the scope chain to find the class of such a body.
- `fixtures/defref_top.sv` has appended sections of same-named decoys
  (`defref_pkg_b`, `defref_top_b`), step-C kinds (`defref_kinds`) and an
  out-of-class body (`defref_ooc_p`); append new cases after them.

**What block scopes (§6.30 follow-up) need other work to know:**
- Kind `Block`: a scope row, never a declaration a user points at.
  Named by its label, else `@<line>.<col>` of its first token; locals
  inside are scoped `m::f::@12.4` / `m::t::blk`. Anything listing rows to
  a user must skip Block (completion, document/workspace symbols do), and
  show a scope through `displayScope` (drops `@` segments).
- `scopeAtPosition` includes blocks; pass `withBlocks = false` for the
  enclosing unit/class/subroutine. `scopeKindAtPosition` never reports
  Block. Code that tests the innermost scope's last segment (like
  "inside `new`") must use the `false` form or walk the chain.
- Walker: blocks push frames through `enterBlock`/`exitBlock`
  (`m_blockFrames`), with `end_line` set at enter -- not
  `backpatchEndLine`.

**What scoped imports (schema v14, §6.32) need other work to know:**
- `imports.scope` / `ImportRecord::scope` / `ImportRow::scope`: the scope
  chain the import is written in ("" = compilation unit). Anything that
  reads imports must keep only those whose scope is on the position's
  scope chain (`findSymbolsVisibleAt`, `Resolver::lookupBare`), and a
  package's exports are the rows scoped to that package
  (`collectExportedImports`). A pre-v14 row has scope "" (file-wide).
- `scopeAtPosition`/`scopeKindAtPosition` include Program now.
- No comma in a schema comment directly above a column a migration test
  drops: SQLite's `DROP COLUMN` scans back to a comma to find the column.

**What the class-member access change (schema v13) needs other work to know:**
- `symbols.access` / `ParseRecord::access`: 'local', 'protected' or ''
  on a class member's own row (variables, the method or its extern
  prototype; never arguments/locals, never an out-of-class body row).
  `SymbolRow` does NOT carry it: read it with
  `SymbolDatabase::localMemberNames(scope)` (per class scope, by name,
  across attached DBs; a pre-v13 library DB contributes none). Adding it
  to the shared row projection would break attaching older library DBs.
- A schema migration test that reshapes the current DB down to an older
  version keeps newer columns, so each migration that adds a column
  skips the `ALTER` when it's already there (v12, v13, v14).

**What the missing-argument resolver change needs other work to know:**
- `CompilationController` runs the missing-argument check only with a
  callee resolver set: `setCalleeResolver(resolveCallees)`
  (`lsp/symbol_resolution.h`). A new controller in production code (or
  a test that expects missing-argument diagnostics) must set it.
- `SymbolDatabase::resolveMethod` is gone; `baseClassChain` stays
  (completion, `symbol_utils`).

**What per-source diagnostics (schema v12) changed that other work must know about:**
- `diagnostics.source` (`'compile'` default, `'library'`) and
  `diagnostics.subject`. `replaceDiagnostics(fileId, errs, source =
  "compile")` deletes only that source's rows; a new diagnostic producer
  picks its own source value rather than appending untagged rows.
- `'library'` rows are re-anchored on every recompile
  (`refreshLibraryDiagnostics`) and are part of `compile`'s return value.

**What §6.31 changed that other work must know about:**
- Schema **v11**: `symbol_docs(file_id, line, col, doc)` (WITHOUT ROWID,
  written by `replaceSymbols`) and `macros.doc`. Read a symbol's doc with
  `symbolDoc(db, row)` (symbol_utils; prototype/body fallback), not
  `db.docFor` directly, unless you want exactly that row's.
- `ParseRecord::doc` / `MacroRecord::doc`; `pushIdInScope` now takes the
  declaration ctx the doc is found around (null = no doc).
- A comment block directly above a declaration IS its doc now — a test
  fixture whose header comment sits right above a declaration changes that
  declaration's hover (test_26 hit this). Leave a blank line after a
  fixture's header comment.
- Completion items for DB symbols carry `data` {path, line, col, kind,
  scope}; the server advertises `resolveProvider` and answers
  `completionItem/resolve`.
- `CompilationController::setCollectDocs(false)` — from
  `initializationOptions.svlsp.docComments: false` or `--build-db
  --no-doc-comments` (which also tags the recorded build version, forcing a
  rebuild on a switch). Lazy `libraryDbSources` builds always collect docs.

**What the constructor follow-up changed that other work must know about:**
- Function rows named `new` now exist (scope = the class, body frame
  `<class>::new`). `new` is resolved only by context
  (`resolveNew` in `symbol_resolution.cpp`), never by name; completion
  skips these rows; rename refuses them; `overrideFamilyId` never merges
  constructors across a hierarchy.
- `T x = new(...)` / `v[] = new[n]` declarations are recorded now (they
  parse through `class_variable_identifier` /
  `dynamic_array_variable_identifier`): use `declaredVariable(vda)` in the
  walker, never `vda->variable_identifier()` directly.

**What §6.46 changed that other work must know about:**
- `portLabel` lives in `symbol_utils` now (with `CallableSignature`,
  `callableSignature`, `paramList`, `signatureLine`, `signatureBlock`).
  Any new place that shows a function's arguments uses these, and maps
  `ret`/`params` through `substituteFormals` when it has bindings.
- `SymbolDatabase::portsOfScopes(scopes)` answers many callables in one
  query; never call `portsOf` per item in a list. `firstPortSet` is the
  prototype + body de-duplication, public for a caller that already has
  the Port rows (document symbols).
- Hover on a Function/Task no longer contains `` `name` → `ret` ``: test
  checks on a callable's hover match the signature header.
- Completion: `buildCompletionItems(db, candidates, prefix, fuzzy,
  labelDetails, binder)`. A `Binder` is a closure returning
  `classMemberBindings`; it runs only when a kept item's scope has
  TypeParameter rows (`scopesWithTypeParameters`). Computing it on every
  completion cost +6 ms on `uvm` typing -- keep it lazy.
  `data.bindings` (formal -> actual) carries the substitutions to resolve.
- `getCompletion(params, db, text, fuzzy = true, labelDetails = true)`;
  the server passes the client's `labelDetailsSupport`
  (`ServerState::labelDetailsSupported`).

## Next up — candidates

- The "Other open work" list below.

What §6.29 changed that other work must know about:
- Macros live in their own `macros` table (schema v10: name, file, line,
  column, parameters, body), never in `symbols`. Whether a position is a
  macro name is decided from the text alone by `src/lsp/
  macro_resolution.h` (`macroNameAt`, `isMacroOccurrence`); hover,
  definition, references/rename and signature help all check it first and
  never fall through to the symbol resolver. A non-macro symbol's
  references skip macro-shaped hits.
- `blankCommentsAndStrings` now lives in `symbol_utils`.
- Signature-help lookup order: macro (`` `name( ``, never falls through)
  → keyword table (`sv_keyword_signatures.h`) → instantiation → bare call
  (DB, then the `$` table in `sv_system_tasks.h`) → dotted call.
- A `define-only header now gets a `files` row and is listed in
  `includedFiles`/`file_includes`, so editing it recompiles includers.
- Emacs fixtures: `ref_rename_sighelp.sv` is slow to compile in the ASan
  build (~9 s) and near test_12's first-request timeout — put new
  signature-help cases in their own small fixture (as
  `fixtures/sighelp_*.sv` do), not appended there.

## Other open work (priority roughly top-down)

- **§6.44** completion after `::` (`pkg::`, `C::`, `uvm_factory::get().`)
  -- S1 done 2026-11-30 (`pkg::`/`C::`/`$unit::`/`std::` completion,
  access applied); S2 done 2026-11-30 (schema **v24** `symbols.is_static`,
  `staticMembers`, `C::` static-only outside the hierarchy; unit 1335/1335,
  Emacs 360/360); S3 done 2026-11-30 (trigger characters `.`/`:`, null
  for a trigger anywhere but `::`/dot); S4 done 2026-11-30 (a `::`-qualified
  head in dot chains: `uvm_factory::get().`); S5 done 2026-11-30
  (`function void C::` offers C's own prototypes, bodiless first); S6
  done 2026-11-30 (schema **v25** `type_params`/`type_args`; class type
  parameters bound from `#(...)`: `C::type_id::create(...).`, `req.` in a
  driver). Unit 1352/1352, Emacs 360/360, UVM integration 15/15, corpus
  1563 / 31, perf-check ok. S1 `::` context, S2 `static`
  recorded (schema v24), S3 trigger characters `.`/`:`, S4 qualified head
  in dot chains, S5 out-of-block `function C::` bodies, S6 class type
  parameters bound from `#(...)` (`C::type_id::create(...).`, `req.` in a
  driver). Decisions taken: static-only `C::` outside the hierarchy,
  trigger characters on, S5 and S6 required.
- **§6.45** S6 leftovers -- done 2026-12-03 (S1-S5). `type RSP = REQ`
  and `type W = fifo #(T)` defaults follow the bound formals
  (`bindDefaults`, `TypeBinding::outer`); a qualifier keeps its
  `C #(X)` actuals (completion, hover, signature help, incl. nested
  typedef/class); hover and signature help substitute bound formals and
  add `with T = X`; `#(...)` on function/task arguments, TypeParameter
  defaults and module-level `C #(x) v;` recorded; an older library DB
  gets a LogMessage note (`libraryDbNotes`). Completion item detail with
  bound types: done 2026-12-04 with §6.46.
- **§6.46** function/task signatures -- done 2026-12-04 (S1-S4). Hover
  header is the signature (``**Function** `int f(int a, int b)` ``, a
  fenced block past 80 chars), doc and scope kept; completion items carry
  the arguments in `labelDetails` (return type stays in `detail`; the
  whole line in `detail` for a client without `labelDetailsSupport`),
  resolve's `detail` is the signature line; documentSymbol detail
  `int (int a, int b)`. With it, §6.45's leftover: completion item detail,
  arguments and resolve show bound types (`create` -> `my_comp`), computed
  lazily (`Binder`). Unit 1380/1380, Emacs 373/373 (test_67), corpus
  1565 / 32, UVM integration 15/15; perf: no regression against 53ff374
  measured the same day, but the committed `uvm` baseline (a72cc17) flags
  typing completion -- refresh it on the commit this lands on.
- **§6.47** preprocessor + parser as their own repo (`svfront`, a
  submodule) -- planned 2026-12-03, re-read 2026-12-19; **S0-S2 done
  2026-12-19** (`ParseCache` gone, one antlr4 version, SQLite >= 3.35,
  `compiler/source_map.h`, `compiler/sv_parse.{h,cpp}`: `parseSource` /
  `ParsedSource` apart from the walk; plan.md "S0-S2 outcome"); **S3 done
  2026-12-20** (`lib/svfront/`: grammar, preprocessor, parse, their tests
  and `tests/examples/`; `svfront::svfront` / `svfront::parser`,
  `svfront_generate_parser()`, builds and tests alone; plan.md "S3
  outcome"); **S4 done 2026-12-21** (`lib/svfront/tools/`:
  `grammar_profile`, `pp_dump`, the two scripts, no path into svlsp;
  svlsp keeps wrappers of the same names and `tools/walk_dump.sh`;
  plan.md "S4 outcome"), S5-S7 not started;
  D1-D4/D6 taken (walker stays, `svfront`, keep history, S0-S2 next,
  svfront owns antlr4), D5 license open (S5 needs it). S0 clean-up
  (dead `ParseCache`, a compiler test using `lsp/`, one antlr4 version,
  walker moves not copies, SQLite >= 3.35), S1 source map +
  `ParseError` out of `parse_record.h`, S2 `parseSource` apart from the
  walk, S3 `lib/svfront/` in-tree with its own CMake, namespace and
  tests (builds alone), S4 tools follow (`walk_dump` stays), S5
  `git filter-repo` into the new repo, S6 submodule at
  `third_party/svfront`, S7 two-repo workflow in Appendix B. Decisions
  D1-D6 open: walker stays in svlsp, name, history, timing (after
  §6.45 S4), license, one antlr/Catch2 version.

- **§6.50** lint rules (replaces §6.7's outline) -- **done 2026-12-06**. `.svlsp-lint.json` (or `"lintRules"`) with
  `declaration`, `text`, `call` and `type` rules, overrides, suppression
  comments, and `svlsp --lint` for CI. Lint runs as a lowest-rank `Lint`
  queue job after the commit, from stored rows plus text. Schema v27
  (`lint_files`, `v_diagnostics.rule`). No-rules cost within noise. The
  begin/end stress rule over all UVM: +≈0.2 s `--build-db`, and ~0.3 ms
  lint jobs on gen. Rules that need the parse tree (begin on the next
  line, "only in constraints", functions outside a class without
  `automatic`/`static`) are left to a separate whole-tree linter after
  §6.47, not added to the walker: see §6.50 "Later".
- **§6.49** completion inside `with` blocks, constraint blocks and
  assertions -- **done 2026-12-05**:
  - inline constraints (object members first, `this.`, `local::`);
  - `` `uvm_do_with ``-style macros, traced through stored bodies;
  - array-method and bin iterators;
  - sequence/property/let formals and locals, which are now scopes,
    with signature help on their calls;
  - `$` system tasks and constraint keywords.

  The missing-argument check now skips names no function or task has.
  That was a 16 s -> 0.5 s fix for assertion-heavy files, and it also
  made gen and UVM faster. plan.md §6.49 "Done" has the numbers.

0. **§6.30 leftovers** -- done 2026-10-27 but an unnamed generate
   block's `genblk<n>` and a typedef's unpacked dimensions; no upward
   search by an ancestor's instance name (`$root` only, by decision).
1. **§6.21** semantic reference-resolution diagnostics -- done 2026-10-31
   for declared types; its leftovers done 2026-12-05 as **§6.48**: S1
   name-length ranges, S2 names in `#(...)` and casts ("unknown type or
   parameter"), S3 re-flag other units at a live compile (only names
   reachable from other units; schema **v26** `unit_check_names` picks
   the units). Nothing stopped under the performance rule; plan.md
   §6.48 "Done" has the numbers. Perf baselines not refreshed (gen's
   edit -> diagnostics drifted ~10 ms with the machine, not the code).
2. **§6.24** compiler warnings -- done 2026-11-02 (0 warnings; debug
   `-Werror` since 2026-11-03).
3. **§6.12** configurable debounce interval (`debounceMs`) — done 2026-12-05 (§6.48 S4).
4. **§6.20** external read-only DB access — done 2026-11-29 (v22 views, docs/db-schema.md, tools/svlsp_graph.py).
5. **§6.22 follow-up** -- done 2026-12-05 (§6.48 S5):
   `tests/uvm_corpus/test_rename_uvm.cpp`.
6. **§6.19** library-DB staleness detection (source changed since build) —
   done in §6.34 S7 (2026-11-07).
7. **§6.5** performance — open; see "Known gaps" for the concrete costs.
8. Done 2026-11-03: the `pathToUri()` comment (`symbol_utils.h`), the
   symlinked-path bug it turned up (fixed: plan.md §6.33 C8 "Follow-up,
   symlinked paths"), and the missing-argument
   question -- decided: **the check fails closed** (plan.md §6.30
   "Follow-up: the missing-argument check fails closed"). `resolveCallees`
   no longer falls back to a same-named callable; signature help still
   does (a hint, not a diagnostic).

---

## What this project is

A SystemVerilog LSP server in C++20: lsp-framework protocol layer, ANTLR4
front-end (`lib/svfront/grammar/Sv.g4`), SQLite symbol DB, and an Emacs daemon +
lsp-mode as the automated functional-test client. `plan.md` is the full
phased plan.

## Repository layout

```
src/lsp/           server, server_state, document_store, diagnostics, change_debouncer,
                   hover, definition, references, rename, completion, fuzzy_match,
                   macro_resolution,
                   signature_help, document_symbols, workspace_symbols, symbol_utils,
                   sv_keywords.h, sv_builtin_methods.h, sv_system_tasks.h,
                   sv_keyword_signatures.h, project_manifest_parser,
                   project_registry, library_db_builder
src/compiler/      sv_tree_walker, parse_record, parse_worker, filelist_parser,
                   project_config, sv_coverage_options (svlsp's side of the parse)
lib/svfront/       svfront (plan.md §6.47): preprocessor, grammar/Sv.g4 and the
                   generated parser, parseSource, source map, file/path helpers;
                   namespace svfront, <svfront/...> headers, its own CMake and
                   svfront_tests (tests/), the .sv examples (tests/examples/);
                   builds on its own (`cmake -S lib/svfront -B ...`)
src/db/            database, symbol_database, compilation_controller,
                   library_resolver, project_compiler, schema (v14)
src/main.cpp       entry point (--version, --log-files, --build-db/--output)
tests/unit/        Catch2 unit tests
tests/integration/ Emacs functional tests + fixtures/
tests/uvm_corpus/  opt-in suite against an external UVM checkout (not in ctest)
tools/             build.sh, emacs-test-daemon.sh, emacs-test-init.el, emacs-test-lib.sh
docs/              per-phase docs, usage.md (end-user config/CLI), decisions/
```

## Build and test

```bash
cmake --preset debug && cmake --build --preset debug     # or: make configure build
tools/build.sh [debug|release] [--target NAME] [--output-dir DIR]   # from-scratch build
tools/build.sh --check                        # prerequisites only (CMake, git, submodules, ANTLR/Java, C++20 compiler)

build/debug/unit_tests                        # unit tests (svlsp)
build/debug/lib/svfront/svfront_tests         # svfront's unit tests (also in ctest)
build/debug/unit_tests "[compiler][parser]"   # subset by tag

DISPLAY=:99 make test-integration             # Emacs functional suite (needs Xvfb :99)
bash tools/emacs-test-daemon.sh tests/integration/test_12_signature_help.sh
make test-integration-uvm                     # opt-in Emacs UVM completion + timings (SVLSP_BIN to profile release)
make test-tools                               # tools/svlsp_graph.py against a --build-db fixture (release binary)
python3 tools/svlsp_graph.py <.svlsp.json|db> -o page.html   # RTL / testbench / UVM page from a DB (docs/db-schema.md)
make perf-lsp [SCENARIO=uvm|small|uvm_src]   # latency + memory benchmark, svlsp alone (tests/perf/README.md)
make perf-check [PERF_SCENARIOS="small uvm"] # regression check vs tests/perf/baselines/ (code reviews)
make perf-baseline SCENARIO=...              # refresh a baseline (on the base commit)
DISPLAY=:99 make perf-emacs [SCENARIO=...]   # the same scenario through Emacs + lsp-mode

cmake --build --preset release --target uvm_corpus_tests && ./build/release/uvm_corpus_tests
                                              # corpus root: SVLSP_UVM_CORPUS_DIR
                                              # (default /home/martin/src/verilator_test/uvm-core/src)

build/release/svlsp --build-db <config.f|.svlsp.json> --output <lib.db>
build/release/svlsp --log-files /path/to/log.txt
build/release/svlsp --log-requests /path/to/requests.log   # per-request server time
```

Compiler: any with C++20 (`lib/svfront/cmake/cxx20_probe.cpp` must compile; GCC >= 10,
Clang >= 14). Nothing pins it: `tools/find-cxx20.sh` picks one (`$CXX`/`$CC`
if set, else g++, g++-NN, clang++, clang++-NN) for `tools/build.sh` and a
fresh `make configure`; CMakeLists.txt rejects one that fails the probe.
This machine: g++-13 (the system g++ is 7). CMake >= 3.24. Debug has
ASan+UBSan (10-100x slower) — use release for anything corpus-sized.

**Traps that have bitten before:**
- **Rebuild the `svlsp` executable before trusting an Emacs result.**
  `--target svlsp_lib`/`unit_tests` does not relink `build/debug/svlsp`, which
  is what the Emacs harness runs. Stale binaries have produced both false
  passes and false failures.
- `~/bin/svlsp` (from `tools/build.sh … --output-dir ~/bin`) is first on the
  user's `PATH` and is only refreshed when `--output-dir` is re-passed. If it's
  in use by a live editor, `cp` fails ("Text file busy") — swap with `mv`.
- `--build-db` forces a full rebuild when the DB's recorded
  `library_build_info` version differs from the running binary's git version;
  same version reuses the per-file hash cache.

## Working rules

- Unit test first, then implementation. Every LSP feature needs **both** a unit
  test and an Emacs functional test.
- Commit only when the user asks. Standing pattern: a `feat(...)` code+tests
  commit, then a separate `docs(...)` commit (plan.md + handoff.md) — confirm
  before assuming.
- Keep `main` green (unit + functional).
- Verify empirically (live `svlsp` probe, real corpus, real fixture) rather
  than inferring behavior from reading `Sv.g4` — ANTLR's chosen alternative has
  surprised us more than once.
- A grammar change gets three checks before commit: a targeted parser test
  of the constructs around the changed rules (under LL and SLL),
  `tools/sv_tests_compare.sh` (0 regressions on sv-tests), and walk_dump
  diffs on UVM and ibex (`tools/walk_dump.sh`, stdout
  only -- don't grep the dump). sv-tests alone missed six forms in §6.39.

## Key decisions

| Decision | Choice |
|---|---|
| LSP framework | lsp-framework v1.3.1 (submodule) |
| Unit tests | Catch2 v3.8.1 (FetchContent) |
| Parser | ANTLR4 v4.13.2 (FetchContent) |
| Database | SQLite3 amalgamation, schema v21 |
| Preprocessor | in-house C++ (not slang) |
| Transport | stdio |

---

## Architecture quick reference

### Server (`src/lsp/server.cpp`)

- `m_db` is `":memory:"` — repopulated per `didOpen`/`didChange`.
- `didChange` → `ChangeDebouncer` (300ms, own worker thread) →
  `compileAndPublish`. `didSave` cancels the pending debounce and compiles
  synchronously, then queues every `` `include ``r of the saved file on a
  second debouncer (`m_dependencyRechecker`, `forceRecompile=true`).
- One coarse `m_dataMutex` guards store/DB/compiler/registry; never held
  across a whole dependency cascade, nor across a compile's parse: every
  compile goes through `compileCurrent` (lock for `prepare`, parse
  unlocked, lock for `commit`), and `m_compileMutex` (taken first) keeps
  compiles one at a time (plan.md §6.33 C9).
- Primary file's diagnostics come from `compile()`'s return value; included
  files' diagnostics are read back from the DB and published with no
  `version`. Anything appended to the DB during `compile()` must also be merged
  into the return value to reach the client.
- `ServerCapabilities` designated initializers must follow declaration order.

### Providers

| Provider | Resolution |
|---|---|
| Hover / Definition | `resolveSymbolAt` (`src/lsp/symbol_resolution.h`, plan.md §6.30): `::` qualifiers, named connections, `.` receiver chains (class, struct, interface, instance, block, modport / clocking view, `$root`), bare names innermost-scope-first; `exact=false` name-only fallback (`findSymbolsByName` + `pickBestSymbol`) when the qualifier/receiver isn't understood |
| Completion | `findSymbolsVisibleAt` + keywords (`sv_keywords.h`, scope-kind legality) → fuzzy scoring (toggle: `initializationOptions.svlsp.fuzzyCompletion`). Dot-completion: `dotCompletionContext` → `resolveReceiverType` (the resolver's chain walk) → a class's members across `extends`, a struct/interface/module/block owner's own rows (named blocks included), a modport / clocking view's listed members (`viewMembers`), `$root.`'s top-level design units, or builtin container methods via `sv_builtin_methods.h` |
| References / Rename | `ReferencesProvider::findOccurrences`: lexical cross-file `findIdentifierOccurrences`, each hit resolved with `resolveSymbolsAt` and kept if it lands on the target declaration / same method override family (`overrideFamilyRoot`, keyed by root declaration, not row id), or only resolves by fallback. References also search the attached library DBs' files when the family root (a macro: a `define`) is declared in one; rename edits that set in the project's files only, and fails closed (`RequestFailed`) when the declaration is in a library-only file |
| Signature help | instantiation ports; bare / `Class::` / `pkg::` / dotted calls resolved with `resolveSymbolAt` (exact Function/Task only; a qualified or dotted call fails closed, an unqualified one nothing visible declares falls back to a name-only search). Labels from `Port.detail` (`"<dir> <type>"`, optional `\x1F<default>` suffix) |

Chain helpers (`peelDimensionLayers`, `splitLayers`,
`dotCompletionContext`, `positionForOffset`) live in
`src/lsp/symbol_utils.h/.cpp`; receiver chains are resolved only by
`Resolver` (`symbol_resolution.cpp`).
`svlsp_db` must not depend on `svlsp_lib`, which is why `svlsp_db` code
uses `SymbolDatabase::pickSameFilePreferred` (the simpler half of
`pickBestSymbol`). Scope chains (innermost first, ending `""`) come from
`SymbolDatabase::scopeChain`.

### Encodings in `symbols.detail`

- Class: single parent class name (`extends`); `SymbolDatabase::baseClassChain`
  walks it (cycle-guarded).
- Signal/Parameter: `:`-joined type layers, outermost first, with `$`-prefixed
  container tags (`$queue`, `$assoc_array`, `$dynamic_array`, `$fixed_array`,
  `$string`, `$event`) — e.g. `"$fixed_array:$queue:MyClass"`.
- Port: `"<direction> <type>"`, optionally `"\x1F<default>"`
  (`PARAM_DEFAULT_VALUE_SEP`); interface ports store only their header text
  (`intf.mp`, `intf`, `interface`).
- Instance: the instantiated type, after `$fixed_array:` per unpacked dim.
- Modport / Clocking: the members it exposes, `"<direction> <name>, ..."`
  (`input data, import drive, clocking cb`; `viewMemberNames`) -- names
  of the enclosing scope's rows, not rows of their own.
- A virtual interface's type is `intf` or `intf.mp` (Signal, Typedef,
  Function return type).
- `""` as a *scope* means top level — `findSymbolsInScope("")` returns every
  top-level symbol, so guard against an empty resolved type.

### Database (`src/db/`, schema v25)

Tables: `files` (identity since v17: `content_hash` SHA-256, `size`, `mtime_ns`, `stat_ns`, `inputs_fp`), `include_directives`, `symbols (kind, name, line, col, parent, detail, end_line,
scope, access, end_col, is_static (v24), type_params, type_args (v25, §6.44), implements (v28), is_rand (v29, §6.70))`, `diagnostics (… source, subject)`, `symbol_docs`, `imports (pkg_name, item, is_export, scope)`,
`instantiations`, `library_include_dirs`, `library_build_info`,
`file_includes`, `macros`, `macro_reads` (v23, §6.43); the external read-only `v_*` views (v22, docs/db-schema.md). Migrations run automatically in `database.cpp`.

Key queries: `findSymbolsByName`/`ByNamePrefix`/`InScope` (union across attached
library DBs), `findSymbolsVisibleAt` (local scope chain + top-level + wildcard/
specific imports + re-exports; sorted in C++ since SQLite can't order
expressions after `UNION ALL`), `scopeAtPosition`/`scopeKindAtPosition`/
`enclosingClassNameAt`, `baseClassChain`/`resolveMethod`, `includersOf`,
`appendDiagnostics` vs `replaceDiagnostics`.

Library DBs (§6.19): `--build-db` builds one; `libraryDbs` attaches read-only
(`lib0`, `lib1`, …; SQLite's default limit is 10 attached DBs);
`libraryDbSources` builds-and-caches on first use; the DB's own `includeDirs`
are baked in and merged into the referencing project before preprocessing.
Several queries (`scopeAtPosition`, `symbolsForFile`, `diagnosticsForFile`,
instantiation queries) remain main-schema-only.

### Projects and packages

- Configs: `.svlsp.json` (unknown keys ignored) or `.f` filelist (unknown switch
  = hard error). `ProjectRegistry::configFor` = explicit
  `initializationOptions.svlsp.projectConfig`, else upward search for
  `.svlsp.json`, `svlsp.json`, `.svlsp.f`, `svlsp.f`, `files.f`.
- Auto-discovery must pass the config file's own dir as `baseDir` to
  `FilelistParser`; empty baseDir means CWD for both parsers.
- A project must list **every** file including packages — imports resolve by
  DB lookup only; only module instantiations are resolved on demand
  (`LibraryResolver`, `-v`/`-y`).
- Plain imports are never followed transitively; `export pkg::*`/`pkg::item`
  are, for wildcard and specific imports and for `pkg::name`
  (`reexportedMembers`). `export *::*;` is not followed (no simulator in
  use supports it).
- Every UVM class is scoped `uvm_pkg`, so it's invisible cross-file without an
  explicit `import uvm_pkg::*`.

### Preprocessor

Pass 1 (`CompilerDirectiveStripper`) resolves `` `__FILE__ ``/`` `__LINE__ ``;
pass 2 (`SvPreprocessor::process`) does `` `define ``/`` `ifdef ``/
`` `include ``/expansion (defaults, stringification, token-pasting, multi-line
invocations), producing a `sourceMap` + column shifts that `SvTreeWalker` uses
to map records back to original coordinates. Not supported: `` `ifdef `` inside
a `` `define `` body was not evaluated until §6.35 P4 (fixed 2026-11-08:
`evalConditionals`, at each use); token-pasting on an unexpanded nested
macro's result. Macros are not expanded inside string literals.

---

## Emacs test infrastructure

- `tools/emacs-test-daemon.sh` installs lsp-mode into `.emacs-test/` once, runs
  each `test_*.sh` against one daemon.
- **One svlsp process and one growing in-memory DB are shared across every test
  file** — give fixture symbols a unique prefix (`rrsh_`, `gapb_`, `diagvis_`,
  …) and check for collisions across `tests/integration/fixtures/**` and
  `lib/svfront/tests/examples/**` (`$SV_EXAMPLES_DIR`).
- Append new signature-help fixtures to the **end** of
  `fixtures/ref_rename_sighelp.sv` so existing hardcoded line numbers stay valid.
- Completion probes (`probe: w.` text at a fixed position) go on lines
  inside a never-defined `` `ifdef SVLSP_TEST_PROBES `` ... `` `endif ``,
  never in a `//` comment: completion offers nothing inside a comment or
  string, and bare probe text on a code line gets parsed as a declaration.
- Wrap all Elisp in `condition-case` (the script is `set -euo pipefail`).
  `(lsp-workspaces)` is buffer-local. `lsp-request` returns `nil` for JSON null.
- Timing-sensitive tests: set `lsp-idle-delay` **before** `(lsp)` connects.
  Use `lsp-workspace-shutdown`, not `lsp-workspace-restart`, when a test needs
  a fresh `initialize`.

## UVM corpus testing

`uvm_corpus_tests` target, deliberately not in ctest. Covers hover,
definition, documentSymbol, workspace/symbol, completion, and signature help
against a full UVM compile. The fixture compiles `uvm.sv` by absolute path,
so every file is stored absolute; tests name files corpus-relative and
convert with `uriForRelPath`/`expectedUriPath` from
`tests/uvm_corpus/uvm_corpus_fixture.h`.

## Grammar quirks still open (`lib/svfront/grammar/Sv.g4`)

| Construct | Status |
|---|---|
| Bare `MyClass foo;` parses as `net_declaration` (nettype), not `data_declaration` | Handled in both listeners; ambiguity itself unchanged |
| No backtick directives in grammar | By design — preprocessed first |

Fixed and documented in plan.md / git history: string escapes, `void'(f())`,
`#0;`, methods named `sample()`/`randomize()`, `'{}`, `const` property with
`new(...)`, `X::Y::method()`, `interface class`, `super.new` after a statement,
`bind … ;` and cross bins `;` (both IEEE BNF errata), `q[1:$]`, `1'b 0`,
`foreach (a[i][j])` (plan.md §6.39), 2+ qualifiers with a `new(...)`
initializer (`const local uvm_event_pool events = new("events");`: all of
UVM 0 syntax errors under LL and SLL, checked 2026-12-20).

## Known gaps

- `const` class-property initializer widened to `expression`: full UVM compile
  went ~14min/1.3GB → ~17min/6.7GB RSS (not profiled). Narrow if it matters.
- ANTLR parse cost on large class bodies is high per line — §6.5 territory.
- `pickBestSymbol` tie within the same kind tier falls back to `path, line`.
- Symbols from an attached library DB are visible session-wide, not per
  project. No cycle detection for `libraryDbSources` chains.
- `handleExit` ignores clean vs. abnormal exit; `m_parentProcessId` unused.
- Macros live in their own `macros` table, not `symbols` (§6.29), so
  anything that only queries `symbols` misses them (workspace symbols
  queries both since 2026-09-27).
- Covergroup methods and `randomize() with {…}` constraint completion
  unsupported.
- Doc comments (§6.31): `int a; int b;` on one line gives `b` no doc; no
  NaturalDocs formatting; not shown in workspace/document symbols; lazy
  `libraryDbSources` builds ignore `docComments: false`.
