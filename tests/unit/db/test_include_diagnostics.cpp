// Include errors as diagnostics (plan.md §6.35 P2): under a project config
// an `include the preprocessor couldn't follow is an 'include' diagnostic
// on the file that holds the directive, over the directive. Error for not
// found / a cycle / the depth limit / unreadable, Warning for a malformed
// directive (I1); nothing for a file compiled outside a project (I2).
// The other preprocessor errors (P4) are 'preprocess' diagnostics, all
// Errors (an undefined macro too), under the same rule.

#include <catch2/catch_test_macros.hpp>
#include "db/project_refresher.h"
#include "db/compilation_controller.h"
#include "db/database.h"
#include "db/symbol_database.h"
#include "lsp/symbol_resolution.h"
#include "compiler/project_config.h"
#include "compiler/filelist_parser.h"
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

struct ID {
    Database              db{":memory:"};
    SymbolDatabase        sdb{db};
    std::ostringstream    log;
    CompilationController ctrl{sdb, &log};
    ProjectConfig         config;
    std::string           dir;
    const std::string     key = "/project/.svlsp.json";
    std::vector<std::string> included, refreshed;

    explicit ID(const std::string& name) : dir("/tmp/svlsp_test_include_diags/" + name)
    {
        db.initSchema();
        ctrl.setTypeChecker(checkTypeRefs);
        ctrl.setCalleeResolver(resolveCallees);
        fs::remove_all(dir);
        fs::create_directories(dir);
        config.includeDirs = {dir};
    }
    // Writes `rel` with an mtime well in the past (stat data trusted).
    std::string write(const std::string& rel, const std::string& text, int secondsAgo = 60)
    {
        const std::string p = dir + "/" + rel;
        fs::create_directories(fs::path(p).parent_path());
        std::ofstream(p) << text;
        fs::last_write_time(p, fs::file_time_type::clock::now() -
                                   std::chrono::seconds(secondsAgo));
        return p;
    }
    std::string file(const std::string& rel) { return dir + "/" + rel; }
    std::string read(const std::string& rel)
    {
        std::ifstream in(file(rel));
        std::ostringstream ss;
        ss << in.rdbuf();
        return ss.str();
    }
    // compile() of `rel` from disk, under the config unless `project` is false.
    std::vector<svfront::ParseError> compile(const std::string& rel, bool project = true)
    {
        return ctrl.compile(file(rel), read(rel), project ? &config : nullptr, &included, false,
                            &refreshed);
    }
    // The stored `source` rows of `rel`.
    std::vector<DiagnosticRow> rows(const std::string& rel, const std::string& source = "include")
    {
        std::vector<DiagnosticRow> out;
        for (auto& d : sdb.diagnosticsForFile(file(rel)))
            if (d.source == source) out.push_back(d);
        return out;
    }
    static std::vector<svfront::ParseError> includeErrors(const std::vector<svfront::ParseError>& errs)
    {
        std::vector<svfront::ParseError> out;
        for (const auto& e : errs)
            if (e.message.rfind("`include: ", 0) == 0) out.push_back(e);
        return out;
    }
    bool listed(const std::vector<std::string>& v, const std::string& rel)
    {
        return std::find(v.begin(), v.end(), file(rel)) != v.end();
    }
    ProjectRefresher::Result refresh()
    {
        config.files = {file("p.sv")};
        return ProjectRefresher::refresh(key, config, ctrl, sdb);
    }
};

int len(const std::string& s) { return static_cast<int>(s.size()); }

} // namespace

TEST_CASE("include diagnostics: a missing include is an Error over its directive",
          "[db][include-diags]")
{
    ID f("missing");
    const std::string dir = "`include \"id_missing.svh\"";
    f.write("p.sv", "package id_p;\n  " + dir + "  // why\nendpackage\n");
    const auto errs = ID::includeErrors(f.compile("p.sv"));
    REQUIRE(errs.size() == 1);
    CHECK(errs[0].message == "`include: cannot find \"id_missing.svh\"");
    CHECK(errs[0].severity == 1);
    CHECK(errs[0].line == 2);
    CHECK(errs[0].column == 2);
    CHECK(errs[0].endColumn == 2 + len(dir));
    CHECK(errs[0].file.empty());

    const auto rows = f.rows("p.sv");
    REQUIRE(rows.size() == 1);
    CHECK(rows[0].line == 2);
    CHECK(rows[0].col == 2);
    CHECK(rows[0].endCol == 2 + len(dir));
    CHECK(rows[0].severity == 1);
}

