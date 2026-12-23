#include <catch2/catch_test_macros.hpp>
#include "lsp/hover.h"
#include "lsp/definition.h"
#include "db/database.h"
#include "db/symbol_database.h"
#include "compiler/parse_record.h"
#include "db/compilation_controller.h"
#include "lsp/library_db_builder.h"
#include "lsp/signature_help.h"
#include <filesystem>
#include <fstream>
#include <sstream>

namespace {

struct Fixture {
    Database       db{":memory:"};
    SymbolDatabase sdb{db};

    Fixture() { db.initSchema(); }
};

lsp::HoverParams makeParams(std::string_view path, unsigned line, unsigned col) {
    lsp::HoverParams p;
    p.textDocument.uri   = lsp::DocumentUri::fromPath(path);
    p.position.line      = line;
    p.position.character = col;
    return p;
}

} // namespace

TEST_CASE("HoverProvider: null when cursor is not on an identifier", "[hover]")
{
    Fixture f;
    // Space at position 0 in "  module"
    const std::string text = "  module top;";
    auto result = HoverProvider::getHover(makeParams("/t.sv", 0, 0), f.sdb, text);
    REQUIRE(result.isNull());
}

TEST_CASE("HoverProvider: null when identifier not in DB", "[hover]")
{
    Fixture f;
    const std::string text = "module adder;";
    // "adder" is at pos 7 but not in DB
    auto result = HoverProvider::getHover(makeParams("/t.sv", 0, 7), f.sdb, text);
    REQUIRE(result.isNull());
}

TEST_CASE("HoverProvider: returns markdown hover for a module", "[hover]")
{
    Fixture f;
    int64_t fid = f.sdb.upsertFile("/adder.sv", "h");
    f.sdb.replaceSymbols(fid, {
        {ParseRecordKind::Module, "adder", 4, 7, "", "", 12, ""},
    });

    // "module adder #(" — cursor on "adder" at character 7
    const std::string text = "// line0\n// line1\n\nmodule adder #(";
    auto result = HoverProvider::getHover(makeParams("/adder.sv", 3, 7), f.sdb, text);
    REQUIRE_FALSE(result.isNull());

    // Contents should be MarkupContent
    REQUIRE(std::holds_alternative<lsp::MarkupContent>(result->contents));
    const auto& mc = std::get<lsp::MarkupContent>(result->contents);
    CHECK(std::string(mc.value).find("adder") != std::string::npos);
    CHECK(std::string(mc.value).find("Module") != std::string::npos);
}

TEST_CASE("HoverProvider: hover includes scope for nested symbols", "[hover]")
{
    Fixture f;
    int64_t fid = f.sdb.upsertFile("/t.sv", "h");
    f.sdb.replaceSymbols(fid, {
        {ParseRecordKind::Signal, "clk", 5, 4, "top", "", 0, "top"},
    });

    const std::string text = "// 0\n// 1\n// 2\n// 3\n    clk;";
    // line 4 (0-based), character 4
    auto result = HoverProvider::getHover(makeParams("/t.sv", 4, 4), f.sdb, text);
    REQUIRE_FALSE(result.isNull());

    const auto& mc = std::get<lsp::MarkupContent>(result->contents);
    const std::string val{mc.value};
    CHECK(val.find("clk")    != std::string::npos);
    CHECK(val.find("Signal") != std::string::npos);
    CHECK(val.find("top")    != std::string::npos);
}

TEST_CASE("HoverProvider: hover includes detail for function return type", "[hover]")
{
    Fixture f;
    int64_t fid = f.sdb.upsertFile("/t.sv", "h");
    f.sdb.replaceSymbols(fid, {
        {ParseRecordKind::Function, "calc", 2, 9, "top", "logic", 8, "top"},
    });

    // line 1 (0-based): "  function calc"
    const std::string text = "module top;\n  function calc";
    auto result = HoverProvider::getHover(makeParams("/t.sv", 1, 11), f.sdb, text);
    REQUIRE_FALSE(result.isNull());

    const std::string val{std::get<lsp::MarkupContent>(result->contents).value};
    CHECK(val.find("logic")    != std::string::npos);
    CHECK(val.find("Function") != std::string::npos);
}

