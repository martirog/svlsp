// plan.md §6.74: `bind` (LRM 23.11) -- the directive is stored, the bound
// instance lives in the target, and the names in its connections resolve
// as at the end of the target module: definition, hover, completion and
// references.
#include <catch2/catch_test_macros.hpp>
#include "db/compilation_controller.h"
#include "db/database.h"
#include "db/symbol_database.h"
#include "lsp/completion.h"
#include "lsp/definition.h"
#include "lsp/hover.h"
#include "lsp/references.h"
#include "lsp/symbol_resolution.h"
#include "compiler/project_config.h"
#include <algorithm>
#include <map>
#include <set>

namespace {

struct Fixture {
    Database              db{":memory:"};
    SymbolDatabase        sdb{db};
    CompilationController ctrl{sdb};
    Fixture()
    {
        db.initSchema();
        ctrl.compile("/rtl.sv", kRtl);
        ctrl.compile("/bind.sv", kBind);
    }
    static const std::string kRtl;
    static const std::string kBind;
};

const std::string Fixture::kRtl = R"(package bp; int pkg_v; endpackage
module tgt(input logic clk);
  import bp::*;
  logic sig;
  logic [3:0] only_tgt;
  sub u_sub();
endmodule
module sub; logic deep; endmodule
module chk(input logic a, input logic b, input int c);
endmodule
)";

const std::string Fixture::kBind = R"(logic unit_v;
module bind_top;
  logic sig;
  bind tgt chk u_chk(.a(sig), .b(only_tgt), .c(pkg_v));
  bind tgt.u_sub chk u_chk2(.a(deep), .b(unit_v), .c(0));
  bind tgt : u_x, u_y chk u_chk3(.a(sig), .b(clk), .c(1));
endmodule
)";

// The 0-based {line, column} of the `nth` (0-based) `word` in `text`.
std::pair<unsigned, unsigned> where(const std::string& text, const std::string& word, int nth = 0)
{
    size_t at = 0;
    for (int i = 0;; ++i) {
        at = text.find(word, at);
        REQUIRE(at != std::string::npos);
        // a whole word
        const bool okL = at == 0 || !(std::isalnum(text[at - 1]) || text[at - 1] == '_');
        const size_t e = at + word.size();
        const bool okR = e >= text.size() || !(std::isalnum(text[e]) || text[e] == '_');
        if (okL && okR && i >= nth) break;
        if (!(okL && okR)) --i;
        at = e;
    }
    const size_t lineStart = text.rfind('\n', at) == std::string::npos ? 0 : text.rfind('\n', at) + 1;
    return {static_cast<unsigned>(std::count(text.begin(), text.begin() + at, '\n')),
            static_cast<unsigned>(at - lineStart)};
}

// The definition's {path, line} for the `nth` `word` in bind.sv, or {"", -1}.
std::pair<std::string, int> defAt(Fixture& f, const std::string& word, int nth = 0)
{
    const auto [line, col] = where(Fixture::kBind, word, nth);
    lsp::DefinitionParams p;
    p.textDocument.uri   = lsp::DocumentUri::fromPath("/bind.sv");
    p.position.line      = line;
    p.position.character = col + 1;
    auto r = DefinitionProvider::getDefinition(p, f.sdb, Fixture::kBind);
    if (r.isNull() || !r.holdsAlternative<lsp::Definition>()) return {"", -1};
    const auto& d = r.get<lsp::Definition>();
    const lsp::Location* loc = nullptr;
    if (std::holds_alternative<lsp::Location>(d))
        loc = &std::get<lsp::Location>(d);
    else if (!std::get<std::vector<lsp::Location>>(d).empty())
        loc = &std::get<std::vector<lsp::Location>>(d).front();
    if (!loc) return {"", -1};
    return {std::string(loc->uri.path()), static_cast<int>(loc->range.start.line)};
}

} // namespace