TEST_CASE("include diagnostics: none for a file compiled outside a project",
          "[db][include-diags]")
{
    ID f("no-project");
    f.write("p.sv", "package id_np;\n`include \"id_missing.svh\"\nendpackage\n");
    CHECK(ID::includeErrors(f.compile("p.sv", false)).empty());
    CHECK(f.rows("p.sv").empty());
}

// A Warning until §6.36 supported `include `MACRO (I1); an Error since.
TEST_CASE("include diagnostics: a malformed directive is an Error", "[db][include-diags]")
{
    ID f("malformed");
    f.write("p.sv", "package id_mf;\n`include id_bare.svh\nendpackage\n");
    const auto errs = ID::includeErrors(f.compile("p.sv"));
    REQUIRE(errs.size() == 1);
    CHECK(errs[0].message == "`include: missing or malformed filename");
    CHECK(errs[0].severity == 1);
    CHECK(errs[0].endColumn == len("`include id_bare.svh"));
}

TEST_CASE("include diagnostics: a missing include inside an included file is on that file",
          "[db][include-diags]")
{
    ID f("nested");
    f.write("inner.svh", "class id_inner_c; endclass\n`include \"id_deeper.svh\"\n");
    f.write("p.sv", "package id_ns;\n`include \"inner.svh\"\nendpackage\n");
    const auto errs = f.compile("p.sv");
    CHECK(ID::includeErrors(errs).empty()); // not the primary's
    // Only the note at the directive (plan.md §6.40 D5).
    REQUIRE(f.rows("p.sv").size() == 1);
    CHECK(f.rows("p.sv")[0].severity == 3);
    const auto rows = f.rows("inner.svh");
    REQUIRE(rows.size() == 1);
    CHECK(rows[0].message == "`include: cannot find \"id_deeper.svh\"");
    CHECK(rows[0].line == 2);
    CHECK(rows[0].col == 0);
    CHECK(rows[0].endCol == len("`include \"id_deeper.svh\""));
    // The server republishes the files a compile reports.
    CHECK(f.listed(f.included, "inner.svh"));
}

TEST_CASE("include diagnostics: a file holding nothing but a failing include is reported",
          "[db][include-diags]")
{
    ID f("wrapper");
    f.write("wrap.svh", "`include \"id_target.svh\"\n");
    f.write("p.sv", "package id_wr;\n`include \"wrap.svh\"\nendpackage\n");
    f.compile("p.sv");
    REQUIRE(f.rows("wrap.svh").size() == 1);
    CHECK(f.listed(f.included, "wrap.svh"));

    // Once the target exists, the row goes and the file is reported again,
    // so the client clears it.
    f.write("id_target.svh", "class id_target_c; endclass\n", 30);
    f.compile("p.sv");
    CHECK(f.rows("wrap.svh").empty());
    CHECK((f.listed(f.included, "wrap.svh") || f.listed(f.refreshed, "wrap.svh")));
}

TEST_CASE("include diagnostics: a cycle and the depth limit are Errors on the right file",
          "[db][include-diags]")
{
    SECTION("cycle")
    {
        ID f("cycle");
        f.write("a.svh", "class id_a; endclass\n`include \"b.svh\"\n");
        f.write("b.svh", "class id_b; endclass\n`include \"a.svh\"\n");
        f.write("p.sv", "package id_cy;\n`include \"a.svh\"\nendpackage\n");
        f.compile("p.sv");
        const auto rows = f.rows("b.svh");
        REQUIRE(rows.size() == 1);
        CHECK(rows[0].message.find("cycle detected") != std::string::npos);
        CHECK(rows[0].severity == 1);
        CHECK(f.rows("a.svh").empty());
    }
    SECTION("depth")
    {
        ID f("depth");
        for (int k = 0; k < 20; ++k)
            f.write("d" + std::to_string(k) + ".svh",
                    "`include \"d" + std::to_string(k + 1) + ".svh\"\n");
        f.write("p.sv", "package id_dp;\n`include \"d0.svh\"\nendpackage\n");
        f.compile("p.sv");
        const auto rows = f.rows("d16.svh");
        REQUIRE(rows.size() == 1);
        CHECK(rows[0].message == "`include: depth limit exceeded (cycle?)");
        CHECK(rows[0].severity == 1);
    }
}

