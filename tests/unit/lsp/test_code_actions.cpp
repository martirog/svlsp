// textDocument/codeAction (plan.md §6.55): quick fixes for svlsp's
// diagnostics -- silence, imports, missing arguments.

#include <catch2/catch_test_macros.hpp>
#include "lsp/code_actions.h"
#include "db/compilation_controller.h"
#include "db/database.h"
#include "db/symbol_database.h"
#include "lsp/symbol_resolution.h"
#include "lsp/diagnostics.h"
#include "compiler/project_config.h"
#include <string>
#include <vector>

namespace {

struct CaFixture {
    Database              db{":memory:"};
    SymbolDatabase        sdb{db};
    CompilationController ctrl{sdb};
    CaFixture()
    {
        db.initSchema();
        ctrl.setCalleeResolver(resolveCallees);
        ctrl.setTypeChecker(checkTypeRefs);
    }
};

lsp::Diagnostic diag(unsigned line, unsigned c0, unsigned c1, std::string message,
                     std::string code)
{
    lsp::Diagnostic d;
    d.range   = {{line, c0}, {line, c1}};
    d.message = std::move(message);
    d.source  = "svlsp";
    d.code    = lsp::OneOf<int, lsp::String>{std::move(code)};
    return d;
}

struct Action {
    std::string title;
    std::string edits; // "line:char-line:char=text;..."
};

std::vector<Action> actions(CaFixture& f, const std::string& path, const std::string& text,
                            std::vector<lsp::Diagnostic> diags)
{
    lsp::CodeActionParams p;
    p.textDocument.uri = lsp::DocumentUri::fromPath(path);
    p.range = diags.empty() ? lsp::Range{} : diags[0].range;
    p.context.diagnostics = std::move(diags);
    auto r = CodeActionsProvider::getCodeActions(p, f.sdb, text);
    std::vector<Action> out;
    if (r.isNull()) return out;
    for (const auto& a : r.value()) {
        const auto& ca = std::get<lsp::CodeAction>(a);
        Action act{ca.title, {}};
        for (const auto& [uri, edits] : *ca.edit->changes)
            for (const auto& e : edits)
                act.edits += std::to_string(e.range.start.line) + ':' +
                             std::to_string(e.range.start.character) + '-' +
                             std::to_string(e.range.end.line) + ':' +
                             std::to_string(e.range.end.character) + '=' + e.newText + ';';
        out.push_back(std::move(act));
    }
    return out;
}

const Action* find(const std::vector<Action>& as, const std::string& title)
{
    for (const auto& a : as)
        if (a.title == title) return &a;
    return nullptr;
}

} // namespace

TEST_CASE("CodeActions: silence a check on this line or in the file", "[code_actions]")
{
    CaFixture f;
    const std::string text =
        "module ca_m;\n"
        "    int x;\n"
        "endmodule\n";
    f.ctrl.compile("/ca1.sv", text);
    const auto as = actions(f, "/ca1.sv", text, {diag(1, 8, 9, "x is bad", "no-x")});
    const auto* line = find(as, "Silence no-x on this line");
    REQUIRE(line);
    CHECK(line->edits == "1:0-1:0=    // svlsp-disable-next-line no-x\n;");
    const auto* file = find(as, "Silence no-x in this file");
    REQUIRE(file);
    CHECK(file->edits == "0:0-0:0=// svlsp-disable no-x\n;");
    // Another server's diagnostic gets nothing.
    auto other = diag(1, 8, 9, "x", "E1");
    other.source = "verilator";
    CHECK(actions(f, "/ca1.sv", text, {other}).empty());
}