TEST_CASE("HoverProvider: prefers a declaration-like kind over an alphabetically-earlier data-like one", "[hover]")
{
    Fixture f;
    // "/a_signal.sv" sorts before "/z_class.sv" — without the kind-preference
    // tiebreak in pickBestSymbol(), the plain ORDER BY path, line in
    // findSymbolsByName would pick the Signal here.
    f.sdb.replaceSymbols(f.sdb.upsertFile("/a_signal.sv", "h"),
        {{ParseRecordKind::Signal, "Widget", 3, 2, "", "", 0, ""}});
    f.sdb.replaceSymbols(f.sdb.upsertFile("/z_class.sv",  "h"),
        {{ParseRecordKind::Class, "Widget", 5, 6, "", "", 20, ""}});

    // Requested from neither candidate file.
    const std::string text = "Widget obj;";
    auto result = HoverProvider::getHover(makeParams("/user.sv", 0, 0), f.sdb, text);
    REQUIRE_FALSE(result.isNull());

    const std::string val{std::get<lsp::MarkupContent>(result->contents).value};
    CHECK(val.find("Class")  != std::string::npos);
    CHECK(val.find("Signal") == std::string::npos);
}

TEST_CASE("HoverProvider: a pkg::-qualified name shows the named package's symbol, not a "
          "same-named decoy",
          "[hover][scoped]")
{
    // Two packages in /pkgs.sv each declare a class `Item`; a name-only
    // lookup picks pkg_a's (earlier line). `pkg_b::Item` must show pkg_b's.
    Fixture f;
    int64_t pk = f.sdb.upsertFile("/pkgs.sv", "h");
    f.sdb.replaceSymbols(pk, {
        {ParseRecordKind::Package, "pkg_a", 1, 8, "", "", 3, ""},
        {ParseRecordKind::Class,   "Item",  2, 8, "pkg_a", "", 2, "pkg_a"},
        {ParseRecordKind::Package, "pkg_b", 4, 8, "", "", 6, ""},
        {ParseRecordKind::Class,   "Item",  5, 8, "pkg_b", "", 5, "pkg_b"},
    });
    int64_t top = f.sdb.upsertFile("/top.sv", "h");
    f.sdb.replaceSymbols(top, {
        {ParseRecordKind::Module, "top", 1, 7, "", "", 3, ""},
    });

    const std::string text = "module top;\n  pkg_b::Item x;\nendmodule\n";
    auto result = HoverProvider::getHover(makeParams("/top.sv", 1, 10), f.sdb, text);
    REQUIRE_FALSE(result.isNull());
    const std::string val{std::get<lsp::MarkupContent>(result->contents).value};
    CHECK(val.find("pkg_b") != std::string::npos);
    CHECK(val.find("pkg_a") == std::string::npos);
    CHECK(result->range->start.line == 4);
}

TEST_CASE("HoverProvider: null for a cursor inside a comment or string literal",
          "[hover][scoped]")
{
    // A name mentioned in `// put` or "put" is not a use of anything
    // (handoff open-work item 1: this used to hover an unrelated `put`).
    Fixture f;
    int64_t fid = f.sdb.upsertFile("/c.sv", "h");
    f.sdb.replaceSymbols(fid, {
        {ParseRecordKind::Function, "put", 1, 16, "", "", 2, ""},
    });

    const std::string text =
        "function void put();\n"
        "endfunction // put\n"
        "/* put */ string s = \"put\";\n";
    CHECK(HoverProvider::getHover(makeParams("/c.sv", 1, 16), f.sdb, text).isNull());
    CHECK(HoverProvider::getHover(makeParams("/c.sv", 2, 4), f.sdb, text).isNull());
    CHECK(HoverProvider::getHover(makeParams("/c.sv", 2, 23), f.sdb, text).isNull());
    // ...while the real declaration still hovers.
    CHECK_FALSE(HoverProvider::getHover(makeParams("/c.sv", 0, 15), f.sdb, text).isNull());
}

// ---------------------------------------------------------------------------
// Macros (plan.md §6.29 follow-up): hover on a `NAME use or a `define name
// ---------------------------------------------------------------------------