TEST_CASE("bind: the directives are stored with their targets", "[bind][db]")
{
    Fixture f;
    const auto binds = f.sdb.allBinds();
    REQUIRE(binds.size() == 3);
    CHECK(binds[0].filePath == "/bind.sv");
    CHECK(binds[0].bind.target == "tgt");
    CHECK_FALSE(binds[0].bind.instanceForm);
    CHECK(binds[0].bind.instType == "chk");
    CHECK(binds[0].bind.instName == "u_chk");
    CHECK(binds[0].bind.scope == "bind_top");
    CHECK(binds[0].bind.line == 4);
    CHECK(binds[1].bind.target == "tgt.u_sub");
    CHECK(binds[1].bind.instanceForm);
    CHECK(binds[2].bind.targetInstances == std::vector<std::string>{"u_x", "u_y"});
    // The cursor inside a directive finds it; outside, none.
    CHECK(f.sdb.bindAt("/bind.sv", {4, 30}).has_value());
    CHECK_FALSE(f.sdb.bindAt("/bind.sv", {3, 5}).has_value());
    // The bound instance is the target's (a module-name target only).
    bool inTgt = false;
    for (const auto& r : f.sdb.findSymbolsInScope("tgt", "u_chk"))
        inTgt = inTgt || r.kind == "Instance";
    CHECK(inTgt);
    CHECK(f.sdb.findSymbolsInScope("bind_top", "u_chk").empty());
}

TEST_CASE("bind: connection names resolve in the target", "[bind][definition]")
{
    Fixture f;
    // `sig` is the target's, not bind_top's own `sig`.
    CHECK(defAt(f, "sig", 1) == std::pair<std::string, int>{"/rtl.sv", 3});
    CHECK(defAt(f, "only_tgt") == std::pair<std::string, int>{"/rtl.sv", 4});
    // The target's wildcard import.
    CHECK(defAt(f, "pkg_v") == std::pair<std::string, int>{"/rtl.sv", 0});
    // An instance target: the instance's module.
    CHECK(defAt(f, "deep") == std::pair<std::string, int>{"/rtl.sv", 7});
    // The bind file's `$unit` declaration is not visible.
    CHECK(defAt(f, "unit_v", 1).second == -1);
    // A target port; an instance-list target is the module's scope.
    CHECK(defAt(f, "clk", 0) == std::pair<std::string, int>{"/rtl.sv", 1});
    // The bound type and the target are the bind's own names.
    CHECK(defAt(f, "chk") == std::pair<std::string, int>{"/rtl.sv", 8});
    CHECK(defAt(f, "tgt") == std::pair<std::string, int>{"/rtl.sv", 1});
    // Outside a bind, bind_top's own `sig`.
    CHECK(defAt(f, "sig", 0) == std::pair<std::string, int>{"/bind.sv", 2});
}

TEST_CASE("bind: hover and completion in a connection", "[bind][hover][completion]")
{
    Fixture f;
    const auto [line, col] = where(Fixture::kBind, "only_tgt");
    lsp::HoverParams hp;
    hp.textDocument.uri   = lsp::DocumentUri::fromPath("/bind.sv");
    hp.position.line      = line;
    hp.position.character = col + 1;
    auto h = HoverProvider::getHover(hp, f.sdb, Fixture::kBind);
    REQUIRE_FALSE(h.isNull());
    const std::string text(std::get<lsp::MarkupContent>(h->contents).value);
    CHECK(text.find("**Signal** `only_tgt`") != std::string::npos);
    CHECK(text.find("in *tgt*") != std::string::npos);

    // `.b(o|` -- the target's signals.
    std::string edited = Fixture::kBind;
    const size_t at = edited.find("only_tgt");
    edited.replace(at, 8, "o");
    lsp::CompletionParams cp;
    cp.textDocument.uri   = lsp::DocumentUri::fromPath("/bind.sv");
    cp.position.line      = line;
    cp.position.character = col + 1;
    auto result = CompletionProvider::getCompletion(cp, f.sdb, edited);
    REQUIRE_FALSE(result.isNull());
    std::set<std::string> labels;
    const auto& v = result.value();
    if (std::holds_alternative<lsp::CompletionList>(v))
        for (const auto& i : std::get<lsp::CompletionList>(v).items) labels.insert(i.label);
    else
        for (const auto& i : std::get<std::vector<lsp::CompletionItem>>(v)) labels.insert(i.label);
    CHECK(labels.count("only_tgt"));
}

