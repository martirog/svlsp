#!/usr/bin/env python3
"""A page showing how a SystemVerilog project fits together, read from an svlsp DB.

The first external reader of svlsp's database (plan.md §6.20,
docs/db-schema.md): it opens the DB read-only, uses only the v_* views
(and, for library DBs older than schema 22, the raw `symbols` table), and
writes one self-contained HTML file (no network access needed to view it):

  - Design (RTL): the module hierarchy below the design's top(s).
  - Testbench: the testbench modules, the interfaces they create, and
    which classes hold a virtual interface of each.
  - UVM structure: what each test is built of (env -> agents -> driver,
    monitor, sequencer ...), from the class properties.
  - Class hierarchy: who extends whom, down from the UVM base classes.

Each module / interface is classified as testbench or RTL, and each class
by its UVM role (the nearest UVM base class it extends); the page shows why.

Usage:
  svlsp_graph.py PROJECT.db|CONFIG [-o page.html] [--lib LIB.db ...] [--no-config-libs]

The DB is one `svlsp --build-db CONFIG --output PROJECT.db` wrote, or the
live one the server keeps for a project (given its config: the config's
"database", else svlsp's default cache path), read while svlsp runs (WAL).
The library DBs the config lists (libraryDbs / -svlsp_library_db) are
attached too, so classes extending UVM's resolve through UVM's own chain.
"""

import argparse
import json
import os
import re
import sqlite3
import sys
import urllib.parse

MIN_SCHEMA = 22  # the first schema with the v_* views

# The UVM base classes that name a role, nearest ancestor first wins
# (uvm_sequence extends uvm_sequence_item, so a sequence is a sequence).
UVM_ROLES = {
    "uvm_test": "test",
    "uvm_env": "env",
    "uvm_agent": "agent",
    "uvm_driver": "driver",
    "uvm_push_driver": "driver",
    "uvm_monitor": "monitor",
    "uvm_sequencer": "sequencer",
    "uvm_sequencer_param_base": "sequencer",
    "uvm_sequencer_base": "sequencer",
    "uvm_push_sequencer": "sequencer",
    "uvm_scoreboard": "scoreboard",
    "uvm_subscriber": "subscriber",
    "uvm_reg_predictor": "predictor",
    "uvm_reg_adapter": "reg adapter",
    "uvm_reg_sequence": "sequence",
    "uvm_sequence": "sequence",
    "uvm_sequence_base": "sequence",
    "uvm_sequence_item": "item",
    "uvm_reg_block": "reg model",
    "uvm_reg_file": "reg model",
    "uvm_reg": "reg model",
    "uvm_reg_field": "reg model",
    "uvm_mem": "reg model",
    "uvm_reg_map": "reg model",
    "uvm_report_catcher": "reporting",
    "uvm_report_server": "reporting",
    "uvm_default_report_server": "reporting",
    "uvm_component": "component",
    "uvm_object": "object",
}
COMPONENT_ROLES = {"test", "env", "agent", "driver", "monitor", "sequencer", "scoreboard",
                   "subscriber", "predictor", "component"}
# Directory names that suggest verification code (a weak hint, used last).
TB_DIRS = {"dv", "tb", "tbs", "test", "tests", "testbench", "verif", "verification", "sim",
           "uvm", "bench", "env", "agents", "seq", "sequences"}


def open_ro(path):
    uri = "file:" + urllib.parse.quote(os.path.abspath(path)) + "?mode=ro"
    return sqlite3.connect(uri, uri=True)


def schema_version(conn, schema="main"):
    try:
        row = conn.execute(f"SELECT version FROM {schema}.schema_version LIMIT 1").fetchone()
    except sqlite3.DatabaseError:
        return 0
    return row[0] if row else 0


def has_view(conn, schema, name):
    q = f"SELECT 1 FROM {schema}.sqlite_master WHERE type = 'view' AND name = ?"
    return conn.execute(q, (name,)).fetchone() is not None


def rows(conn, sql, args=()):
    cur = conn.execute(sql, args)
    cols = [d[0] for d in cur.description]
    return [dict(zip(cols, r)) for r in cur.fetchall()]


def config_library_dbs(conn):
    """The library DBs the project's config lists (JSON libraryDbs, .f -svlsp_library_db)."""
    try:
        row = conn.execute("SELECT config_path FROM project_info LIMIT 1").fetchone()
    except sqlite3.DatabaseError:
        return [], None
    if not row or not row[0] or not os.path.isfile(row[0]):
        return [], row[0] if row else None
    cfg = row[0]
    base = os.path.dirname(cfg)
    libs = []
    if cfg.endswith(".json"):
        try:
            with open(cfg) as f:
                libs = list(json.load(f).get("libraryDbs", []))
        except (OSError, ValueError):
            libs = []
    else:
        try:
            with open(cfg) as f:
                words = f.read().split()
        except OSError:
            words = []
        for i, w in enumerate(words[:-1]):
            if w == "-svlsp_library_db":
                libs.append(words[i + 1])
    return [p if os.path.isabs(p) else os.path.normpath(os.path.join(base, p)) for p in libs], cfg


def database_for(arg):
    """The DB to read for a command-line argument: the file itself when it is a
    SQLite file, else the DB the project config it names uses -- its
    "database" (JSON) / -svlsp_db (.f), else svlsp's default cache path
    ($XDG_CACHE_HOME/svlsp/<first 16 hex digits of the SHA-256 of the
    config's canonical path>.db; ProjectRegistry::defaultDatabasePath)."""
    try:
        with open(arg, "rb") as f:
            if f.read(16) == b"SQLite format 3\x00":
                return arg
    except OSError as e:
        sys.exit(f"{arg}: {e.strerror}")
    cfg = os.path.realpath(arg)
    base = os.path.dirname(cfg)
    named = None
    if cfg.endswith(".json"):
        try:
            with open(cfg) as f:
                named = json.load(f).get("database")
        except ValueError as e:
            sys.exit(f"{arg}: not a SQLite DB, and not a JSON config ({e})")
    else:
        with open(cfg) as f:
            words = f.read().split()
        for i, w in enumerate(words[:-1]):
            if w == "-svlsp_db":
                named = words[i + 1]
    if named == ":memory:":
        sys.exit(f"{arg}: the project's database is in memory (\"database\": \":memory:\"); "
                 "build one with svlsp --build-db")
    if named:
        return named if os.path.isabs(named) else os.path.join(base, named)
    cache = os.environ.get("XDG_CACHE_HOME") or os.path.join(os.path.expanduser("~"), ".cache")
    import hashlib
    path = os.path.join(cache, "svlsp", hashlib.sha256(cfg.encode()).hexdigest()[:16] + ".db")
    if not os.path.isfile(path):
        sys.exit(f"{arg}: no database at {path} yet (open the project in the editor, or "
                 f"svlsp --build-db {arg} --output DB)")
    return path