TEST_CASE("include diagnostics: a cache hit still reports them, with their range",
          "[db][include-diags]")
{
    ID f("cache-hit");
    f.write("p.sv", "package id_ch;\n`include \"id_missing.svh\"\nendpackage\n");
    const auto first = ID::includeErrors(f.compile("p.sv"));
    REQUIRE(first.size() == 1);
    f.log.str("");
    const auto second = ID::includeErrors(f.compile("p.sv"));
    REQUIRE(f.log.str().find("(cached)") != std::string::npos);
    REQUIRE(second.size() == 1);
    CHECK(second[0].line == first[0].line);
    CHECK(second[0].column == first[0].column);
    CHECK(second[0].endColumn == first[0].endColumn);
    CHECK(second[0].severity == 1);
}

// The §6.34 S2 case that motivated §6.35: an include of a file that isn't
// there shows the error; the file appearing (a refresh) clears it, and
// removing it again brings it back.
TEST_CASE("include diagnostics: a refresh clears them when the file appears and restores them",
          "[db][include-diags][refresh]")
{
    ID f("refresh");
    f.write("p.sv", "package id_rf;\n`include \"id_comes.svh\"\nendpackage\n");
    f.refresh();
    REQUIRE(f.rows("p.sv").size() == 1);

    f.write("id_comes.svh", "class id_comes_c; endclass\n", 30);
    auto r = f.refresh();
    CHECK(f.rows("p.sv").empty());
    CHECK(!f.sdb.findSymbolsByName("id_comes_c").empty());
    CHECK(std::find(r.changedDiagnostics.begin(), r.changedDiagnostics.end(), f.file("p.sv")) !=
          r.changedDiagnostics.end());

    fs::remove(f.file("id_comes.svh"));
    r = f.refresh();
    REQUIRE(f.rows("p.sv").size() == 1);
    CHECK(f.rows("p.sv")[0].message == "`include: cannot find \"id_comes.svh\"");
    CHECK(std::find(r.changedDiagnostics.begin(), r.changedDiagnostics.end(), f.file("p.sv")) !=
          r.changedDiagnostics.end());
}

// ---------------------------------------------------------------------------
// The other preprocessor errors (plan.md §6.35 P4): source 'preprocess'.
// ---------------------------------------------------------------------------

TEST_CASE("preprocess diagnostics: an undefined macro is an Error over its line",
          "[db][include-diags][preprocess-diags]")
{
    ID f("pp-undefined");
    const std::string line = "  int x = `ID_NOPE;";
    f.write("p.sv", "module id_pu;\n" + line + "  // c\nendmodule\n");
    const auto errs = f.compile("p.sv");
    const auto rows = f.rows("p.sv", "preprocess");
    REQUIRE(rows.size() == 1);
    CHECK(rows[0].message == "undefined macro `ID_NOPE`");
    CHECK(rows[0].severity == 1);
    CHECK(rows[0].line == 2);
    CHECK(rows[0].col == 2);
    CHECK(rows[0].endCol == len(line));
    CHECK(std::any_of(errs.begin(), errs.end(), [](const svfront::ParseError& e) {
        return e.message == "undefined macro `ID_NOPE`" && e.severity == 1;
    }));

    // Defining it (as the config would) clears it.
    f.config.defines["ID_NOPE"] = "1";
    f.compile("p.sv");
    CHECK(f.rows("p.sv", "preprocess").empty());
}

TEST_CASE("preprocess diagnostics: an unknown `begin_keywords version is an Error on its line",
          "[db][include-diags][preprocess-diags][begin-keywords]")
{
    // LRM 22.14 lists the versions; the region then keeps the default
    // keywords (plan.md §6.77 S4).
    ID f("pp-begin-keywords");
    f.write("p.sv", "module id_bk0; endmodule\n"
                    "`begin_keywords \"1800-1999\"\n"
                    "module id_bk; logic l; endmodule\n"
                    "`end_keywords\n");
    f.compile("p.sv");
    const auto rows = f.rows("p.sv", "preprocess");
    REQUIRE(rows.size() == 1);
    CHECK(rows[0].message.find("unknown version \"1800-1999\"") != std::string::npos);
    CHECK(rows[0].severity == 1);
    CHECK(rows[0].line == 2);
    CHECK(f.rows("p.sv", "compile").empty());
}

TEST_CASE("preprocess diagnostics: `end_keywords without `begin_keywords is an Error",
          "[db][include-diags][preprocess-diags][begin-keywords]")
{
    ID f("pp-end-keywords");
    f.write("p.sv", "module id_ek; endmodule\n`end_keywords\n");
    f.compile("p.sv");
    const auto rows = f.rows("p.sv", "preprocess");
    REQUIRE(rows.size() == 1);
    CHECK(rows[0].message == "`end_keywords without `begin_keywords");
    CHECK(rows[0].line == 2);
}

