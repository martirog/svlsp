#!/usr/bin/env python3
"""tools/svlsp_graph.py, the first external reader of svlsp's DB (plan.md §6.20).

Builds tests/tools/fixtures/graph_project with `svlsp --build-db`, then
checks what the tool reads from it through the v_* views: RTL vs.
testbench, the UVM roles, the UVM structure, and that it never writes the
DB. Run: make test-tools (SVLSP_BIN picks the binary; default
build/release/svlsp).
"""

import hashlib
import json
import os
import shutil
import sqlite3
import subprocess
import sys
import tempfile
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
TOOL = os.path.join(ROOT, "tools", "svlsp_graph.py")
PROJECT = os.path.join(ROOT, "tests", "tools", "fixtures", "graph_project")
SVLSP = os.environ.get("SVLSP_BIN", os.path.join(ROOT, "build", "release", "svlsp"))


def digest(path):
    with open(path, "rb") as f:
        return hashlib.sha256(f.read()).hexdigest()


class GraphToolTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if not os.access(SVLSP, os.X_OK):
            raise unittest.SkipTest(f"no svlsp binary at {SVLSP} (set SVLSP_BIN)")
        cls.tmp = tempfile.mkdtemp(prefix="svlsp-graph-test.")
        cls.db = os.path.join(cls.tmp, "project.db")
        subprocess.run([SVLSP, "--build-db", os.path.join(PROJECT, "project.svlsp.json"),
                        "--output", cls.db], check=True, stdout=subprocess.PIPE,
                       stderr=subprocess.PIPE)
        cls.db_hash = digest(cls.db)
        out = os.path.join(cls.tmp, "model.json")
        cls.run_tool(cls.db, "--json", "-o", out)
        with open(out) as f:
            cls.model = json.load(f)
        cls.units = {u["name"]: u for u in cls.model["units"]}
        cls.classes = {c["name"]: c for c in cls.model["classes"] if not c["lib"]}
        cls.all_classes = cls.model["classes"]

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.tmp, ignore_errors=True)

    @staticmethod
    def run_tool(*args, check=True):
        return subprocess.run([sys.executable, TOOL] + list(args), check=check,
                              stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                              universal_newlines=True)

    def test_rtl_and_testbench_are_separated(self):
        side = {n: u["side"] for n, u in self.units.items()}
        self.assertEqual(side, {"alu": "rtl", "core": "rtl", "spare_cell": "rtl",
                                "bus_if": "tb", "tb_top": "tb"})
        self.assertIn("design under test", self.units["core"]["reason"])
        self.assertIn("instantiated by core", self.units["alu"]["reason"])
        self.assertIn("imports uvm_pkg", self.units["tb_top"]["reason"])
        self.assertIn("virtual interface", self.units["bus_if"]["reason"])
        # The fixture lives under tests/: the directory hint must look only
        # below the project's own root.
        self.assertNotIn("directory", self.units["spare_cell"]["reason"])

    def test_tree_roots(self):
        roots = self.model["roots"]
        self.assertEqual(roots["rtl"], ["core"])
        self.assertEqual(roots["rtl_unused"], ["spare_cell"])
        self.assertEqual(roots["tb"], ["tb_top"])
        self.assertEqual([self.all_classes[i]["name"] for i in roots["tests"]], ["base_test"])
        self.assertEqual(roots["loose_envs"], [])

    def test_instances_carry_generate_scope(self):
        inst = {i["inst_name"]: i for i in self.model["instances"]}
        self.assertEqual(inst["u_alu1"]["scope"], "core::g_second")
        self.assertEqual(inst["u_alu1"]["conditional"], 1)
        self.assertEqual(inst["dut"]["type_name"], "core")

    def test_uvm_roles_follow_the_nearest_uvm_base(self):
        roles = {n: c["role"] for n, c in self.classes.items()}
        self.assertEqual(roles, {
            "bus_item": "item", "bus_cfg": "config", "bus_driver": "driver",
            "bus_monitor": "monitor", "bus_sequencer": "sequencer", "bus_agent": "agent",
            "top_env": "env", "add_seq": "sequence", "base_test": "test",
            "smoke_test": "test", "scratch_counter": "plain"})
        # A sequence extends uvm_sequence_item too: the nearest base wins.
        self.assertEqual(self.classes["add_seq"]["role_via"], "uvm_sequence")
        self.assertEqual(self.classes["smoke_test"]["chain"][:2], ["base_test", "uvm_test"])
        # UVM compiled with the project counts as the library.
        uvm_test = [c for c in self.all_classes if c["name"] == "uvm_test"]
        self.assertTrue(uvm_test and uvm_test[0]["lib"])

    def test_uvm_structure_from_class_properties(self):
        parts = lambda n: {p["name"]: p for p in self.classes[n]["parts"]}
        agent = parts("bus_agent")
        self.assertEqual({k: v["role"] for k, v in agent.items()},
                         {"drv": "driver", "mon": "monitor", "sqr": "sequencer", "cfg": "config"})
        self.assertTrue(parts("top_env")["agents"]["container"])
        self.assertEqual(parts("bus_driver")["vif"]["vif"], "bus_if")
        self.assertTrue(parts("bus_monitor")["ap"]["lib"])  # a TLM port, not a part
        # Inherited properties count, and say where they come from.
        self.assertEqual(parts("smoke_test")["env"]["inherited_from"], "base_test")

    def test_page_is_self_contained(self):
        page = os.path.join(self.tmp, "page.html")
        self.run_tool(self.db, "-o", page, "--title", "fixture")
        with open(page) as f:
            text = f.read()
        self.assertIn("<title>fixture</title>", text)
        self.assertNotIn("<script src", text)
        self.assertNotIn("http://", text.replace("http://www.w3.org", ""))
        data = text.split('<script type="application/json" id="data">', 1)[1].split("</script>", 1)[0]
        self.assertEqual(json.loads(data)["roots"]["rtl"], ["core"])

    def test_the_db_is_only_read(self):
        self.run_tool(self.db, "-o", os.path.join(self.tmp, "again.html"))
        self.assertEqual(digest(self.db), self.db_hash)

    def test_a_live_wal_db_is_read_while_another_connection_writes(self):
        # As the server holds a project's "database": WAL, one writer.
        live = os.path.join(self.tmp, "live.db")
        shutil.copy(self.db, live)
        writer = sqlite3.connect(live, isolation_level=None)
        writer.execute("PRAGMA journal_mode = WAL")
        writer.execute("BEGIN IMMEDIATE")
        writer.execute("DELETE FROM symbols WHERE kind = 'Instance'")  # not committed
        try:
            out = os.path.join(self.tmp, "live.json")
            self.run_tool(live, "--json", "-o", out)
            with open(out) as f:
                self.assertEqual(len(json.load(f)["instances"]), len(self.model["instances"]))
        finally:
            writer.execute("ROLLBACK")
            writer.close()

    def test_a_config_names_its_database(self):
        # A config with "database" (relative to it) is read through the config.
        proj = os.path.join(self.tmp, "proj")
        shutil.copytree(PROJECT, proj)
        cfg = os.path.join(proj, "project.svlsp.json")
        with open(cfg) as f:
            c = json.load(f)
        c["database"] = "built.db"
        with open(cfg, "w") as f:
            json.dump(c, f)
        shutil.copy(self.db, os.path.join(proj, "built.db"))
        out = os.path.join(self.tmp, "via-config.json")
        self.run_tool(cfg, "--json", "-o", out)
        with open(out) as f:
            self.assertTrue(json.load(f)["meta"]["db"].endswith("built.db"))
        # Without one, svlsp's default cache path.
        del c["database"]
        with open(cfg, "w") as f:
            json.dump(c, f)
        # (The path's formula is pinned against ProjectRegistry::
        # defaultDatabasePath by the unit test "the default database path is
        # the documented formula".)
        cache = os.path.join(self.tmp, "cache")
        env = dict(os.environ, XDG_CACHE_HOME=cache)
        default = os.path.join(cache, "svlsp", hashlib.sha256(
            os.path.realpath(cfg).encode()).hexdigest()[:16] + ".db")
        os.makedirs(os.path.dirname(default))
        shutil.copy(self.db, default)
        r = subprocess.run([sys.executable, TOOL, cfg, "--json", "-o", out], env=env,
                           stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                           universal_newlines=True)
        self.assertEqual(r.returncode, 0, r.stderr)
        with open(out) as f:
            self.assertEqual(json.load(f)["meta"]["db"], default)

    def test_an_older_schema_is_refused(self):
        old = os.path.join(self.tmp, "old.db")
        shutil.copy(self.db, old)
        conn = sqlite3.connect(old)
        conn.execute("UPDATE schema_version SET version = 21")
        conn.commit()
        conn.close()
        r = self.run_tool(old, "-o", os.path.join(self.tmp, "x.html"), check=False)
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("schema 21", r.stderr)


if __name__ == "__main__":
    unittest.main()