TEST_CASE("HoverProvider: a function-like macro shows its signature and body",
          "[hover][macro][phase6.29]")
{
    Fixture f;
    f.sdb.replaceMacros(f.sdb.upsertFile("/m.svh", "h"),
                        {svfront::MacroRecord{"LOG", "$display(ID, MSG)", 3, 8, "", true, {"ID", "MSG"},
                                     {std::nullopt, std::string("\"\"")}}});
    const std::string text = "initial `LOG(\"a\", \"b\");";
    auto result = HoverProvider::getHover(makeParams("/t.sv", 0, 10), f.sdb, text);
    REQUIRE_FALSE(result.isNull());
    const auto& mc = std::get<lsp::MarkupContent>(result.value().contents);
    const std::string v{mc.value};
    CHECK(v.find("**Macro**") != std::string::npos);
    CHECK(v.find("`LOG(ID, MSG = \"\")") != std::string::npos);
    CHECK(v.find("$display(ID, MSG)") != std::string::npos);
    CHECK(v.find("/m.svh:3") != std::string::npos);
    // The range is the name under the cursor, not the definition.
    REQUIRE(result.value().range.has_value());
    CHECK(result.value().range->start.line == 0);
    CHECK(result.value().range->start.character == 9);
    CHECK(result.value().range->end.character == 12);
}

TEST_CASE("HoverProvider: an object-like macro shows its value, a long body is cut",
          "[hover][macro][phase6.29]")
{
    Fixture f;
    f.sdb.replaceMacros(f.sdb.upsertFile("/m.svh", "h"),
                        {svfront::MacroRecord{"W", "8", 1, 8, "", false, {}, {}},
                         svfront::MacroRecord{"BIG", std::string(2000, 'x'), 2, 8, "", false, {}, {}}});
    auto w = HoverProvider::getHover(makeParams("/t.sv", 0, 8), f.sdb, "logic [`W-1:0] d;");
    REQUIRE_FALSE(w.isNull());
    const std::string wv{std::get<lsp::MarkupContent>(w.value().contents).value};
    CHECK(wv.find("`W") != std::string::npos);
    CHECK(wv.find("```systemverilog\n8\n```") != std::string::npos);

    auto big = HoverProvider::getHover(makeParams("/t.sv", 0, 2), f.sdb, "`BIG");
    REQUIRE_FALSE(big.isNull());
    const std::string bv{std::get<lsp::MarkupContent>(big.value().contents).value};
    CHECK(bv.size() < 1000);
    CHECK(bv.find("…") != std::string::npos);
}

TEST_CASE("HoverProvider: a macro and a same-named parameter each hover as themselves",
          "[hover][macro][phase6.29]")
{
    Fixture f;
    auto fid = f.sdb.upsertFile("/t.sv", "h");
    f.sdb.replaceSymbols(fid, {
        {ParseRecordKind::Module, "hm", 1, 7, "", "", 4, ""},
        {ParseRecordKind::Parameter, "WIDTH", 2, 13, "hm", "int", 0, "hm"},
    });
    f.sdb.replaceMacros(fid, {svfront::MacroRecord{"WIDTH", "16", 1, 8, "", false, {}, {}}});
    const std::string text =
        "module hm;\n"
        "  parameter WIDTH = 4;\n"
        "  logic [`WIDTH-1:0] a, b [WIDTH];\n"
        "endmodule\n";
    auto mac = HoverProvider::getHover(makeParams("/t.sv", 2, 10), f.sdb, text);
    REQUIRE_FALSE(mac.isNull());
    CHECK(std::string(std::get<lsp::MarkupContent>(mac.value().contents).value)
              .find("**Macro**") != std::string::npos);
    auto par = HoverProvider::getHover(makeParams("/t.sv", 2, 27), f.sdb, text);
    REQUIRE_FALSE(par.isNull());
    CHECK(std::string(std::get<lsp::MarkupContent>(par.value().contents).value)
              .find("**Parameter**") != std::string::npos);
}

TEST_CASE("HoverProvider: an unknown macro is null, never a same-named symbol",
          "[hover][macro][phase6.29]")
{
    Fixture f;
    auto fid = f.sdb.upsertFile("/t.sv", "h");
    f.sdb.replaceSymbols(fid, {{ParseRecordKind::Module, "NOPE", 1, 7, "", "", 2, ""}});
    CHECK(HoverProvider::getHover(makeParams("/t.sv", 0, 2), f.sdb, "`NOPE").isNull());
}