TEST_CASE("bind: a target signal's references include the bind connections",
          "[bind][references]")
{
    Fixture f;
    const std::map<std::string, std::string> files{{"/rtl.sv", Fixture::kRtl},
                                                   {"/bind.sv", Fixture::kBind}};
    const auto [line, col] = where(Fixture::kRtl, "sig");
    lsp::ReferenceParams p;
    p.textDocument.uri   = lsp::DocumentUri::fromPath("/rtl.sv");
    p.position.line      = line;
    p.position.character = col + 1;
    p.context.includeDeclaration = false;
    auto r = ReferencesProvider::getReferences(
        p, f.sdb, Fixture::kRtl, [&](const std::string& path) -> std::optional<std::string> {
            auto it = files.find(path);
            if (it == files.end()) return std::nullopt;
            return it->second;
        });
    REQUIRE_FALSE(r.isNull());
    std::set<std::pair<std::string, unsigned>> hits;
    for (const auto& loc : r.value()) hits.insert({std::string(loc.uri.path()), loc.range.start.line});
    // The two connections (lines 3 and 5), never bind_top's own `sig` (line 2).
    CHECK(hits.count({"/bind.sv", 3}));
    CHECK(hits.count({"/bind.sv", 5}));
    CHECK_FALSE(hits.count({"/bind.sv", 2}));
}

namespace {
std::vector<std::pair<int, std::string>> bindDiags(SymbolDatabase& sdb, const std::string& path)
{
    std::vector<std::pair<int, std::string>> out;
    for (const auto& d : sdb.diagnosticsForFile(path))
        if (d.source == "bind") out.emplace_back(d.line, d.message);
    return out;
}
} // namespace

TEST_CASE("bind: the checks -- unknown target, name clash, module into an interface",
          "[bind][diagnostics]")
{
    Database              db{":memory:"};
    SymbolDatabase        sdb{db};
    CompilationController ctrl{sdb};
    db.initSchema();
    ctrl.compile("/t.sv", "module tgt; logic busy; endmodule\n"
                          "interface ifc; endinterface\n"
                          "module chk(input logic a); endmodule\n"
                          "interface mon_if; endinterface\n");
    const std::string src = "module b;\n"
                            "  bind nowhere chk u0(.a(1'b0));\n"
                            "  bind tgt chk busy(.a(1'b0));\n"
                            "  bind ifc chk u2(.a(1'b0));\n"
                            "  bind ifc mon_if u3();\n"
                            "  bind tgt chk u4(.a(1'b0));\n"
                            "  bind tgt chk u4(.a(1'b1));\n"
                            "  bind tgt.u_none chk u5(.a(1'b0));\n"
                            "endmodule\n";
    const auto errs = ctrl.compile("/b.sv", src);
    std::vector<std::pair<int, std::string>> got;
    for (const auto& e : errs)
        if (e.code == "bind") got.emplace_back(e.line, e.message);
    REQUIRE(got.size() == 6);
    CHECK(got[0] == std::pair<int, std::string>{
        2, "unknown bind target 'nowhere': no module, interface or instance of that name (LRM 23.11)"});
    CHECK(got[1] == std::pair<int, std::string>{
        3, "'busy' is already declared in tgt (line 1): a bound instance needs a new name there (LRM 23.11)"});
    CHECK(got[2] == std::pair<int, std::string>{
        4, "only an interface or checker can be bound into interface 'ifc', not module 'chk' (LRM 23.11)"});
    CHECK(got[3] == std::pair<int, std::string>{
        6, "another bind already adds an instance 'u4' to tgt (LRM 23.11)"});
    CHECK(got[4].first == 7);
    CHECK(got[5].first == 8);
    CHECK(bindDiags(sdb, "/b.sv").size() == 6);
    // Over the target / the instance name.
    for (const auto& e : errs)
        if (e.code == "bind" && e.line == 2) {
            CHECK(e.column == 7);
            CHECK(e.endColumn == 14);
            CHECK(e.severity == 2);
        }

    // Declaring the target elsewhere clears its warning in /b.sv, and the
    // commit names /b.sv as refreshed.
    std::vector<std::string> included, refreshed;
    ctrl.compile("/n.sv", "module nowhere; endmodule\n", nullptr, &included, false, &refreshed);
    CHECK(std::find(refreshed.begin(), refreshed.end(), "/b.sv") != refreshed.end());
    CHECK(bindDiags(sdb, "/b.sv").size() == 5);
}