def read_db(path, lib_paths, use_config_libs):
    conn = open_ro(path)
    version = schema_version(conn)
    if version < MIN_SCHEMA:
        sys.exit(f"{path}: schema {version}; this tool needs {MIN_SCHEMA} or later "
                 "(rebuild the DB with a current svlsp)")
    cfg_libs, config = config_library_dbs(conn)
    libs = list(lib_paths) + (cfg_libs if use_config_libs else [])
    attached = []
    for i, lib in enumerate(dict.fromkeys(libs)):
        if not os.path.isfile(lib):
            print(f"warning: library DB {lib} not found; skipped", file=sys.stderr)
            continue
        alias = f"lib{i}"
        uri = "file:" + urllib.parse.quote(os.path.abspath(lib)) + "?mode=ro"
        conn.execute("ATTACH DATABASE ? AS " + alias, (uri,))
        attached.append((alias, lib))

    data = {
        "db": os.path.abspath(path),
        "config": config,
        "schema": version,
        "units": rows(conn, "SELECT kind, name, file, line FROM v_design_units"),
        "instances": rows(conn, "SELECT parent, scope, inst_name, type_name, is_array, "
                                "conditional, file, line FROM v_instances ORDER BY file, line"),
        "ports": rows(conn, "SELECT unit, name, direction, type, line FROM v_ports "
                            "ORDER BY file, line"),
        "classes": rows(conn, "SELECT name, scope, qualified_name, base, file, line "
                              "FROM v_classes"),
        "members": rows(conn, "SELECT class_qualified_name, kind, name, type, access, line "
                              "FROM v_class_members WHERE kind = 'Signal' ORDER BY file, line"),
        "imports": rows(conn, "SELECT scope, package FROM v_imports"),
        "diagnostics": rows(conn, "SELECT file, severity, COUNT(*) AS n FROM v_diagnostics "
                                  "GROUP BY file, severity"),
        "libraries": [],
        "lib_classes": [],
    }
    for alias, lib in attached:
        if has_view(conn, alias, "v_classes"):
            sql = f"SELECT name, scope, qualified_name, base, file, line FROM {alias}.v_classes"
        else:  # an older library DB: the raw table (its columns are stable since v2)
            sql = (f"SELECT s.name AS name, s.scope AS scope, CASE WHEN s.scope = '' THEN s.name "
                   f"ELSE s.scope || '::' || s.name END AS qualified_name, s.detail AS base, "
                   f"f.path AS file, s.line AS line FROM {alias}.symbols s "
                   f"JOIN {alias}.files f ON f.id = s.file_id WHERE s.kind = 'Class'")
        lib_classes = rows(conn, sql)
        data["libraries"].append({"path": lib, "schema": schema_version(conn, alias),
                                  "classes": len(lib_classes)})
        data["lib_classes"].extend(lib_classes)
    conn.close()
    return data


# ---------------------------------------------------------------------------
# Classification
# ---------------------------------------------------------------------------

def element_type(t):
    """(name, modport, container) for a property's type: the named type under the
    $-tagged container layers ($queue:pkg::item -> item), without a package or modport."""
    t = t or ""
    container = False
    while t.startswith("$"):
        container = True
        t = t.split(":", 1)[1] if ":" in t else ""
    name = t.split("::")[-1]
    return name.split(".")[0], (name.split(".")[1] if "." in name else ""), container


