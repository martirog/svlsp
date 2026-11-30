// One macro scope for a project, in compile order (plan.md §6.43): a
// project config is one compilation unit (IEEE 1800-2017 3.12.1 a), so a
// `define holds from where it is read to the end of the compile -- in the
// rest of its file and in every file after it in the config's order
// (5.6.4, 22.2), for `ifdef / `ifndef and expansion alike, with no package
// or module scope (22.5.1). Each file records what it read of the macros
// it inherited and what it leaves behind; a later file recompiles only when
// what it read changes.

#include <catch2/catch_test_macros.hpp>
#include "db/compilation_controller.h"
#include "db/database.h"
#include "db/project_refresher.h"
#include "db/symbol_database.h"
#include "lsp/symbol_resolution.h"
#include "lsp/definition.h"
#include "lsp/macro_resolution.h"
#include "compiler/project_config.h"
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

struct MS {
    Database              db{":memory:"};
    SymbolDatabase        sdb{db};
    std::ostringstream    log;
    CompilationController ctrl{sdb, &log};
    ProjectConfig         config;
    std::string           dir;
    int                   age{600};  // seconds; each write is newer than the last

    explicit MS(const std::string& name) : dir("/tmp/svlsp_test_macro_scope/" + name)
    {
        db.initSchema();
        ctrl.setTypeChecker(checkTypeRefs);
        ctrl.setCalleeResolver(resolveCallees);
        fs::remove_all(dir);
        fs::create_directories(dir + "/inc");
        config.includeDirs = {dir + "/inc"};
    }
    std::string file(const std::string& rel) const { return dir + "/" + rel; }
    void write(const std::string& rel, const std::string& text)
    {
        const std::string p = file(rel);
        fs::create_directories(fs::path(p).parent_path());
        std::ofstream(p) << text;
        fs::last_write_time(p, fs::file_time_type::clock::now() - std::chrono::seconds(age));
        age -= 10;
    }
    void order(std::initializer_list<const char*> rels)
    {
        config.files.clear();
        for (const char* r : rels) config.files.push_back(file(r));
    }
    ProjectRefresher::Result refresh(int jobs = 1)
    {
        log.str("");
        return ProjectRefresher::refresh(dir + "/.svlsp.json", config, ctrl, sdb, "", jobs);
    }
    std::string diags(const std::string& rel) const
    {
        std::string out;
        for (const auto& d : sdb.diagnosticsForFile(file(rel)))
            out += std::to_string(d.line) + ": " + d.message + "\n";
        return out;
    }
    bool declared(const std::string& name) const { return !sdb.findSymbolsByName(name).empty(); }
    // Whether the last refresh compiled `rel` (a "[parsed] <path>" line not
    // marked cached).
    bool compiledLast(const std::string& rel) const
    {
        const std::string line = "[parsed] " + file(rel) + "\n";
        return log.str().find(line) != std::string::npos;
    }
};

bool has(const std::string& text, const std::string& what)
{
    return text.find(what) != std::string::npos;
}

} // namespace

TEST_CASE("macro scope: a macro defined in an earlier file is defined, and expands, in a later "
          "one",
          "[db][macro-scope]")
{
    MS f("earlier");
    f.write("a.sv", "`define MS_WIDTH 8\n"
                    "`define MS_MAKE(n) module n; endmodule\n"
                    "module ms_a; endmodule\n");
    f.write("b.sv", "module ms_b;\n  logic [`MS_WIDTH-1:0] x;\nendmodule\n"
                    "`MS_MAKE(ms_made_by_b)\n");

    SECTION("a before b")
    {
        f.order({"a.sv", "b.sv"});
        f.refresh();
        CHECK(f.diags("b.sv").empty());
        CHECK(f.declared("ms_made_by_b"));  // the body was expanded
    }
    SECTION("b before a: not defined yet where b uses it")
    {
        f.order({"b.sv", "a.sv"});
        f.refresh();
        CHECK(has(f.diags("b.sv"), "undefined macro `MS_WIDTH`"));
        CHECK_FALSE(f.declared("ms_made_by_b"));
    }
}

TEST_CASE("macro scope: a define inside a package holds after endpackage and in later files",
          "[db][macro-scope]")
{
    MS f("package");
    f.write("p.sv", "package ms_p;\n  `define MS_IN_PKG 3\nendpackage\n"
                    "module ms_after_pkg;\n  int v = `MS_IN_PKG;\nendmodule\n");
    f.write("q.sv", "module ms_q;\n  int w = `MS_IN_PKG;\nendmodule\n");  // no import
    f.order({"p.sv", "q.sv"});
    f.refresh();
    CHECK(f.diags("p.sv").empty());
    CHECK(f.diags("q.sv").empty());
}