TEST_CASE("HoverProvider: a member reached through a function argument resolves, "
          "and an argument's detail has no separator byte",
          "[hover][port]")
{
    Fixture f;
    CompilationController ctrl{f.sdb};
    const std::string text =
        "class HvArg; int hv_fld; endclass\n"
        "function void hv_f(HvArg a, ref HvArg q[$], input int n = 8);\n"
        "  a.hv_fld = 1;\n"                         // line 2
        "endfunction\n";
    ctrl.compile("/hvarg.sv", text);

    auto hoverText = [&](unsigned line, unsigned col) {
        auto result = HoverProvider::getHover(makeParams("/hvarg.sv", line, col), f.sdb, text);
        REQUIRE_FALSE(result.isNull());
        return std::get<lsp::MarkupContent>(result->contents).value;
    };
    const std::string member = hoverText(2, 5);
    CHECK(member.find("`hv_fld`") != std::string::npos);
    CHECK(member.find("HvArg") != std::string::npos); // in *HvArg*

    const std::string q = hoverText(1, 38);
    CHECK(q.find("`ref HvArg[$]`") != std::string::npos);
    const std::string n = hoverText(1, 54);
    CHECK(n.find("`int = 8`") != std::string::npos);
    CHECK(n.find(PARAM_DEFAULT_VALUE_SEP) == std::string::npos);
}

TEST_CASE("HoverProvider: a block local's scope hides unnamed blocks, keeps named ones",
          "[hover][block]")
{
    Fixture f;
    CompilationController ctrl{f.sdb};
    const std::string text =
        "module hvb;\n"
        "  initial begin\n"
        "    int hvb_u;\n"              // line 2
        "  end\n"
        "  initial begin : hvb_blk\n"
        "    int hvb_n;\n"              // line 5
        "  end\n"
        "endmodule\n";
    ctrl.compile("/hvb.sv", text);
    auto hoverText = [&](unsigned line, unsigned col) {
        auto result = HoverProvider::getHover(makeParams("/hvb.sv", line, col), f.sdb, text);
        REQUIRE_FALSE(result.isNull());
        return std::get<lsp::MarkupContent>(result->contents).value;
    };
    const std::string u = hoverText(2, 9);
    CHECK(u.find("in *hvb*") != std::string::npos);
    CHECK(u.find('@') == std::string::npos);
    CHECK(hoverText(5, 9).find("in *hvb::hvb_blk*") != std::string::npos);
}

TEST_CASE("HoverProvider: a forward typedef with no class shows the forward declaration",
          "[hover][decl-before-use]")
{
    Fixture f;
    CompilationController ctrl{f.sdb};
    const std::string text =
        "package hg_p;\n"
        "  typedef class hg_ghost;\n"
        "  hg_ghost h;\n"
        "endpackage\n";
    ctrl.compile("/hg.sv", text);
    auto result = HoverProvider::getHover(makeParams("/hg.sv", 2, 4), f.sdb, text);
    REQUIRE_FALSE(result.isNull());
    const std::string val{std::get<lsp::MarkupContent>(result->contents).value};
    CHECK(val.rfind("**Typedef** `typedef class hg_ghost`", 0) == 0);
}

