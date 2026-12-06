// textDocument/typeDefinition and textDocument/declaration (plan.md §6.59),
// through a real compile.

#include <catch2/catch_test_macros.hpp>
#include "lsp/definition.h"
#include "db/compilation_controller.h"
#include "db/database.h"
#include "db/symbol_database.h"
#include <string>

namespace {

struct TdFixture {
    Database              db{":memory:"};
    SymbolDatabase        sdb{db};
    CompilationController ctrl{sdb};
    TdFixture() { db.initSchema(); }
};

std::pair<unsigned, unsigned> at(const std::string& text, const std::string& needle, int nth = 0)
{
    size_t off = text.find(needle);
    for (int i = 0; i < nth; ++i) off = text.find(needle, off + 1);
    REQUIRE(off != std::string::npos);
    unsigned line = 0;
    size_t lineStart = 0;
    for (size_t i = 0; i < off; ++i)
        if (text[i] == '\n') { ++line; lineStart = i + 1; }
    return {line, static_cast<unsigned>(off - lineStart)};
}

// "line:col" (0-based) of the type definition at `pos`, or "null".
std::string typeDef(TdFixture& f, const std::string& path, const std::string& text,
                    std::pair<unsigned, unsigned> pos)
{
    lsp::TypeDefinitionParams p;
    p.textDocument.uri   = lsp::DocumentUri::fromPath(path);
    p.position.line      = pos.first;
    p.position.character = pos.second;
    auto r = DefinitionProvider::getTypeDefinition(p, f.sdb, text);
    if (r.isNull()) return "null";
    const auto& loc = std::get<lsp::Location>(r.get<lsp::Definition>());
    return std::to_string(loc.range.start.line) + ':' + std::to_string(loc.range.start.character);
}

std::string declaration(TdFixture& f, const std::string& path, const std::string& text,
                        std::pair<unsigned, unsigned> pos)
{
    lsp::DeclarationParams p;
    p.textDocument.uri   = lsp::DocumentUri::fromPath(path);
    p.position.line      = pos.first;
    p.position.character = pos.second;
    auto r = DefinitionProvider::getDeclaration(p, f.sdb, text);
    if (r.isNull()) return "null";
    const auto& loc = std::get<lsp::Location>(r.get<lsp::Declaration>());
    return std::to_string(loc.range.start.line) + ':' + std::to_string(loc.range.start.character);
}

std::string lc(std::pair<unsigned, unsigned> p)
{
    return std::to_string(p.first) + ':' + std::to_string(p.second);
}

} // namespace

TEST_CASE("TypeDefinition: class variable, queue of a class, enum typedef, built-in",
          "[type_definition]")
{
    TdFixture f;
    const std::string text =
        "class td_item; endclass\n"
        "typedef enum {TD_A, TD_B} td_state_e;\n"
        "typedef td_item td_alias;\n"
        "module td_m;\n"
        "  td_item it;\n"
        "  td_item q[$];\n"
        "  td_state_e st;\n"
        "  td_alias al;\n"
        "  int n;\n"
        "  function td_item make(); return it; endfunction\n"
        "  initial begin it = null; q.push_back(it); st = TD_A; n = 0; al = make(); end\n"
        "endmodule\n";
    f.ctrl.compile("/td1.sv", text);
    const auto item = lc(at(text, "td_item"));
    CHECK(typeDef(f, "/td1.sv", text, at(text, "it = null")) == item);
    CHECK(typeDef(f, "/td1.sv", text, at(text, "q.push_back")) == item);
    CHECK(typeDef(f, "/td1.sv", text, at(text, "st = TD_A")) == lc(at(text, "td_state_e")));
    // D1: a typedef of a class goes to the typedef.
    CHECK(typeDef(f, "/td1.sv", text, at(text, "al = make")) == lc(at(text, "td_alias")));
    // A function goes to its return type.
    CHECK(typeDef(f, "/td1.sv", text, at(text, "make();")) == item);
    CHECK(typeDef(f, "/td1.sv", text, at(text, "n = 0")) == "null");
    CHECK(typeDef(f, "/td1.sv", text, at(text, "begin")) == "null");
}

TEST_CASE("TypeDefinition: a virtual interface, and an instance", "[type_definition]")
{
    TdFixture f;
    const std::string text =
        "interface td_if; logic v; modport mp(input v); endinterface\n"
        "class td_drv;\n"
        "  virtual td_if.mp vif;\n"
        "  function void f(); vif.v; endfunction\n"
        "endclass\n"
        "module td_top;\n"
        "  td_if u_if();\n"
        "endmodule\n";
    f.ctrl.compile("/td2.sv", text);
    const auto intf = lc(at(text, "td_if"));
    CHECK(typeDef(f, "/td2.sv", text, at(text, "vif.v")) == intf);
    CHECK(typeDef(f, "/td2.sv", text, at(text, "u_if")) == intf);
}

TEST_CASE("TypeDefinition: a bound type parameter goes to the actual", "[type_definition]")
{
    TdFixture f;
    const std::string text =
        "class td_tx; endclass\n"
        "class td_drv_base #(type REQ = int);\n"
        "  REQ req;\n"
        "endclass\n"
        "class td_my_drv extends td_drv_base #(td_tx);\n"
        "  function void f(); req = null; endfunction\n"
        "endclass\n";
    f.ctrl.compile("/td3.sv", text);
    CHECK(typeDef(f, "/td3.sv", text, at(text, "req = null")) == lc(at(text, "td_tx")));
}

TEST_CASE("Declaration: an out-of-class body goes to its prototype", "[type_definition]")
{
    TdFixture f;
    const std::string text =
        "class td_ext;\n"
        "  extern function void go();\n"
        "  int x;\n"
        "endclass\n"
        "function void td_ext::go();\n"
        "  x = 1;\n"
        "endfunction\n";
    f.ctrl.compile("/td4.sv", text);
    const auto proto = lc(at(text, "go", 0));
    CHECK(declaration(f, "/td4.sv", text, at(text, "go", 1)) == proto);
    CHECK(declaration(f, "/td4.sv", text, at(text, "go", 0)) == proto);
    // Anything else: as definition.
    CHECK(declaration(f, "/td4.sv", text, at(text, "x = 1")) == lc(at(text, "x;")));
}
