# Reading svlsp's database from other tools

svlsp keeps what it compiles in a SQLite database: the modules and
interfaces of a project, who instantiates whom, the classes and what they
extend, the imports, the diagnostics. Any program that can open SQLite
(Python's `sqlite3`, the `sqlite3` shell, DB Browser, pandas) can read it.
No svlsp code is needed and nothing has to be parsed again. Use it for a
dependency graph, a lint or metrics script, a dashboard, or one-off
questions such as "who instantiates `ibex_core`?".

This page describes the read-only interface: the `v_*` views (schema 22
and later). `tools/svlsp_graph.py` is a worked example. It draws a
project's module hierarchy and UVM structure as one HTML page
([below](#example-a-page-of-the-design-and-the-testbench)).

## Where the database is

| What | Where |
|---|---|
| A project, while you edit it | The config's `"database"` (`.svlsp.json`, relative to the config) or `-svlsp_db` (`.f`). Without one: `$XDG_CACHE_HOME/svlsp/<hash>.db` (`~/.cache` when `XDG_CACHE_HOME` is unset). `<hash>` is the first 16 hex digits of the SHA-256 of the config's canonical absolute path. |
| A project, built ahead | `svlsp --build-db .svlsp.json --output project.db` |
| A library | `svlsp --build-db lib.f --output lib.db`, listed in the project's `libraryDbs` / `-svlsp_library_db` |

The default path in Python:

```python
import hashlib, os
cfg = os.path.realpath(".svlsp.json")
cache = os.environ.get("XDG_CACHE_HOME") or os.path.expanduser("~/.cache")
db = os.path.join(cache, "svlsp", hashlib.sha256(cfg.encode()).hexdigest()[:16] + ".db")
```

`"database": ":memory:"` keeps a project in memory, where no other program
can see it. Use `--build-db` to get a file for it.

## Opening it

**Open it read-only.** svlsp is the only writer.

```python
import sqlite3
conn = sqlite3.connect("file:/path/to/project.db?mode=ro", uri=True)
```

```sh
sqlite3 -readonly project.db
```

A database the server is using is in WAL mode. You can read it while
svlsp writes it: a reader sees the last committed state and blocks
nobody. The reader needs write access to the directory (SQLite's
`-shm` file).

**Check the version first.**

```sql
SELECT version FROM schema_version;   -- 22 or later: the views below exist
```

**Library DBs.** Attach them to see a project and its libraries together.
Each view in an attached DB reads that DB's own tables:

```sql
ATTACH 'file:/path/to/uvm.db?mode=ro' AS uvm;
SELECT name, base FROM uvm.v_classes WHERE name LIKE 'uvm_%';
```

## The views

These views are the stable interface. A later schema may add views, or
columns at the end of a view. It won't rename or remove any. Use them
rather than the raw tables. The tables change shape whenever svlsp needs
them to (30 schema versions so far).

General rules:
- Lines are 1-based. Columns are 0-based.
- `file` is an absolute path.
- A scope is written `a::b::c`: a package or a design unit, then classes,
  functions and named blocks. `''` is the compilation unit (`$unit`).

### `v_design_units`: modules, interfaces, programs, packages

| column | |
|---|---|
| `kind` | `Module`, `Interface`, `Program` or `Package` |
| `name` | |
| `file`, `line`, `end_line` | where it is declared |

### `v_instances`: who instantiates whom

One row per instance of a module, interface or program.

| column | |
|---|---|
| `parent` | the design unit it is written in |
| `scope` | `parent` plus the generate blocks it is in (`top::gen_a::gen_b`) |
| `inst_name` | |
| `type_name` | the instantiated module / interface / program |
| `is_array` | 1 for an instance array (`u[4]`) |
| `conditional` | 1 inside an `if` / `case` generate branch: whether it is elaborated depends on parameters |
| `file`, `line` | |

### `v_ports`: the ports of modules, interfaces and programs

Function and task arguments are not included.

| column | |
|---|---|
| `unit` | the module / interface / program |
| `name` | |
| `direction` | `input`, `output`, `inout`, `ref`; `''` for an interface port |
| `type` | as written: `logic [31:0]`, `intf.mp`; a default value is left out |
| `file`, `line` | |

### `v_classes`

| column | |
|---|---|
| `name` | |
| `scope` | where it is declared: a package, a module, `''` |
| `qualified_name` | `scope::name` (`name` when `scope` is `''`); unique |
| `base` | the class it extends, as written without parameters (`uvm_driver`, not `uvm_driver #(item)`); `''` for none |
| `file`, `line`, `end_line` | |
| `implements` | the interface classes it implements, comma-separated, as written without parameters; for an interface class, the ones it extends after the first (the first is `base`); `''` for none (schema v28) |

A `base` is a name, not a reference. Find the base class by name, in
the class's own package first. It may be in a library DB, or be a type
parameter (`class c #(type B) extends B`).

### `v_class_members`

What each class declares itself. To get inherited members, walk `base`.

| column | |
|---|---|
| `class_qualified_name`, `class_name` | |
| `kind` | `Signal` (a property), `Function`, `Task`, `Typedef`, `Parameter`, `TypeParameter`, `Covergroup`, ... |
| `name` | |
| `type` | for a property: its named type, its container layers first, joined by `:` and tagged with `$` (`$queue:item`, `$assoc_array:pkg::cfg`, `$fixed_array:$queue:x`); a virtual interface is the interface's name (`bus_if`, `bus_if.mp`); `''` for a built-in type (`int`, `logic`). For a function: its return type. |
| `access` | `local`, `protected` or `''` |
| `file`, `line` | |
| `is_static` | 1 for a `static` property or method (schema v24); an out-of-class method body has 0, its `extern` prototype 1 |

### `v_imports`

| column | |
|---|---|
| `file` | |
| `scope` | where the import is written: `''` (compilation unit), a package, a module, `module::function` |
| `package` | |
| `item` | a name, or `*` |
| `is_export` | 1 for `export pkg::item` |

### `v_diagnostics`

| column | |
|---|---|
| `file`, `line`, `col`, `end_col` | `end_col` is exclusive; 0 means a one-character range |
| `severity` | 1 error, 2 warning, 3 information, 4 hint |
| `message` | |
| `source` | which svlsp check produced it: `compile` (syntax), `preprocess`, `include`, `context`, `call`, `reference`, `import`, `library`, `coverage`, `return`, `bind`, or `lint` for a project's own rule (schema v27) |
| `rule` | a `lint` row's rule id, else `''` (schema v27) |

The rows are what the checks found. A project's lint overrides and
suppression comments (usage.md, "Lint rules") apply when diagnostics are
shown, not here: a silenced warning is still a row. `svlsp --lint` prints
them as the editor shows them.

## Example queries

The hierarchy below a module, three levels deep:

```sql
WITH RECURSIVE h(path, type, depth) AS (
  SELECT 'ibex_top', 'ibex_top', 0
  UNION ALL
  SELECT h.path || '.' || i.inst_name, i.type_name, h.depth + 1
  FROM h JOIN v_instances i ON i.parent = h.type
  WHERE h.depth < 3)
SELECT path, type FROM h ORDER BY path;
```

Who instantiates a module:

```sql
SELECT parent, inst_name, file, line FROM v_instances WHERE type_name = 'ibex_core';
```

The tops: modules nothing instantiates. Without ports, it is likely a
testbench top:

```sql
SELECT u.name,
       EXISTS (SELECT 1 FROM v_ports p WHERE p.unit = u.name) AS has_ports
FROM v_design_units u
WHERE u.kind = 'Module'
  AND NOT EXISTS (SELECT 1 FROM v_instances i WHERE i.type_name = u.name);
```

Every class and the class it extends:

```sql
SELECT qualified_name, base FROM v_classes ORDER BY qualified_name;
```

The classes that hold a virtual interface of `irq_if`:

```sql
SELECT class_qualified_name, name FROM v_class_members
WHERE kind = 'Signal' AND (type = 'irq_if' OR type LIKE 'irq_if.%');
```

The errors, per file:

```sql
SELECT file, COUNT(*) FROM v_diagnostics WHERE severity = 1 GROUP BY file;
```

## Example: a page of the design and the testbench

```sh
python3 tools/svlsp_graph.py path/to/.svlsp.json -o design.html
python3 tools/svlsp_graph.py project.db --lib uvm.db -o design.html
```

It takes a DB, or a project config whose DB to read (as found
[above](#where-the-database-is)). It also attaches the library DBs the
config lists, and writes one self-contained HTML page that needs no
network access. The page has four tabs:

- **Design (RTL):** the module hierarchy below the design under test. Each
  instance shows its generate scope and whether it is in a generate branch.
  Modules nothing instantiates are listed separately.
- **Testbench:** the testbench tops and what they create; each interface,
  where it is created, and which classes hold a virtual interface of it;
  the testbench packages.
- **UVM structure:** each base test and what it is built of, from its class
  properties (its own and inherited): env → agents → driver, monitor,
  sequencer → their virtual interfaces.
- **Class hierarchy:** who extends whom, down from the UVM base classes.

**Testbench or RTL.** The page shows its reason for each unit:
- **Testbench:** a module or interface that imports `uvm_pkg` or a
  testbench package; a program; an interface some class uses as a virtual
  interface; a top module without ports; an interface a testbench module
  creates.
- **RTL:** what a testbench module instantiates (the design under test),
  and everything below it.
- **Neither reached:** a unit is placed by its directory (`dv/`, `tb/`,
  `verif/` ... below the project's root), else it is RTL.

**UVM role.** A class gets the role of the nearest UVM base class it
extends. The roles are test, env, agent, driver, monitor, sequencer,
scoreboard, sequence, item, register model, component and object. An
object whose name has `cfg` or `config` in it is a config.

`--json` writes the classified model instead of the page.