TEST_CASE("HoverProvider: vip.set_config_int shows the VIP's own full signature, not UVM's "
          "or a cut-short one", "[hover][port][library]")
{
    // plan.md §6.68: UVM's uvm_component::set_config_int and a VIP's
    // set_config_int both start with a string and differ after it. Called
    // through a VIP handle, hover, signature help and definition must use
    // the VIP's, with every argument; through a uvm_component handle,
    // UVM's. The VIP comes from a library DB, and in some sections is also
    // compiled into the project (open in the editor, or listed in both):
    // each port row was then there twice, and the port list stopped at the
    // first repeat -- one argument. UVM is compiled into the project, or
    // (as usual) a library DB of its own attached before the VIP's.
    namespace fs = std::filesystem;
    const std::string root = (fs::temp_directory_path() / "svlsp_test_hover_scfg").string();
    fs::remove_all(root);
    fs::create_directories(root + "/vip");
    fs::create_directories(root + "/uvm");
    const std::string uvm =
        "package uvm_pkg;\n"
        "  typedef logic signed [4095:0] uvm_bitstream_t;\n"
        "  virtual class uvm_component;\n"
        "    // Function -- NODOCS -- set_config_int\n"
        "    extern virtual function void set_config_int (string inst_name,  \n"
        "                                                 string field_name,\n"
        "                                                 uvm_bitstream_t value);\n"
        "  endclass\n"
        "  function void uvm_component::set_config_int(string inst_name,\n"
        "                                             string field_name,\n"
        "                                             uvm_bitstream_t value);\n"
        "  endfunction\n"
        "endpackage\n";
    const std::string vipSrc =
        "package vip_pkg;\n"
        "  class vip_env_cfg;\n"
        "    function void set_config_int(string field_name, int unsigned value,\n"
        "                                 bit verbose = 0);\n"
        "    endfunction\n"
        "  endclass\n"
        "endpackage\n";
    const std::string uvmLibPath = root + "/uvm/uvm_pkg.sv";
    const std::string vipPath    = root + "/vip/vip_pkg.sv";
    std::ofstream(uvmLibPath) << uvm;
    std::ofstream(root + "/uvm/uvm.f") << "uvm_pkg.sv\n";
    std::ofstream(vipPath) << vipSrc;
    std::ofstream(root + "/vip/vip.f") << "vip_pkg.sv\n";
    REQUIRE(LibraryDbBuilder::build(root + "/uvm/uvm.f", root + "/uvm/uvm.db").ok);
    REQUIRE(LibraryDbBuilder::build(root + "/vip/vip.f", root + "/vip/vip.db").ok);

    const std::string tb =
        "module tb;\n"
        "  import uvm_pkg::*;\n"
        "  vip_pkg::vip_env_cfg vip;\n"
        "  uvm_component comp;\n"
        "  initial begin\n"
        "    vip.set_config_int(\"x\", 1, 1);\n"      // line 5, name at col 8
        "    comp.set_config_int(\"*\", \"x\", 1);\n" // line 6, name at col 9
        "  end\n"
        "endmodule\n";

    Fixture f;
    CompilationController ctrl{f.sdb};
    // Where UVM's declarations are: the project's /uvm_pkg.sv, or the
    // UVM library DB's file.
    std::string uvmPath;
    auto setUp = [&](bool uvmInLibrary, bool vipInProject) {
        if (uvmInLibrary) {
            f.sdb.attachLibraryDbs({root + "/uvm/uvm.db", root + "/vip/vip.db"});
            uvmPath = uvmLibPath;
        } else {
            f.sdb.attachLibraryDbs({root + "/vip/vip.db"});
            ctrl.compile("/uvm_pkg.sv", uvm);
            uvmPath = "/uvm_pkg.sv";
        }
        if (vipInProject) ctrl.compile(vipPath, vipSrc);
        ctrl.compile("/tb.sv", tb);
    };

    auto hoverText = [&](unsigned line, unsigned col) {
        auto result = HoverProvider::getHover(makeParams("/tb.sv", line, col), f.sdb, tb);
        REQUIRE_FALSE(result.isNull());
        return std::get<lsp::MarkupContent>(result->contents).value;
    };
    const std::string vipSig =
        "void set_config_int(string field_name, int unsigned value, bit verbose = 0)";
    const std::string uvmSig =
        "void set_config_int(string inst_name, string field_name, uvm_bitstream_t value)";
    auto checkHover = [&] {
        const std::string v = hoverText(5, 8);
        INFO(v);
        CHECK(v.find(vipSig) != std::string::npos);
        CHECK(v.find("vip_pkg::vip_env_cfg") != std::string::npos);
        CHECK(v.find("uvm_bitstream_t") == std::string::npos);
        const std::string u = hoverText(6, 9);
        INFO(u);
        CHECK(u.find(uvmSig) != std::string::npos);
        CHECK(u.find("uvm_pkg::uvm_component") != std::string::npos);
        CHECK(u.find("verbose") == std::string::npos);
    };
    // Signature help inside the call's parentheses: three parameters, the
    // right function's.
    auto signatureAt = [&](unsigned line, unsigned col) {
        lsp::SignatureHelpParams p;
        p.textDocument.uri   = lsp::DocumentUri::fromPath("/tb.sv");
        p.position.line      = line;
        p.position.character = col;
        auto help = SignatureHelpProvider::getSignatureHelp(p, f.sdb, tb);
        REQUIRE_FALSE(help.isNull());
        REQUIRE(help->signatures.size() == 1);
        REQUIRE(help->signatures[0].parameters.has_value());
        CHECK(help->signatures[0].parameters->size() == 3);
        return help->signatures[0].label;
    };
    auto checkSignatureHelp = [&] {
        const std::string v = signatureAt(5, 23); // vip.set_config_int(|
        INFO(v);
        CHECK(v.find("verbose") != std::string::npos);
        CHECK(v.find("uvm_bitstream_t") == std::string::npos);
        const std::string u = signatureAt(6, 24); // comp.set_config_int(|
        INFO(u);
        CHECK(u.find("uvm_bitstream_t") != std::string::npos);
        CHECK(u.find("verbose") == std::string::npos);
    };
    // Go-to-definition: the VIP's method in vip_pkg.sv; UVM's extern
    // prototype in the class, as for any extern method (§6.30 step D).
    auto definitionAt = [&](unsigned line, unsigned col) {
        lsp::DefinitionParams p;
        p.textDocument.uri   = lsp::DocumentUri::fromPath("/tb.sv");
        p.position.line      = line;
        p.position.character = col;
        auto result = DefinitionProvider::getDefinition(p, f.sdb, tb);
        REQUIRE_FALSE(result.isNull());
        return std::get<lsp::Location>(result.get<lsp::Definition>());
    };
    auto checkDefinition = [&] {
        const auto v = definitionAt(5, 8);
        CHECK(std::string(v.uri.path()) == vipPath);
        CHECK(v.range.start.line == 2);
        CHECK(v.range.start.character == 18);
        const auto u = definitionAt(6, 9);
        CHECK(std::string(u.uri.path()) == uvmPath);
        CHECK(u.range.start.line == 4);
        CHECK(u.range.start.character == 33);
    };
    auto checkAll = [&] {
        checkHover();
        checkSignatureHelp();
        checkDefinition();
    };
    // With the VIP compiled into the project too: the project's copy wins,
    // and the library's is not a second row.
    auto checkOneVipRow = [&] {
        const auto rows = f.sdb.findSymbolsInScope("vip_pkg::vip_env_cfg", "set_config_int");
        REQUIRE(rows.size() == 1);
        CHECK(rows[0].filePath == vipPath);
    };

    SECTION("UVM in the project, the VIP only in its library DB")
    {
        setUp(false, false);
        checkAll();
    }
    SECTION("UVM in the project, the VIP in its library DB and opened in the project")
    {
        setUp(false, true);
        checkAll();
        checkOneVipRow();
    }
    SECTION("UVM and the VIP each in a library DB")
    {
        setUp(true, false);
        checkAll();
    }
    SECTION("UVM and the VIP each in a library DB, the VIP opened in the project")
    {
        setUp(true, true);
        checkAll();
        checkOneVipRow();
    }
}