TEST_CASE("CodeActions: an unknown type declared in a package", "[code_actions]")
{
    CaFixture f;
    f.ctrl.compile("/ca_pkg.sv",
                   "package ca_pkg;\n"
                   "  class ca_item; endclass\n"
                   "endpackage\n");
    const std::string text =
        "module ca_use;\n"        // 0
        "  import ca_other::*;\n" // 1
        "\n"                      // 2
        "  ca_item it;\n"         // 3
        "endmodule\n";
    f.ctrl.compile("/ca2.sv", text);
    const auto as = actions(f, "/ca2.sv", text,
                            {diag(3, 2, 9, "unknown type 'ca_item'", "reference")});
    const auto* imp = find(as, "Import ca_pkg::ca_item");
    REQUIRE(imp);
    // After the unit's last import, with the body's indentation.
    CHECK(imp->edits == "2:0-2:0=  import ca_pkg::ca_item;\n;");
    const auto* star = find(as, "Import ca_pkg::*");
    REQUIRE(star);
    CHECK(star->edits == "2:0-2:0=  import ca_pkg::*;\n;");
    const auto* write = find(as, "Write ca_pkg::ca_item");
    REQUIRE(write);
    CHECK(write->edits == "3:2-3:9=ca_pkg::ca_item;");

    // Without imports: after the header.
    const std::string bare =
        "module ca_bare #(int W = 1)\n"
        "  (input logic clk);\n"
        "  ca_item it;\n"
        "endmodule\n";
    f.ctrl.compile("/ca3.sv", bare);
    const auto bs = actions(f, "/ca3.sv", bare,
                            {diag(2, 2, 9, "unknown type 'ca_item'", "reference")});
    const auto* bimp = find(bs, "Import ca_pkg::ca_item");
    REQUIRE(bimp);
    CHECK(bimp->edits == "2:0-2:0=  import ca_pkg::ca_item;\n;");
}

TEST_CASE("CodeActions: add the missing arguments", "[code_actions]")
{
    CaFixture f;
    const std::string text =
        "module ca_call;\n"                                    // 0
        "  function int f(int a, int b, int c = 0); return a; endfunction\n" // 1
        "  initial begin\n"                                    // 2
        "    void'(f());\n"                                    // 3
        "    void'(f(.a(1)));\n"                               // 4
        "    void'(f(1));\n"                                   // 5
        "  end\n"
        "endmodule\n";
    f.ctrl.compile("/ca4.sv", text);
    auto m = [](unsigned line, const char* arg) {
        return diag(line, 10, 11, std::string("missing required argument '") + arg +
                                      "' in call to 'f'", "call");
    };
    const auto none = actions(f, "/ca4.sv", text, {m(3, "a"), m(3, "b")});
    const auto* add = find(none, "Add the missing arguments");
    REQUIRE(add);
    CHECK(add->edits == "3:12-3:12=.a(), .b();");
    const auto named = actions(f, "/ca4.sv", text, {m(4, "b")});
    REQUIRE(find(named, "Add the missing arguments"));
    CHECK(find(named, "Add the missing arguments")->edits == "4:17-4:17=, .b();");
    // D3: positional -- no action (silence still offered).
    const auto pos = actions(f, "/ca4.sv", text, {m(5, "b")});
    CHECK_FALSE(find(pos, "Add the missing arguments"));
    CHECK(find(pos, "Silence call on this line"));
}

TEST_CASE("CodeActions: from the compile's own diagnostics", "[code_actions]")
{
    CaFixture f;
    const std::string text =
        "package cax_pkg;\n"                                             // 0
        "  class cax_item; endclass\n"                                   // 1
        "endpackage\n"                                                   // 2
        "module cax_m;\n"                                                // 3
        "  function int cax_f(int a, int b); return a + b; endfunction\n" // 4
        "  cax_item it;\n"                                               // 5
        "  initial void'(cax_f());\n"                                    // 6
        "endmodule\n";
    std::vector<lsp::Diagnostic> diags;
    std::string seen;
    // The type check runs only under a project config.
    ProjectConfig config;
    for (const auto& e : f.ctrl.compile("/ca5.sv", text, &config)) {
        auto d = DiagnosticsPublisher::buildDiagnostic(e);
        seen += e.code + ":" + e.message + "\n";
        diags.push_back(d);
    }
    INFO(seen);
    std::vector<lsp::Diagnostic> typeDiags, callDiags;
    for (auto& d : diags)
        (d.range.start.line == 5 ? typeDiags : callDiags).push_back(d);
    REQUIRE(typeDiags.size() == 1);
    CHECK(find(actions(f, "/ca5.sv", text, typeDiags), "Import cax_pkg::cax_item"));
    REQUIRE(callDiags.size() == 2);
    const auto as = actions(f, "/ca5.sv", text, callDiags);
    REQUIRE(find(as, "Add the missing arguments"));
    CHECK(find(as, "Add the missing arguments")->edits == "6:22-6:22=.a(), .b();");
}