TEST_CASE("bind: a parameter connection before the instance name is the target's too",
          "[bind][definition][completion]")
{
    Database              db{":memory:"};
    SymbolDatabase        sdb{db};
    CompilationController ctrl{sdb};
    db.initSchema();
    ctrl.compile("/p_rtl.sv", "module ptgt #(parameter int PW = 4)(input logic clk);\n"
                              "endmodule\n"
                              "module pchk #(parameter int P = 1)(input logic a);\n"
                              "endmodule\n");
    const std::string src = "module pb;\n"
                            "  localparam int PW = 9;\n"
                            "  bind ptgt pchk #(.P(PW)) u_p(.a(clk));\n"
                            "endmodule\n";
    ctrl.compile("/p_bind.sv", src);
    const auto [line, col] = where(src, "PW", 1);
    lsp::DefinitionParams p;
    p.textDocument.uri   = lsp::DocumentUri::fromPath("/p_bind.sv");
    p.position.line      = line;
    p.position.character = col + 1;
    auto r = DefinitionProvider::getDefinition(p, sdb, src);
    REQUIRE_FALSE(r.isNull());
    const auto& d = r.get<lsp::Definition>();
    const lsp::Location loc = std::holds_alternative<lsp::Location>(d)
                                  ? std::get<lsp::Location>(d)
                                  : std::get<std::vector<lsp::Location>>(d).front();
    CHECK(std::string(loc.uri.path()) == "/p_rtl.sv");
    CHECK(loc.range.start.line == 0);

    // `#(.P(c|` completes the target's port, which pb doesn't have.
    std::string edited = src;
    edited.replace(edited.find("(PW)"), 4, "(c)");
    lsp::CompletionParams cp;
    cp.textDocument.uri   = lsp::DocumentUri::fromPath("/p_bind.sv");
    cp.position.line      = line;
    cp.position.character = col + 1;
    auto result = CompletionProvider::getCompletion(cp, sdb, edited);
    REQUIRE_FALSE(result.isNull());
    const auto& v = result.value();
    std::set<std::string> labels;
    if (std::holds_alternative<lsp::CompletionList>(v))
        for (const auto& i : std::get<lsp::CompletionList>(v).items) labels.insert(i.label);
    else
        for (const auto& i : std::get<std::vector<lsp::CompletionItem>>(v)) labels.insert(i.label);
    CHECK(labels.count("clk"));
}

TEST_CASE("bind: the declared-type check looks for a connection's parameter in the target",
          "[bind][diagnostics]")
{
    // ibex's core_ibex_fcov_bind.sv: `#(.PMPEnable(PMPEnable))` names
    // ibex_core's parameter.
    Database              db{":memory:"};
    SymbolDatabase        sdb{db};
    CompilationController ctrl{sdb};
    db.initSchema();
    ctrl.setTypeChecker(checkTypeRefs);
    ProjectConfig config;
    ctrl.compile("/tc_rtl.sv", "module tc_core #(parameter bit TcEnable = 1)();\n"
                               "endmodule\n"
                               "module tc_if #(parameter bit E = 0)();\n"
                               "endmodule\n", &config);
    const auto errs = ctrl.compile("/tc_bind.sv",
                                   "module tc_b;\n"
                                   "  bind tc_core tc_if #(.E(TcEnable)) u_i ();\n"
                                   "  bind tc_core tc_if #(.E(TcNowhere)) u_j ();\n"
                                   "endmodule\n", &config);
    std::vector<int> lines;
    for (const auto& e : errs)
        if (e.code == "reference") lines.push_back(e.line);
    CHECK(lines == std::vector<int>{3});
}