TEST_CASE("HoverProvider: a function with non-ANSI argument declarations shows them all",
          "[hover][port]")
{
    // plan.md §6.68, also found: `input string name;` in the body.
    Fixture f;
    CompilationController ctrl{f.sdb};
    const std::string text =
        "class Hna;\n"
        "  function void set_config_int;\n"
        "    input string name;\n"
        "    input int a, b = 2;\n"
        "    output bit ok;\n"
        "    int local_v;\n"
        "  endfunction\n"
        "  function void use(); bit k; set_config_int(\"x\", 1, 2, k); endfunction\n" // line 7
        "endclass\n";
    ctrl.compile("/hna.sv", text);
    auto result = HoverProvider::getHover(makeParams("/hna.sv", 7, 34), f.sdb, text);
    REQUIRE_FALSE(result.isNull());
    const std::string h = std::get<lsp::MarkupContent>(result->contents).value;
    INFO(h);
    CHECK(h.find("set_config_int(string name, int a, int b = 2, output bit ok)") !=
          std::string::npos);

    lsp::SignatureHelpParams p;
    p.textDocument.uri   = lsp::DocumentUri::fromPath("/hna.sv");
    p.position.line      = 7;
    p.position.character = 49;
    auto help = SignatureHelpProvider::getSignatureHelp(p, f.sdb, text);
    REQUIRE_FALSE(help.isNull());
    REQUIRE(help->signatures.size() == 1);
    REQUIRE(help->signatures[0].parameters.has_value());
    CHECK(help->signatures[0].parameters->size() == 4);
}