TEST_CASE("macro scope: a guarded header read by two files is read once, by the first",
          "[db][macro-scope]")
{
    MS f("guard");
    f.write("inc/hdr.svh", "`ifndef MS_HDR_SVH\n`define MS_HDR_SVH\n"
                           "`define MS_HDR_MACRO 1\n"
                           "module ms_hdr_mod; endmodule\n`endif\n");
    f.write("a.sv", "`include \"hdr.svh\"\nmodule ms_ga; int x = `MS_HDR_MACRO; endmodule\n");
    f.write("b.sv", "`include \"hdr.svh\"\nmodule ms_gb; int y = `MS_HDR_MACRO; endmodule\n");
    f.order({"a.sv", "b.sv"});
    f.refresh();
    // a's own guard wasn't predefined: the header's module is declared once.
    CHECK(f.sdb.findSymbolsByName("ms_hdr_mod").size() == 1);
    CHECK(f.diags("a.sv").empty());
    CHECK(f.diags("b.sv").empty());
    // b recompiled on its own still skips the body and keeps a's records.
    std::ifstream in(f.file("b.sv"));
    std::stringstream ss;
    ss << in.rdbuf();
    f.ctrl.compile(f.file("b.sv"), ss.str(), &f.config, nullptr, /*forceRecompile=*/true);
    CHECK(f.sdb.findSymbolsByName("ms_hdr_mod").size() == 1);
    CHECK(f.diags("b.sv").empty());
}

TEST_CASE("macro scope: `undef and `undefineall end a macro for the files after them",
          "[db][macro-scope]")
{
    MS f("undef");
    f.write("a.sv", "`define MS_GONE 1\n`define MS_KEPT 2\nmodule ms_ua; endmodule\n");
    f.write("c.sv", "module ms_uc; int k = `MS_KEPT; int g = `MS_GONE; endmodule\n");

    SECTION("`undef")
    {
        f.write("b.sv", "`undef MS_GONE\nmodule ms_ub; endmodule\n");
        f.order({"a.sv", "b.sv", "c.sv"});
        f.refresh();
        const auto d = f.diags("c.sv");
        CHECK(has(d, "undefined macro `MS_GONE`"));
        CHECK_FALSE(has(d, "MS_KEPT"));
    }
    SECTION("`undefineall")
    {
        f.write("b.sv", "`undefineall\n`define MS_KEPT 5\nmodule ms_ub; endmodule\n");
        f.order({"a.sv", "b.sv", "c.sv"});
        f.refresh();
        const auto d = f.diags("c.sv");
        CHECK(has(d, "undefined macro `MS_GONE`"));
        CHECK_FALSE(has(d, "MS_KEPT"));
    }
}

TEST_CASE("macro scope: files sharing one guard take the body of whichever comes first; "
          "reordering recompiles them",
          "[db][macro-scope]")
{
    MS f("shared_guard");
    f.write("x.sv", "`ifndef MS_SHARED\n`define MS_SHARED\nmodule ms_from_x; endmodule\n`endif\n");
    f.write("y.sv", "`ifndef MS_SHARED\n`define MS_SHARED\nmodule ms_from_y; endmodule\n`endif\n");
    f.write("z.sv", "module ms_unrelated; endmodule\n");
    f.order({"x.sv", "y.sv", "z.sv"});
    f.refresh();
    CHECK(f.declared("ms_from_x"));
    CHECK_FALSE(f.declared("ms_from_y"));

    f.order({"y.sv", "x.sv", "z.sv"});
    f.refresh();
    CHECK(f.declared("ms_from_y"));
    CHECK_FALSE(f.declared("ms_from_x"));
    CHECK(f.compiledLast("x.sv"));
    CHECK(f.compiledLast("y.sv"));
    CHECK_FALSE(f.compiledLast("z.sv"));  // read no macro: cached
}