TEST_CASE("preprocess diagnostics: none outside a project",
          "[db][include-diags][preprocess-diags]")
{
    ID f("pp-no-project");
    f.write("p.sv", "module id_pn;\n  int x = `ID_NOPE;\n`endif\nendmodule\n");
    f.compile("p.sv", false);
    CHECK(f.rows("p.sv", "preprocess").empty());
}

TEST_CASE("preprocess diagnostics: unbalanced conditionals and argument errors are Errors",
          "[db][include-diags][preprocess-diags]")
{
    ID f("pp-errors");
    f.write("p.sv",
            "`define ID_F(A, B) A + B\n"
            "module id_pe;\n"
            "  int x = `ID_F(1);\n"
            "`endif\n"
            "endmodule\n"
            "`ifdef ID_OPEN\n");
    f.compile("p.sv");
    auto rows = f.rows("p.sv", "preprocess");
    std::sort(rows.begin(), rows.end(),
              [](const DiagnosticRow& a, const DiagnosticRow& b) { return a.line < b.line; });
    REQUIRE(rows.size() == 3);
    CHECK(rows[0].line == 3);
    CHECK(rows[0].message == "macro `ID_F`: missing required argument `B`");
    CHECK(rows[0].severity == 1);
    CHECK(rows[1].line == 4);
    CHECK(rows[1].message == "`endif without `ifdef");
    CHECK(rows[1].col == 0);
    CHECK(rows[1].endCol == len("`endif"));
    CHECK(rows[1].severity == 1);
    CHECK(rows[2].line == 6);
    CHECK(rows[2].message == "unterminated `ifdef/`ifndef block");
    CHECK(rows[2].severity == 1);
    CHECK(f.rows("p.sv").empty()); // none of them is an include error
}

TEST_CASE("preprocess diagnostics: an error in an included file is on that file",
          "[db][include-diags][preprocess-diags]")
{
    ID f("pp-nested");
    f.write("inner.svh", "class id_pp_c;\n  int y = `ID_INNER_NOPE;\nendclass\n");
    f.write("p.sv", "package id_ppn;\n`include \"inner.svh\"\nendpackage\n");
    f.compile("p.sv");
    CHECK(f.rows("p.sv", "preprocess").empty());
    REQUIRE(f.rows("p.sv").size() == 1); // the note at the directive (D5)
    const auto rows = f.rows("inner.svh", "preprocess");
    REQUIRE(rows.size() == 1);
    CHECK(rows[0].line == 2);
    CHECK(rows[0].severity == 1);
    CHECK(f.listed(f.included, "inner.svh"));

    f.write("inner.svh", "class id_pp_c;\n  int y = 3;\nendclass\n", 30);
    f.compile("p.sv");
    CHECK(f.rows("inner.svh", "preprocess").empty());
    CHECK(f.rows("p.sv").empty());
}

TEST_CASE("preprocess diagnostics: a define-body conditional error is at the macro's use",
          "[db][include-diags][preprocess-diags]")
{
    ID f("pp-body");
    f.write("p.sv", "`define ID_B a `endif\nmodule id_pb;\n  wire `ID_B;\nendmodule\n");
    f.compile("p.sv");
    const auto rows = f.rows("p.sv", "preprocess");
    REQUIRE(rows.size() == 1);
    CHECK(rows[0].message == "`endif without `ifdef in the body of macro `ID_B`");
    CHECK(rows[0].line == 3);
    CHECK(rows[0].severity == 1);
}

// ---------------------------------------------------------------------------
// `include through a macro (plan.md §6.36) and the compile cache (§6.34 S1).
// ---------------------------------------------------------------------------

TEST_CASE("include macro: a config define picks the header; changing it recompiles",
          "[db][include-diags][include-macro]")
{
    ID f("macro-config");
    f.write("im_a.svh", "class im_a_c; endclass\n");
    f.write("im_b.svh", "class im_b_c; endclass\n");
    f.write("p.sv", "package im_p;\n`include `IM_HDR\nendpackage\n");
    f.config.defines["IM_HDR"] = "\"im_a.svh\"";
    CHECK(ID::includeErrors(f.compile("p.sv")).empty());
    CHECK(!f.sdb.findSymbolsByName("im_a_c").empty());

    f.log.str("");
    f.compile("p.sv");
    CHECK(f.log.str().find("(cached)") != std::string::npos);

    f.config.defines["IM_HDR"] = "\"im_b.svh\"";
    f.log.str("");
    f.compile("p.sv");
    CHECK(f.log.str().find("(cached)") == std::string::npos);
    CHECK(!f.sdb.findSymbolsByName("im_b_c").empty());
    CHECK(f.sdb.findSymbolsByName("im_a_c").empty());
}