TEST_CASE("Hover: a prototype without a return type shows as logic, marked implicit (plan.md §6.78 S4)",
          "[hover][return_type][prototype][!shouldfail]")
{
    // D3 (2026-12-22): like a function with a body (§13.4), a prototype
    // without a type is taken as implicit `logic` (with a Warning).
    // [!shouldfail]: known gap; drop the tag when it passes.
    Fixture f;
    CompilationController ctrl{f.sdb};
    // `extern`, not `pure virtual`: today `pure virtual function f(...);`
    // misparses as the start of a function with a body, which already
    // hovers as implicit logic -- the right answer for the wrong reason.
    const std::string text = "class pt_k;\n"
                             "  extern function pt_f1(int x);\n"
                             "  function void use_it(); pt_f1(1); endfunction\n"
                             "endclass\n";
    ctrl.compile("/pt.sv", text);
    auto r = HoverProvider::getHover(makeParams("/pt.sv", 2, 28), f.sdb, text);
    REQUIRE_FALSE(r.isNull());
    const std::string hover = std::get<lsp::MarkupContent>(r->contents).value;
    INFO(hover);
    CHECK(hover.rfind("**Function** `logic pt_f1(int x)` (implicit return type", 0) == 0);
}

TEST_CASE("Hover: on a name only an escape can spell (plan.md §6.77 S2)", "[hover][escaped]")
{
    // `\\a+b` runs to white space (LRM 5.6.1): hovering on its `+` or `b`
    // is hovering on the whole name.
    Fixture f;
    CompilationController ctrl{f.sdb};
    const std::string text = "module esc_m;\n"
                             "  logic \\a+b ;\n"
                             "  assign \\a+b = 1'b0;\n"
                             "endmodule\n";
    ctrl.compile("/esc.sv", text);
    for (unsigned col : {9u, 10u, 11u}) {
        INFO(col);
        auto r = HoverProvider::getHover(makeParams("/esc.sv", 2, col), f.sdb, text);
        REQUIRE_FALSE(r.isNull());
        const std::string hover = std::get<lsp::MarkupContent>(r->contents).value;
        INFO(hover);
        CHECK(hover.find("\\a+b") != std::string::npos);
    }
}

TEST_CASE("Hover: an implicit return type shows as logic, marked implicit (plan.md §6.73)",
          "[hover][return_type]")
{
    Fixture f;
    CompilationController ctrl{f.sdb};
    const std::string text = "module rt_m;\n"
                             "  function rt_f1(int x); return x; endfunction\n"
                             "  function [7:0] rt_f2(int x);\n"
                             "    rt_f2 = x;\n"
                             "  endfunction\n"
                             "  function signed [3:0] rt_f3(); endfunction\n"
                             "  function int rt_f4(); endfunction\n"
                             "  initial begin rt_f1(1); rt_f2(2); rt_f3(); rt_f4(); end\n"
                             "endmodule\n";
    ctrl.compile("/rt.sv", text);
    auto hoverText = [&](unsigned line, unsigned col) {
        auto r = HoverProvider::getHover(makeParams("/rt.sv", line, col), f.sdb, text);
        REQUIRE_FALSE(r.isNull());
        return std::string(std::get<lsp::MarkupContent>(r->contents).value);
    };
    CHECK(hoverText(7, 16).rfind("**Function** `logic rt_f1(int x)` "
                                 "(implicit return type, LRM 13.4)", 0) == 0);
    CHECK(hoverText(7, 26).rfind("**Function** `logic [7:0] rt_f2(int x)` (implicit", 0) == 0);
    CHECK(hoverText(7, 36).rfind("**Function** `logic signed [3:0] rt_f3()` (implicit", 0) == 0);
    const std::string written = hoverText(7, 45);
    CHECK(written.rfind("**Function** `int rt_f4()`", 0) == 0);
    CHECK(written.find("implicit") == std::string::npos);
    // The name inside its own body is the return value variable (13.4.1).
    const std::string var = hoverText(3, 5);
    CHECK(var.find("**Function** `logic [7:0] rt_f2") == 0);
    CHECK(var.find("return value variable (LRM 13.4.1)") != std::string::npos);
    CHECK(hoverText(7, 26).find("return value variable") == std::string::npos);
}