TEST_CASE("macro scope: editing a define recompiles the later files that use it, not others",
          "[db][macro-scope]")
{
    MS f("edit");
    f.write("a.sv", "`define MS_EDIT_MAKE(n) module n; endmodule\nmodule ms_ea; endmodule\n");
    f.write("b.sv", "`MS_EDIT_MAKE(ms_made_one)\n");
    f.write("c.sv", "module ms_ec; endmodule\n");
    f.order({"a.sv", "b.sv", "c.sv"});
    f.refresh();
    REQUIRE(f.declared("ms_made_one"));

    SECTION("a changed body: b recompiles with it, c stays cached")
    {
        f.write("a.sv", "`define MS_EDIT_MAKE(n) module n``_v2; endmodule\nmodule ms_ea; endmodule\n");
        f.refresh();
        CHECK(f.declared("ms_made_one_v2"));
        CHECK_FALSE(f.declared("ms_made_one"));
        CHECK(f.compiledLast("b.sv"));
        CHECK_FALSE(f.compiledLast("c.sv"));
    }
    SECTION("the define removed: b's error comes back; restored: it goes")
    {
        f.write("a.sv", "module ms_ea; endmodule\n");
        f.refresh();
        CHECK(has(f.diags("b.sv"), "undefined macro `MS_EDIT_MAKE`"));
        f.write("a.sv", "`define MS_EDIT_MAKE(n) module n; endmodule\nmodule ms_ea; endmodule\n");
        f.refresh();
        CHECK(f.diags("b.sv").empty());
    }
    SECTION("a compiled on its own (an edit in the editor) names b as the file to re-check")
    {
        const std::string text =
            "`define MS_EDIT_MAKE(n) module n``_ed; endmodule\nmodule ms_ea; endmodule\n";
        f.ctrl.compile(f.file("a.sv"), text, &f.config);
        const auto deps = f.ctrl.takeMacroDependents();
        CHECK(deps == std::vector<std::string>{f.file("b.sv")});
    }
}

TEST_CASE("macro scope: a parallel build gives what a sequential one does",
          "[db][macro-scope]")
{
    MS f("parallel");
    f.write("defs.sv", "`define MS_PAR_W 4\n`define MS_PAR_MAKE(n) module n; endmodule\n");
    std::vector<std::string> rels{"defs.sv"};
    for (int i = 0; i < 8; ++i) {
        const std::string rel = "u" + std::to_string(i) + ".sv";
        f.write(rel, "`MS_PAR_MAKE(ms_par_" + std::to_string(i) +
                         ")\nmodule ms_paru" + std::to_string(i) +
                         "; logic [`MS_PAR_W-1:0] v; endmodule\n");
        rels.push_back(rel);
    }
    f.config.files.clear();
    for (const auto& r : rels) f.config.files.push_back(f.file(r));
    f.refresh(/*jobs=*/4);
    for (int i = 0; i < 8; ++i) {
        CHECK(f.declared("ms_par_" + std::to_string(i)));
        CHECK(f.diags("u" + std::to_string(i) + ".sv").empty());
    }
}

TEST_CASE("macro scope: a config define and the files' defines are one scope",
          "[db][macro-scope]")
{
    MS f("config_define");
    f.config.defines["MS_CFG"] = "7";
    f.write("a.sv", "`undef MS_CFG\nmodule ms_ca; endmodule\n");
    f.write("b.sv", "module ms_cb; int c = `MS_CFG; endmodule\n");
    f.write("c.sv", "module ms_cc; int c = `MS_CFG; endmodule\n");
    SECTION("undefined by an earlier file")
    {
        f.order({"a.sv", "b.sv"});
        f.refresh();
        CHECK(has(f.diags("b.sv"), "undefined macro `MS_CFG`"));
    }
    SECTION("defined for the files before that")
    {
        f.order({"c.sv", "a.sv"});
        f.refresh();
        CHECK(f.diags("c.sv").empty());
    }
}

TEST_CASE("macro scope: definition opens the define in effect where the macro is used",
          "[db][macro-scope]")
{
    // a.sv and m.sv both define MS_TWO; u.sv, after both, sees m.sv's (the
    // latest read prevails, IEEE 1800-2017 22.5.1 c) -- not a.sv's, which
    // path order would give.
    MS f("definition");
    f.write("a.sv", "`define MS_TWO 1\nmodule ms_da; endmodule\n");
    f.write("m.sv", "module ms_dm; endmodule\n`define MS_TWO 2\n");
    f.write("u.sv", "module ms_du;\n  int t = `MS_TWO;\nendmodule\n");
    f.order({"a.sv", "m.sv", "u.sv"});
    f.refresh();
    REQUIRE(f.diags("u.sv").empty());

    const auto at = f.sdb.inheritedMacroAt(f.file("u.sv"), "MS_TWO");
    REQUIRE(at);
    CHECK(at->first == f.file("m.sv"));
    CHECK(at->second == 2);

    std::ifstream in(f.file("u.sv"));
    std::stringstream ss;
    ss << in.rdbuf();
    lsp::DefinitionParams params;
    params.textDocument.uri = lsp::DocumentUri::fromPath(f.file("u.sv"));
    params.position = {1, 13};  // on MS_TWO
    auto result = DefinitionProvider::getDefinition(params, f.sdb, ss.str());
    REQUIRE(result.holdsAlternative<lsp::Definition>());
    const auto& def = result.get<lsp::Definition>();
    REQUIRE(std::holds_alternative<lsp::Location>(def));
    const auto& loc = std::get<lsp::Location>(def);
    CHECK(std::string(loc.uri.path()) == f.file("m.sv"));
    CHECK(loc.range.start.line == 1u);
}