def build_model(data):
    classes = []
    for c in data["classes"]:
        # UVM compiled as part of the project is still the library.
        classes.append(dict(c, lib=c["scope"] == "uvm_pkg"))
    for c in data["lib_classes"]:
        classes.append(dict(c, lib=True))
    by_name = {}
    for i, c in enumerate(classes):
        c["id"] = i
        by_name.setdefault(c["name"], []).append(c)

    def resolve(name, near):
        cands = [c for c in by_name.get(name, []) if c is not near]
        if not cands:
            return None
        for pick in (lambda c: c["scope"] == near["scope"] and c["lib"] == near["lib"],
                     lambda c: not c["lib"], lambda c: True):
            hit = [c for c in cands if pick(c)]
            if hit:
                return hit[0]
        return None

    for c in classes:
        c["base_id"] = None
        if c["base"]:
            b = resolve(c["base"], c)
            c["base_id"] = b["id"] if b else None

    def chain(c):
        seen, out, cur = {c["id"]}, [], c
        while cur["base_id"] is not None and cur["base_id"] not in seen:
            cur = classes[cur["base_id"]]
            seen.add(cur["id"])
            out.append(cur)
        return out, (cur["base"] if cur["base"] and cur["base_id"] is None else "")

    for c in classes:
        ancestors, unresolved = chain(c)
        c["chain"] = [a["name"] for a in ancestors] + ([unresolved] if unresolved else [])
        role, via = "plain", ""
        for name in [c["name"]] + c["chain"]:
            if name in UVM_ROLES:
                role, via = UVM_ROLES[name], name
                break
        if role == "plain" and any(n.startswith("uvm_") for n in c["chain"]):
            role, via = "object", next(n for n in c["chain"] if n.startswith("uvm_"))
        if role == "object" and re.search(r"(cfg|config)", c["name"], re.I):
            role = "config"
        c["role"], c["role_via"] = role, via

    # Packages: testbench if they hold UVM classes or import uvm_pkg / a testbench package.
    units = data["units"]
    # The directory hint looks only below the project's own root, so a
    # project checked out under some tests/ or verif/ directory isn't all
    # testbench.
    files = [u["file"] for u in units if os.path.isabs(u["file"])]
    root = os.path.commonpath(files) if files else ""
    if root and not os.path.isdir(root):
        root = os.path.dirname(root)

    def tb_dir(path):
        rel = os.path.relpath(path, root) if root and path.startswith(root + os.sep) else path
        return _tb_dir(rel)

    packages = {u["name"] for u in units if u["kind"] == "Package"}
    pkg_imports = {}
    for imp in data["imports"]:
        pkg_imports.setdefault(imp["scope"].split("::")[0], set()).add(imp["package"])
    tb_pkgs = {}
    for c in classes:
        if c["role"] != "plain" and c["scope"] in packages:
            tb_pkgs.setdefault(c["scope"], f"declares UVM class {c['name']}")
    for p in packages:
        if "uvm_pkg" in pkg_imports.get(p, ()):
            tb_pkgs.setdefault(p, "imports uvm_pkg")
    changed = True
    while changed:
        changed = False
        for p in packages:
            if p in tb_pkgs:
                continue
            hit = next((q for q in pkg_imports.get(p, ()) if q in tb_pkgs), None)
            if hit:
                tb_pkgs[p] = f"imports testbench package {hit}"
                changed = True
    for u in units:
        if u["kind"] == "Package" and u["name"] not in tb_pkgs and tb_dir(u["file"]):
            tb_pkgs[u["name"]] = f"its file is under a '{tb_dir(u['file'])}/' directory"
    for c in classes:
        c["side"] = "tb" if (c["lib"] or c["role"] != "plain" or c["scope"] in tb_pkgs) else "rtl"

    # Members (own and inherited) by class, for UVM composition and virtual interfaces.
    own = {}
    for m in data["members"]:
        own.setdefault(m["class_qualified_name"], []).append(m)
    iface_names = {u["name"] for u in units if u["kind"] == "Interface"}
    vif_users = {}
    for c in classes:
        if c["lib"]:
            continue
        mem = []
        lineage = [c] + [classes[i] for i in _ancestor_ids(c, classes) if not classes[i]["lib"]]
        for owner in lineage:
            for m in own.get(owner["qualified_name"], []):
                ename, modport, container = element_type(m["type"])
                entry = {"name": m["name"], "type": m["type"], "line": m["line"],
                         "inherited_from": owner["name"] if owner is not c else "",
                         "container": container}
                target = resolve(ename, c) if ename else None
                if ename in iface_names:
                    entry["vif"] = ename + ("." + modport if modport else "")
                    vif_users.setdefault(ename, set()).add(c["name"])
                    mem.append(entry)
                elif target is not None and target["role"] != "plain":
                    entry["class_id"] = target["id"]
                    entry["role"] = target["role"]
                    entry["lib"] = target["lib"]
                    mem.append(entry)
        c["parts"] = mem

    # Modules, interfaces, programs: testbench or RTL, with the reason.
    design = [u for u in units if u["kind"] != "Package"]
    by_unit = {u["name"]: u for u in design}
    children, parents = {}, {}
    for inst in data["instances"]:
        children.setdefault(inst["parent"], []).append(inst)
        parents.setdefault(inst["type_name"], set()).add(inst["parent"])
    ports = {}
    for p in data["ports"]:
        ports.setdefault(p["unit"], []).append(p)

    def tb_path(u):
        hit = tb_dir(u["file"])
        return f"its file is under a '{hit}/' directory" if hit else ""

    strong = {}
    for u in design:
        name = u["name"]
        imps = pkg_imports.get(name, set())
        if "uvm_pkg" in imps:
            strong[name] = "imports uvm_pkg"
        elif any(p in tb_pkgs for p in imps):
            strong[name] = "imports testbench package " + next(p for p in imps if p in tb_pkgs)
        elif u["kind"] == "Program":
            strong[name] = "a program block"
        elif name in vif_users:
            users = sorted(vif_users[name])
            strong[name] = ("a virtual interface in class " + ", ".join(users[:3]) +
                            (f" and {len(users) - 3} more" if len(users) > 3 else ""))
        elif not ports.get(name) and name not in parents and children.get(name) \
                and u["kind"] == "Module":
            strong[name] = "a top module with no ports"

    side, reason = {}, {}
    for name, why in strong.items():
        side[name], reason[name] = "tb", why
    # Below the testbench: an interface it creates, a module in a testbench
    # directory, else the design under test.
    queue = [n for n in strong if by_unit[n]["kind"] != "Interface"]
    seen = set(queue)
    while queue:
        p = queue.pop(0)
        for inst in children.get(p, []):
            t = inst["type_name"]
            if t not in by_unit or t in side:
                continue
            if by_unit[t]["kind"] == "Interface":
                side[t], reason[t] = "tb", f"an interface the testbench {p} creates ({inst['inst_name']})"
            elif tb_path(by_unit[t]):
                side[t], reason[t] = "tb", f"instantiated by testbench {p}, and {tb_path(by_unit[t])}"
                if t not in seen:
                    seen.add(t)
                    queue.append(t)
            else:
                side[t], reason[t] = "rtl", f"the design under test: testbench {p} instantiates it as {inst['inst_name']}"
    # Down the design.
    queue = [n for n, s in side.items() if s == "rtl"]
    while queue:
        p = queue.pop(0)
        for inst in children.get(p, []):
            t = inst["type_name"]
            if t not in by_unit:
                continue
            if side.get(t) == "tb" and t in strong:
                reason[t] += f"; also instantiated in the design by {p}"
                continue
            if t not in side:
                side[t], reason[t] = "rtl", f"instantiated by {p}"
                queue.append(t)
    # What nothing above reached: unused tops and what only they instantiate.
    for u in design:
        name = u["name"]
        if name in side:
            continue
        hint = tb_path(u)
        side[name] = "tb" if hint else "rtl"
        reason[name] = (hint or "no testbench evidence") + (
            "; not instantiated in this project" if name not in parents else
            "; instantiated by " + ", ".join(sorted(parents[name])[:3]))

    for u in design:
        u["side"], u["reason"] = side[u["name"]], reason[u["name"]]
        u["ports"] = ports.get(u["name"], [])
        u["parents"] = sorted(parents.get(u["name"], ()))
        u["vif_users"] = sorted(vif_users.get(u["name"], ()))

    # Roots of each tree.
    rtl_roots = sorted({inst["type_name"] for p in by_unit if side.get(p) == "tb"
                        for inst in children.get(p, [])
                        if side.get(inst["type_name"]) == "rtl"})
    unused_rtl = sorted(n for n in by_unit if side[n] == "rtl" and n not in parents
                        and n not in rtl_roots)
    tb_roots = sorted(n for n in by_unit if side[n] == "tb" and n not in parents
                      and by_unit[n]["kind"] != "Interface")

    proj = [c for c in classes if not c["lib"]]
    tests = [c for c in proj if c["role"] == "test"]
    top_tests = [c for c in tests if c["base_id"] is None or classes[c["base_id"]]["lib"]
                 or classes[c["base_id"]]["role"] != "test"]
    reached = set()

    def walk(c, depth=0):
        if c["id"] in reached or depth > 12:
            return
        reached.add(c["id"])
        for part in c.get("parts", []):
            if "class_id" in part and _owns(c, part):
                walk(classes[part["class_id"]], depth + 1)
    for t in top_tests:
        walk(t)
    loose_envs = [c for c in proj if c["role"] == "env" and c["id"] not in reached]

    diag = {}
    for d in data["diagnostics"]:
        diag.setdefault(d["file"], {})[str(d["severity"])] = d["n"]

    return {
        "meta": {"db": data["db"], "config": data["config"], "schema": data["schema"],
                 "libraries": data["libraries"]},
        "units": design,
        "packages": [{"name": u["name"], "file": u["file"], "line": u["line"],
                      "side": "tb" if u["name"] in tb_pkgs else "rtl",
                      "reason": tb_pkgs.get(u["name"], "no UVM classes or imports")}
                     for u in units if u["kind"] == "Package"],
        "instances": data["instances"],
        "classes": [dict({k: c[k] for k in ("id", "name", "scope", "base", "base_id", "file",
                                            "line", "lib", "role", "role_via", "chain", "side")},
                         parts=c.get("parts", [])) for c in classes],
        "roots": {"rtl": rtl_roots, "rtl_unused": unused_rtl, "tb": tb_roots,
                  "tests": [c["id"] for c in top_tests],
                  "loose_envs": [c["id"] for c in loose_envs]},
        "diagnostics": diag,
    }