TEST_CASE("include macro: a define in an included header that changes recompiles the unit",
          "[db][include-diags][include-macro]")
{
    ID f("macro-header");
    f.write("im_a.svh", "class im_ha_c; endclass\n");
    f.write("im_b.svh", "class im_hb_c; endclass\n");
    f.write("defs.svh", "`define IM_H \"im_a.svh\"\n");
    f.write("p.sv", "package im_hp;\n`include \"defs.svh\"\n`include `IM_H\nendpackage\n");
    f.config.files = {f.file("p.sv")};
    ProjectRefresher::refresh(f.key, f.config, f.ctrl, f.sdb);
    CHECK(!f.sdb.findSymbolsByName("im_ha_c").empty());

    f.write("defs.svh", "`define IM_H \"im_b.svh\"\n", 30);
    ProjectRefresher::refresh(f.key, f.config, f.ctrl, f.sdb);
    CHECK(!f.sdb.findSymbolsByName("im_hb_c").empty());
    CHECK(f.sdb.findSymbolsByName("im_ha_c").empty());
}

TEST_CASE("include macro: an undefined macro is an Error diagnostic",
          "[db][include-diags][include-macro]")
{
    ID f("macro-undefined");
    f.write("p.sv", "package im_up;\n`include `IM_UNDEFINED\nendpackage\n");
    f.compile("p.sv");
    const auto rows = f.rows("p.sv");
    REQUIRE(rows.size() == 1);
    CHECK(rows[0].message == "`include: macro `IM_UNDEFINED is not defined");
    CHECK(rows[0].severity == 1);
    CHECK(rows[0].col == 9);
    CHECK(rows[0].endCol == len("`include `IM_UNDEFINED"));
}

// ---------------------------------------------------------------------------
// A note at the directive (plan.md §6.40 D5): an included file with include
// or preprocessor errors is named on the `include in the compiled file that
// reads it -- the outermost one when it is nested -- since an editor shows a
// file's own diagnostics only while it is open.
// ---------------------------------------------------------------------------

TEST_CASE("include note: a nested missing include is named at the outer directive",
          "[db][include-diags][include-note]")
{
    ID f("note-nested");
    f.write("deep.svh", "class id_deep_c; endclass\n`include \"id_gone.svh\"\n");
    f.write("common.svh", "`include \"deep.svh\"\n");
    const std::string dir = "`include \"common.svh\"";
    f.write("p.sv", "package id_nn;\n  " + dir + "\nendpackage\n");
    const auto errs = f.compile("p.sv");

    const auto rows = f.rows("p.sv");
    REQUIRE(rows.size() == 1);
    CHECK(rows[0].severity == 3);
    CHECK(rows[0].line == 2);
    CHECK(rows[0].col == 2);
    CHECK(rows[0].endCol == 2 + len(dir));
    CHECK(rows[0].message ==
          "this `include reads a file with an error: deep.svh:2: "
          "`include: cannot find \"id_gone.svh\"");
    // Returned with the primary's diagnostics, for publishing.
    CHECK(std::any_of(errs.begin(), errs.end(), [](const svfront::ParseError& e) {
        return e.severity == 3 && e.line == 2 && e.file.empty();
    }));
    // The error itself stays on the file it is in.
    CHECK(f.rows("deep.svh").size() == 1);
    CHECK(f.rows("common.svh").empty());

    // Fixed: the note goes.
    f.write("id_gone.svh", "class id_gone_c; endclass\n", 30);
    f.compile("p.sv");
    CHECK(f.rows("p.sv").empty());
}

TEST_CASE("include note: several errors are counted, the first two named",
          "[db][include-diags][include-note]")
{
    ID f("note-count");
    f.write("inner.svh",
            "class id_nc_c;\n"
            "  int a = `ID_NC_NOPE1;\n"
            "`include \"id_nc_gone.svh\"\n"
            "  int b = `ID_NC_NOPE2;\n"
            "endclass\n");
    f.write("p.sv", "package id_nc;\n`include \"inner.svh\"\nendpackage\n");
    f.compile("p.sv");
    const auto rows = f.rows("p.sv");
    REQUIRE(rows.size() == 1);
    // Include errors first: they are the likely cause of the rest.
    CHECK(rows[0].message ==
          "this `include reads files with 3 errors: inner.svh:3: `include: cannot find "
          "\"id_nc_gone.svh\"; inner.svh:2: " + f.rows("inner.svh", "preprocess")[0].message +
          "; and 1 more");
}

TEST_CASE("include note: one note per directive, none outside a project",
          "[db][include-diags][include-note]")
{
    ID f("note-two");
    f.write("a.svh", "`include \"id_a_gone.svh\"\n");
    f.write("b.svh", "`include \"id_b_gone.svh\"\n");
    f.write("ok.svh", "class id_ok_c; endclass\n");
    f.write("p.sv",
            "package id_nt;\n`include \"a.svh\"\n`include \"ok.svh\"\n`include \"b.svh\"\nendpackage\n");
    f.compile("p.sv");
    auto rows = f.rows("p.sv");
    std::sort(rows.begin(), rows.end(),
              [](const DiagnosticRow& a, const DiagnosticRow& b) { return a.line < b.line; });
    REQUIRE(rows.size() == 2);
    CHECK(rows[0].line == 2);
    CHECK(rows[0].message.find("a.svh:1:") != std::string::npos);
    CHECK(rows[1].line == 4);
    CHECK(rows[1].message.find("b.svh:1:") != std::string::npos);

    ID g("note-no-project");
    g.write("a.svh", "`include \"id_a_gone.svh\"\n");
    g.write("p.sv", "package id_nt2;\n`include \"a.svh\"\nendpackage\n");
    g.compile("p.sv", false);
    CHECK(g.rows("p.sv").empty());
}

// A project from a real filelist: `+incdir+a` (relative to the .f) and
// `include "b/c.sv"` read a/b/c.sv. No include diagnostic; c.sv's symbols
// are stored as c.sv's own, and the stored directive names what it resolved to.
TEST_CASE("include diagnostics: +incdir+a in a filelist and `include \"b/c.sv\" read a/b/c.sv",
          "[db][include-diags]")
{
    ID f("incdir-subdir");
    f.write("a/b/c.sv", "class id_sub_c; endclass\n");
    f.write("a/c.sv", "class id_sub_decoy; endclass\n"); // not it: no b/
    f.write("tb/p.sv", "package id_sub;\n`include \"b/c.sv\"\nendpackage\n");
    f.write(".svlsp.f", "+incdir+a\ntb/p.sv\n");
    f.config = FilelistParser::parse(f.file(".svlsp.f"), f.dir);
    REQUIRE(f.config.includeDirs == std::vector<std::string>{f.file("a")});

    CHECK(ID::includeErrors(f.compile("tb/p.sv")).empty());
    CHECK(f.rows("tb/p.sv").empty());

    const auto rows = f.sdb.findSymbolsByName("id_sub_c");
    REQUIRE(rows.size() == 1);
    CHECK(rows[0].filePath == f.file("a/b/c.sv"));
    CHECK(f.sdb.findSymbolsByName("id_sub_decoy").empty());

    const auto dirs = f.sdb.includeDirectivesOf(f.file("tb/p.sv"));
    REQUIRE(dirs.size() == 1);
    CHECK(dirs[0].name == "b/c.sv");
    CHECK(dirs[0].resolved == f.file("a/b/c.sv"));
}

TEST_CASE("include diagnostics: +incdir+a and `include \"b/c.sv\" with no a/b/c.sv is an Error naming b/c.sv",
          "[db][include-diags]")
{
    ID f("incdir-subdir-missing");
    f.write("a/c.sv", "class id_subm_decoy; endclass\n");
    f.write("tb/p.sv", "package id_subm;\n`include \"b/c.sv\"\nendpackage\n");
    f.write(".svlsp.f", "+incdir+a\ntb/p.sv\n");
    f.config = FilelistParser::parse(f.file(".svlsp.f"), f.dir);

    const auto errs = ID::includeErrors(f.compile("tb/p.sv"));
    REQUIRE(errs.size() == 1);
    CHECK(errs[0].message == "`include: cannot find \"b/c.sv\"");
    CHECK(errs[0].line == 2);
    CHECK(f.sdb.findSymbolsByName("id_subm_decoy").empty());
}