def _owns(c, part):
    """Whether a property is a part of c (shown in the structure), not a handle or a port."""
    if part.get("lib"):
        return False  # TLM ports, events, phases
    return c["role"] in COMPONENT_ROLES or part["role"] not in COMPONENT_ROLES


def _tb_dir(path):
    parts = [p.lower() for p in os.path.dirname(path).split(os.sep)]
    return next((p for p in parts if p in TB_DIRS), "")


def _ancestor_ids(c, classes):
    out, seen, cur = [], {c["id"]}, c
    while cur["base_id"] is not None and cur["base_id"] not in seen:
        seen.add(cur["base_id"])
        out.append(cur["base_id"])
        cur = classes[cur["base_id"]]
    return out


# ---------------------------------------------------------------------------
# Page
# ---------------------------------------------------------------------------

def write_page(model, out, title):
    payload = json.dumps(model, separators=(",", ":")).replace("</", "<\\/")
    page = PAGE.replace("__TITLE__", _esc(title)).replace("__DATA__", payload)
    with open(out, "w") as f:
        f.write(page)


def _esc(s):
    return s.replace("&", "&amp;").replace("<", "&lt;").replace(">", "&gt;")


PAGE = r"""<!doctype html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>__TITLE__</title>
<style>
:root {
  --bg: #f7f7f5; --panel: #ffffff; --text: #1d1d1b; --muted: #6b6b66; --line: #e2e1dc;
  --accent: #2f5fd0; --hover: #efeee9; --sel: #dfe8fb;
  --tb: #8a4fd1; --rtl: #1f8a5b; --lib: #8b8b85; --warn: #b4541a;
  --r-test: #c2410c; --r-env: #7c3aed; --r-agent: #2563eb; --r-driver: #0891b2;
  --r-monitor: #059669; --r-sequencer: #4d7c0f; --r-scoreboard: #be123c;
  --r-sequence: #a16207; --r-item: #9d174d; --r-config: #475569; --r-reg: #0f766e;
  --r-other: #6b7280;
}
@media (prefers-color-scheme: dark) {
  :root:not([data-theme="light"]) {
    --bg: #161615; --panel: #1f1f1d; --text: #ecebe6; --muted: #a09f98; --line: #34332f;
    --accent: #7ea2f5; --hover: #2a2a27; --sel: #233257;
    --tb: #b48cf0; --rtl: #4cc28d; --lib: #8f8e88; --warn: #f0965c;
    --r-test: #fb923c; --r-env: #a78bfa; --r-agent: #60a5fa; --r-driver: #22d3ee;
    --r-monitor: #34d399; --r-sequencer: #a3e635; --r-scoreboard: #fb7185;
    --r-sequence: #facc15; --r-item: #f472b6; --r-config: #94a3b8; --r-reg: #2dd4bf;
    --r-other: #9ca3af;
  }
}
:root[data-theme="dark"] {
  --bg: #161615; --panel: #1f1f1d; --text: #ecebe6; --muted: #a09f98; --line: #34332f;
  --accent: #7ea2f5; --hover: #2a2a27; --sel: #233257;
  --tb: #b48cf0; --rtl: #4cc28d; --lib: #8f8e88; --warn: #f0965c;
  --r-test: #fb923c; --r-env: #a78bfa; --r-agent: #60a5fa; --r-driver: #22d3ee;
  --r-monitor: #34d399; --r-sequencer: #a3e635; --r-scoreboard: #fb7185;
  --r-sequence: #facc15; --r-item: #f472b6; --r-config: #94a3b8; --r-reg: #2dd4bf;
  --r-other: #9ca3af;
}
* { box-sizing: border-box; }
body { margin: 0; background: var(--bg); color: var(--text);
  font: 14px/1.45 system-ui, -apple-system, "Segoe UI", Roboto, sans-serif; }
header { padding: 16px 16px 8px; }
h1 { font-size: 18px; margin: 0 0 4px; }
.meta { color: var(--muted); font-size: 12px; word-break: break-all; }
.stats { display: flex; flex-wrap: wrap; gap: 8px; margin: 10px 0 0; }
.stat { background: var(--panel); border: 1px solid var(--line); border-radius: 8px;
  padding: 6px 10px; font-size: 12px; color: var(--muted); }
.stat b { color: var(--text); font-size: 15px; margin-right: 4px; }
nav { display: flex; gap: 4px; padding: 0 16px; border-bottom: 1px solid var(--line);
  overflow-x: auto; }
nav button { background: none; border: 0; border-bottom: 2px solid transparent; color: var(--muted);
  padding: 8px 10px; font: inherit; cursor: pointer; white-space: nowrap; }
nav button.on { color: var(--text); border-bottom-color: var(--accent); }
.toolbar { display: flex; gap: 8px; padding: 10px 16px; flex-wrap: wrap; align-items: center; }
.toolbar input { flex: 1 1 220px; min-width: 0; padding: 6px 10px; border: 1px solid var(--line);
  border-radius: 6px; background: var(--panel); color: var(--text); font: inherit; }
.toolbar button { padding: 6px 10px; border: 1px solid var(--line); border-radius: 6px;
  background: var(--panel); color: var(--text); font: inherit; cursor: pointer; }
main { display: grid; grid-template-columns: minmax(0, 1fr) 360px; gap: 12px; padding: 0 16px 24px; }
@media (max-width: 860px) { main { grid-template-columns: minmax(0, 1fr); } }
.pane { background: var(--panel); border: 1px solid var(--line); border-radius: 8px; padding: 8px;
  min-width: 0; overflow-x: auto; }
.detail { position: sticky; top: 8px; align-self: start; max-height: calc(100vh - 16px); overflow: auto; }
.section { color: var(--muted); font-size: 11px; text-transform: uppercase; letter-spacing: .06em;
  margin: 12px 6px 4px; }
.section:first-child { margin-top: 4px; }
.note { color: var(--muted); font-size: 12px; margin: 2px 6px 8px; }
ul.tree, ul.tree ul { list-style: none; margin: 0; padding: 0; }
ul.tree ul { padding-left: 18px; border-left: 1px solid var(--line); margin-left: 8px; }
.row { display: flex; align-items: baseline; gap: 6px; padding: 2px 6px; border-radius: 5px;
  cursor: pointer; white-space: nowrap; }
.row:hover { background: var(--hover); }
.row.sel { background: var(--sel); }
.row.hit .nm { background: color-mix(in srgb, var(--accent) 22%, transparent); border-radius: 3px; }
.tw { width: 12px; flex: none; color: var(--muted); font-size: 10px; text-align: center; }
.nm { font-family: ui-monospace, SFMono-Regular, Menlo, Consolas, monospace; font-size: 13px; }
.ty { color: var(--muted); font-family: ui-monospace, SFMono-Regular, Menlo, Consolas, monospace;
  font-size: 12px; }
.tag { font-size: 10.5px; padding: 0 6px; border-radius: 9px; border: 1px solid currentColor;
  line-height: 16px; flex: none; }
.tag.tb { color: var(--tb); } .tag.rtl { color: var(--rtl); } .tag.lib { color: var(--lib); }
.tag.cond, .tag.warn { color: var(--warn); }
.tag.k { color: var(--muted); }
.role { color: #fff; border: 0; background: var(--r-other); }
.role.test { background: var(--r-test); } .role.env { background: var(--r-env); }
.role.agent { background: var(--r-agent); } .role.driver { background: var(--r-driver); }
.role.monitor { background: var(--r-monitor); } .role.sequencer { background: var(--r-sequencer); }
.role.scoreboard, .role.subscriber, .role.predictor { background: var(--r-scoreboard); }
.role.sequence { background: var(--r-sequence); } .role.item { background: var(--r-item); }
.role.config, .role.object, .role.reporting { background: var(--r-config); }
.role.reg-model, .role.reg-adapter { background: var(--r-reg); }
@media (prefers-color-scheme: dark) { :root:not([data-theme="light"]) .role { color: #111; } }
:root[data-theme="dark"] .role { color: #111; }
.detail h2 { font-size: 15px; margin: 4px 6px 2px; font-family: ui-monospace, Menlo, Consolas, monospace;
  word-break: break-all; }
.detail .kv { display: grid; grid-template-columns: 92px minmax(0, 1fr); gap: 3px 8px; margin: 6px;
  font-size: 12.5px; }
.detail .kv div:nth-child(odd) { color: var(--muted); }
.detail .kv div { word-break: break-word; }
.detail table { border-collapse: collapse; width: calc(100% - 12px); margin: 4px 6px; font-size: 12px; }
.detail td { border-top: 1px solid var(--line); padding: 3px 4px; vertical-align: top;
  font-family: ui-monospace, Menlo, Consolas, monospace; word-break: break-all; }
a { color: var(--accent); text-decoration: none; }
a:hover { text-decoration: underline; }
.legend { display: flex; flex-wrap: wrap; gap: 6px; margin: 4px 6px 10px; }
.empty { color: var(--muted); padding: 12px; }
</style>
</head>
<body>
<header>
  <h1>__TITLE__</h1>
  <div class="meta" id="meta"></div>
  <div class="stats" id="stats"></div>
</header>
<nav id="tabs"></nav>
<div class="toolbar">
  <input id="q" type="search" placeholder="Find a module, instance or class name" autocomplete="off">
  <button id="expand">Expand all</button>
  <button id="collapse">Collapse</button>
  <button id="theme" title="Switch light / dark">Theme</button>
</div>
<main>
  <div class="pane" id="view"></div>
  <aside class="pane detail" id="detail"><div class="empty">Select a row to see where it is declared,
  why it is classified as it is, and what it connects to.</div></aside>
</main>
<script type="application/json" id="data">__DATA__</script>
<script>
(function () {
  "use strict";
  const M = JSON.parse(document.getElementById("data").textContent);
  const units = new Map(M.units.map(u => [u.name, u]));
  const classes = M.classes;
  const kids = new Map();
  for (const i of M.instances) { if (!kids.has(i.parent)) kids.set(i.parent, []); kids.get(i.parent).push(i); }
  const subclasses = new Map();
  for (const c of classes) if (c.base_id !== null) {
    if (!subclasses.has(c.base_id)) subclasses.set(c.base_id, []);
    subclasses.get(c.base_id).push(c);
  }
  for (const v of subclasses.values()) v.sort((a, b) => a.name.localeCompare(b.name));

  const el = (tag, cls, text) => { const e = document.createElement(tag); if (cls) e.className = cls;
    if (text !== undefined) e.textContent = text; return e; };
  const tag = (cls, text) => el("span", "tag " + cls, text);
  const roleTag = r => tag("role " + r.replace(/ /g, "-"), r);
  const sideTag = s => tag(s, s === "tb" ? "testbench" : "RTL");
  const fileLink = (file, line) => { const a = el("a", "", file.split("/").slice(-2).join("/") + ":" + line);
    a.href = "file://" + file; a.title = file; return a; };

  // --- meta and stats -------------------------------------------------------
  document.getElementById("meta").textContent = (M.meta.config ? "config " + M.meta.config + " · " : "") +
    "db " + M.meta.db + " (schema " + M.meta.schema + ")" +
    (M.meta.libraries.length ? " · libraries: " + M.meta.libraries.map(l => l.path.split("/").pop() +
      " (" + l.classes + " classes)").join(", ") : "");
  const proj = classes.filter(c => !c.lib);
  const stats = [
    [M.units.filter(u => u.side === "rtl").length, "RTL modules / interfaces"],
    [M.units.filter(u => u.side === "tb").length, "testbench modules / interfaces"],
    [M.instances.length, "instances"],
    [proj.filter(c => c.role !== "plain").length, "UVM classes"],
    [proj.filter(c => c.role === "test").length, "tests"],
    [M.packages.length, "packages"],
  ];
  const st = document.getElementById("stats");
  for (const [n, label] of stats) { const s = el("div", "stat"); s.append(el("b", "", String(n)), label); st.append(s); }

  // --- tree -----------------------------------------------------------------
  // A node: {key, label: () => [elements], children: () => nodes, detail: () => element, text}
  let current = null, selectedRow = null;
  function renderTree(container, roots, depthOpen) {
    const ul = el("ul", "tree");
    for (const n of roots) ul.append(renderNode(n, 0, depthOpen, new Set()));
    container.append(ul);
  }
  function renderNode(n, depth, depthOpen, path) {
    const li = el("li");
    const row = el("div", "row");
    const tw = el("span", "tw");
    row.append(tw, ...n.label());
    row.dataset.text = (n.text || "").toLowerCase();
    li.append(row);
    const cyclic = path.has(n.key);
    const kidsOf = cyclic ? [] : (n.children ? n.children() : []);
    let sub = null;
    const open = () => {
      if (!sub) {
        sub = el("ul");
        const p2 = new Set(path); p2.add(n.key);
        for (const k of kidsOf) sub.append(renderNode(k, depth + 1, depthOpen, p2));
        li.append(sub);
      }
      sub.hidden = false; tw.textContent = "▾";
    };
    const close = () => { if (sub) sub.hidden = true; tw.textContent = "▸"; };
    if (kidsOf.length) { tw.textContent = "▸"; li._open = open; li._close = close; }
    if (cyclic) row.append(tag("warn", "recursive"));
    row.addEventListener("click", ev => {
      if (kidsOf.length && (ev.target === tw || row.classList.contains("sel"))) {
        (sub && !sub.hidden) ? close() : open();
      }
      if (selectedRow) selectedRow.classList.remove("sel");
      row.classList.add("sel"); selectedRow = row;
      if (n.detail) showDetail(n.detail());
    });
    if (kidsOf.length && depth < depthOpen) open();
    return li;
  }
  function showDetail(node) { const d = document.getElementById("detail"); d.replaceChildren(node); }
  function kv(pairs) {
    const g = el("div", "kv");
    for (const [k, v] of pairs) { if (v === null || v === undefined || v === "") continue;
      g.append(el("div", "", k)); const c = el("div"); if (v instanceof Node) c.append(v); else c.textContent = v; g.append(c); }
    return g;
  }

  // --- units ----------------------------------------------------------------
  function unitDetail(u, inst) {
    const box = el("div");
    box.append(el("h2", "", inst ? inst.inst_name : u.name));
    const pairs = [];
    if (inst) pairs.push(["instance of", u ? u.name : inst.type_name], ["written in", inst.scope],
      ["at", fileLink(inst.file, inst.line)]);
    if (u) {
      const side = el("span"); side.append(sideTag(u.side), " " + u.reason);
      pairs.push(["kind", u.kind], ["side", side], ["declared", fileLink(u.file, u.line)]);
      if (u.parents.length) pairs.push(["used in", u.parents.join(", ")]);
      if (u.vif_users.length) pairs.push(["virtual in", u.vif_users.join(", ")]);
      const d = M.diagnostics[u.file];
      if (d) pairs.push(["diagnostics", Object.entries(d).map(([s, n]) => n + " " +
        ({1: "error", 2: "warning", 3: "note"}[s] || "sev " + s) + (n > 1 ? "s" : "")).join(", ") + " in its file"]);
    } else pairs.push(["note", "not declared in this project (a library cell, or missing)"]);
    box.append(kv(pairs));
    if (u && u.ports.length) {
      box.append(el("div", "section", "Ports (" + u.ports.length + ")"));
      const t = el("table");
      for (const p of u.ports) { const tr = el("tr"); tr.append(el("td", "", p.direction || "—"), el("td", "", p.name),
        el("td", "", p.type)); t.append(tr); }
      box.append(t);
    }
    const ch = u ? (kids.get(u.name) || []) : [];
    if (ch.length) {
      box.append(el("div", "section", "Instantiates (" + ch.length + ")"));
      const t = el("table");
      for (const i of ch) { const tr = el("tr"); tr.append(el("td", "", i.inst_name), el("td", "", i.type_name)); t.append(tr); }
      box.append(t);
    }
    return box;
  }
  function instNode(inst) {
    const u = units.get(inst.type_name);
    return {
      key: "u:" + inst.type_name, text: inst.inst_name + " " + inst.type_name,
      label: () => {
        const out = [el("span", "nm", inst.inst_name + (inst.is_array ? "[]" : "")), el("span", "ty", inst.type_name)];
        if (inst.scope !== inst.parent) out.push(tag("k", inst.scope.slice(inst.parent.length + 2)));
        if (inst.conditional) out.push(tag("cond", "generate if"));
        if (u && u.kind !== "Module") out.push(tag("k", u.kind.toLowerCase()));
        if (u && units.get(inst.parent) && u.side !== units.get(inst.parent).side) out.push(sideTag(u.side));
        if (!u) out.push(tag("lib", "not in project"));
        return out;
      },
      children: () => u ? (kids.get(u.name) || []).map(instNode) : [],
      detail: () => unitDetail(u, inst),
    };
  }
  function unitNode(name, extra) {
    const u = units.get(name);
    return {
      key: "u:" + name, text: name,
      label: () => { const out = [el("span", "nm", name)];
        if (u) out.push(tag("k", u.kind.toLowerCase()), sideTag(u.side));
        if (extra) out.push(el("span", "ty", extra)); return out; },
      children: () => (kids.get(name) || []).map(instNode),
      detail: () => unitDetail(u, null),
    };
  }

  // --- classes --------------------------------------------------------------
  function classDetail(c) {
    const box = el("div");
    box.append(el("h2", "", c.name));
    const role = el("span"); role.append(roleTag(c.role));
    if (c.role_via && c.role_via !== c.name) role.append(" extends " + c.role_via + (c.chain[0] !== c.role_via ? " (through " + c.chain.slice(0, c.chain.indexOf(c.role_via)).join(" → ") + ")" : ""));
    box.append(kv([["package", c.scope || "(compilation unit)"], ["role", role],
      ["extends", c.chain.length ? c.chain.join(" → ") : "—"],
      ["declared", fileLink(c.file, c.line)], ["from", c.lib ? "a library DB" : ""],
      ["subclasses", (subclasses.get(c.id) || []).length ? (subclasses.get(c.id) || []).map(s => s.name).join(", ") : ""]]));
    if (c.parts.length) {
      box.append(el("div", "section", "Holds (" + c.parts.length + ")"));
      const t = el("table");
      for (const p of c.parts) { const tr = el("tr");
        const what = el("td"); if (p.vif) what.append(tag("k", "virtual"), " " + p.vif);
        else what.append(roleTag(p.role), " " + classes[p.class_id].name + (p.container ? " []" : ""));
        tr.append(el("td", "", p.name), what, el("td", "", p.inherited_from ? "from " + p.inherited_from : ""));
        t.append(tr); }
      box.append(t);
    }
    return box;
  }
  function classLabel(c, prefix) {
    const out = [];
    if (prefix) out.push(el("span", "nm", prefix), el("span", "ty", c.name));
    else out.push(el("span", "nm", c.name));
    out.push(roleTag(c.role));
    if (c.lib) out.push(tag("lib", "library"));
    return out;
  }
  function partNode(c, viaName, container) {
    return {
      key: "c:" + c.id, text: (viaName || "") + " " + c.name,
      label: () => { const l = classLabel(c, viaName ? viaName + (container ? "[]" : "") : null); return l; },
      children: () => c.parts.filter(p => p.vif || !p.lib).map(p => p.vif ? vifNode(p)
        : owns(c, p) ? partNode(classes[p.class_id], p.name, p.container) : handleNode(classes[p.class_id], p)),
      detail: () => classDetail(c),
    };
  }
  const COMPONENT = new Set(["test", "env", "agent", "driver", "monitor", "sequencer", "scoreboard",
    "subscriber", "predictor", "component"]);
  const owns = (c, p) => COMPONENT.has(c.role) || !COMPONENT.has(p.role);
  function handleNode(k, p) {
    return { key: "h:" + k.id + p.name, text: p.name + " " + k.name,
      label: () => [el("span", "nm", p.name), el("span", "ty", k.name), roleTag(k.role), tag("k", "handle")],
      children: () => [], detail: () => classDetail(k) };
  }
  function vifNode(p) {
    const name = p.vif.split(".")[0];
    return { key: "v:" + p.name + p.vif, text: p.name + " " + p.vif,
      label: () => [el("span", "nm", p.name), tag("k", "virtual interface"), el("span", "ty", p.vif)],
      children: () => [], detail: () => unitDetail(units.get(name), null) };
  }
  function inheritNode(c) {
    return { key: "i:" + c.id, text: c.name,
      label: () => { const l = classLabel(c); const n = (subclasses.get(c.id) || []).length;
        if (n) l.push(el("span", "ty", n + " subclass" + (n > 1 ? "es" : ""))); return l; },
      children: () => (subclasses.get(c.id) || []).filter(s => !s.lib || hasProjectBelow(s)).map(inheritNode),
      detail: () => classDetail(c) };
  }
  const belowMemo = new Map();
  function hasProjectBelow(c) {
    if (belowMemo.has(c.id)) return belowMemo.get(c.id);
    belowMemo.set(c.id, false);
    const r = (subclasses.get(c.id) || []).some(s => !s.lib || hasProjectBelow(s));
    belowMemo.set(c.id, r); return r;
  }

  // --- tabs -----------------------------------------------------------------
  const view = document.getElementById("view");
  const section = (t, note) => { view.append(el("div", "section", t)); if (note) view.append(el("div", "note", note)); };
  const TABS = {
    "Design (RTL)": () => {
      section("Design under test", "Modules the testbench instantiates, and the hierarchy below them. Tags: generate scope, " +
        "'generate if' for an instance in an if/case generate branch.");
      if (M.roots.rtl.length) renderTree(view, M.roots.rtl.map(n => unitNode(n)), 1);
      else view.append(el("div", "empty", "No testbench instantiates a design module."));
      const unused = M.roots.rtl_unused;
      if (unused.length) {
        section("Not instantiated (" + unused.length + ")", "RTL modules nothing in the project instantiates: other tops, or unused library cells.");
        renderTree(view, unused.map(n => unitNode(n)), 0);
      }
      const pk = M.packages.filter(p => p.side === "rtl");
      if (pk.length) { section("Design packages (" + pk.length + ")");
        renderTree(view, pk.map(p => ({ key: "p:" + p.name, text: p.name, label: () => [el("span", "nm", p.name), tag("k", "package")],
          detail: () => { const b = el("div"); b.append(el("h2", "", p.name), kv([["declared", fileLink(p.file, p.line)], ["side", p.reason]])); return b; } })), 0); }
    },
    "Testbench": () => {
      section("Testbench tops", "Modules classified as testbench, with what they create. The design under test is tagged RTL.");
      if (M.roots.tb.length) renderTree(view, M.roots.tb.map(n => unitNode(n)), 1);
      else view.append(el("div", "empty", "No testbench module found."));
      const ifs = M.units.filter(u => u.kind === "Interface");
      if (ifs.length) {
        section("Interfaces (" + ifs.length + ")", "Where each is created, and which classes reach it through a virtual interface.");
        renderTree(view, ifs.sort((a, b) => a.name.localeCompare(b.name)).map(u => ({ key: "if:" + u.name, text: u.name,
          label: () => { const l = [el("span", "nm", u.name), sideTag(u.side)];
            if (u.parents.length) l.push(el("span", "ty", "in " + u.parents.join(", ")));
            if (u.vif_users.length) l.push(tag("k", u.vif_users.length + " class" + (u.vif_users.length > 1 ? "es" : "")));
            return l; },
          children: () => u.vif_users.map(n => classes.find(c => c.name === n && !c.lib)).filter(Boolean).map(c => partNode(c)),
          detail: () => unitDetail(u, null) })), 0);
      }
      const pk = M.packages.filter(p => p.side === "tb");
      if (pk.length) { section("Testbench packages (" + pk.length + ")");
        renderTree(view, pk.map(p => ({ key: "p:" + p.name, text: p.name,
          label: () => [el("span", "nm", p.name), tag("k", "package"), el("span", "ty", p.reason)],
          children: () => classes.filter(c => !c.lib && c.scope === p.name).map(c => ({ key: "c:" + c.id, text: c.name,
            label: () => classLabel(c), detail: () => classDetail(c) })),
          detail: () => { const b = el("div"); b.append(el("h2", "", p.name), kv([["declared", fileLink(p.file, p.line)], ["side", p.reason]])); return b; } })), 0); }
    },
    "UVM structure": () => {
      const legend = el("div", "legend");
      for (const r of ["test", "env", "agent", "driver", "monitor", "sequencer", "scoreboard", "sequence", "item", "config", "reg model", "component", "object"])
        legend.append(roleTag(r));
      view.append(legend);
      section("Tests and what they are built of", "Each base test, then the components and objects it holds as class properties " +
        "(its own and inherited), down to the drivers and monitors and their virtual interfaces. A component a sequence or object only " +
        "points to is a 'handle'; TLM ports and events are listed in the detail panel. Derived tests are in Class hierarchy.");
      const roots = M.roots.tests.map(i => partNode(classes[i]));
      if (roots.length) renderTree(view, roots, 3);
      else view.append(el("div", "empty", "No class extends uvm_test."));
      if (M.roots.loose_envs.length) {
        section("Environments no test holds", "Envs the walk from the tests did not reach (often a base env, or one held through a type parameter).");
        renderTree(view, M.roots.loose_envs.map(i => partNode(classes[i])), 1);
      }
      const byRole = new Map();
      for (const c of proj) if (c.role !== "plain") { if (!byRole.has(c.role)) byRole.set(c.role, []); byRole.get(c.role).push(c); }
      section("All UVM classes by role");
      renderTree(view, [...byRole.entries()].sort((a, b) => b[1].length - a[1].length).map(([r, cs]) => ({
        key: "r:" + r, text: r, label: () => [roleTag(r), el("span", "ty", cs.length + " class" + (cs.length > 1 ? "es" : ""))],
        children: () => cs.sort((a, b) => a.name.localeCompare(b.name)).map(c => ({ key: "c:" + c.id, text: c.name,
          label: () => [el("span", "nm", c.name), el("span", "ty", c.scope)], detail: () => classDetail(c) })) })), 0);
    },
    "Class hierarchy": () => {
      section("Who extends whom", "From each root base class down. Library (UVM) classes appear only where a project class is below them.");
      const roots = classes.filter(c => (c.base_id === null) && (!c.lib || hasProjectBelow(c)))
        .sort((a, b) => (a.lib === b.lib ? a.name.localeCompare(b.name) : a.lib ? -1 : 1));
      renderTree(view, roots.map(inheritNode), 2);
    },
  };
  const tabs = document.getElementById("tabs");
  let active = null;
  function show(name) {
    active = name; view.replaceChildren(); selectedRow = null;
    for (const b of tabs.children) b.classList.toggle("on", b.textContent === name);
    TABS[name](); applyFilter();
    try { localStorage.setItem("svlsp-graph-tab", name); } catch (e) {}
  }
  for (const name of Object.keys(TABS)) { const b = el("button", "", name); b.onclick = () => show(name); tabs.append(b); }

  // --- search, expand, theme -----------------------------------------------
  const q = document.getElementById("q");
  function applyFilter() {
    const s = q.value.trim().toLowerCase();
    for (const r of view.querySelectorAll(".row")) r.classList.toggle("hit", !!s && r.dataset.text.includes(s));
  }
  q.addEventListener("input", () => {
    const s = q.value.trim().toLowerCase();
    if (s.length >= 2) expandAll(4);
    applyFilter();
    const first = view.querySelector(".row.hit"); if (first) first.scrollIntoView({ block: "nearest" });
  });
  function expandAll(levels) {
    for (let k = 0; k < levels; k++)
      for (const li of view.querySelectorAll("li")) if (li._open && !li.closest("[hidden]")) li._open();
  }
  document.getElementById("expand").onclick = () => { expandAll(6); applyFilter(); };
  document.getElementById("collapse").onclick = () => show(active);
  document.getElementById("theme").onclick = () => {
    const dark = document.documentElement.dataset.theme ? document.documentElement.dataset.theme === "dark"
      : matchMedia("(prefers-color-scheme: dark)").matches;
    document.documentElement.dataset.theme = dark ? "light" : "dark";
  };
  let start = "Design (RTL)";
  try { const t = localStorage.getItem("svlsp-graph-tab"); if (t && TABS[t]) start = t; } catch (e) {}
  const fromHash = () => { const h = decodeURIComponent(location.hash.slice(1)); return TABS[h] ? h : null; };
  show(fromHash() || start);
  window.addEventListener("hashchange", () => { const h = fromHash(); if (h) show(h); });
})();
</script>
</body>
</html>
"""


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("db", help="an svlsp DB (schema 22 or later), or a project config "
                               "(.svlsp.json / .f) whose DB to read")
    ap.add_argument("-o", "--output", default="svlsp-graph.html", help="the page to write")
    ap.add_argument("--lib", action="append", default=[], help="a library DB to attach (repeatable)")
    ap.add_argument("--no-config-libs", action="store_true",
                    help="don't attach the library DBs the project's config lists")
    ap.add_argument("--title", help="the page title (default: the config's directory name)")
    ap.add_argument("--json", action="store_true", help="write the model as JSON instead of a page")
    args = ap.parse_args()
    data = read_db(database_for(args.db), args.lib, not args.no_config_libs)
    model = build_model(data)
    if args.json:
        with open(args.output, "w") as f:
            json.dump(model, f, indent=1)
    else:
        title = args.title or ((os.path.basename(os.path.dirname(data["config"])) if data["config"]
                                else os.path.basename(args.db)) + " — design and testbench")
        write_page(model, args.output, title)
    rtl = sum(1 for u in model["units"] if u["side"] == "rtl")
    tb = len(model["units"]) - rtl
    roles = {}
    for c in model["classes"]:
        if not c["lib"]:
            roles[c["role"]] = roles.get(c["role"], 0) + 1
    print(f"{args.output}: {rtl} RTL and {tb} testbench modules/interfaces, "
          f"{len(model['instances'])} instances, "
          f"{sum(1 for c in model['classes'] if not c['lib'])} classes "
          f"({', '.join(f'{n} {r}' for r, n in sorted(roles.items(), key=lambda x: -x[1]))})")


if __name__ == "__main__":
    main()
