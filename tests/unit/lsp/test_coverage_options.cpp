// plan.md §6.72: covergroup `option` / `type_option` (LRM 19.7, Tables
// 19-1 to 19-4) -- completion, hover, definition, and the `coverage` check
// as the controller stores and returns it.
#include <catch2/catch_test_macros.hpp>
#include "db/compilation_controller.h"
#include "db/database.h"
#include "db/symbol_database.h"
#include "lsp/block_context.h"
#include "lsp/completion.h"
#include "lsp/definition.h"
#include "lsp/hover.h"
#include <algorithm>
#include <set>

namespace {

struct Fixture {
    Database              db{":memory:"};
    SymbolDatabase        sdb{db};
    CompilationController ctrl{sdb};
    Fixture() { db.initSchema(); }
};

const std::string kSrc = R"(module cov_m(input logic clk);
  int a_var, b_var;
  covergroup cov_g (int w) @(posedge clk);
    option.per_instance = 1;
    //@cg
    cov_a : coverpoint a_var {
      bins lo = {[0:3]};
      //@cp
    }
    coverpoint b_var;
    cov_x : cross cov_a, b_var {
      //@cross
    }
  endgroup
  cov_g cov_gi = new(1);
  cov_g cov_arr[2];
  initial begin
    //@proc
  end
endmodule
)";

// The line holding `marker` replaced by `typed`; the cursor at its end.
struct Edit {
    std::string text;
    unsigned    line;
    unsigned    col;
};
Edit edit(const std::string& marker, const std::string& typed)
{
    const size_t at = kSrc.find(marker);
    REQUIRE(at != std::string::npos);
    const size_t lineStart = kSrc.rfind('\n', at) + 1;
    const size_t lineEnd   = kSrc.find('\n', at);
    return {kSrc.substr(0, lineStart) + typed + kSrc.substr(lineEnd),
            static_cast<unsigned>(std::count(kSrc.begin(), kSrc.begin() + at, '\n')),
            static_cast<unsigned>(typed.size())};
}

std::optional<std::set<std::string>> labels(Fixture& f, const std::string& marker,
                                            const std::string& typed)
{
    const auto e = edit(marker, typed);
    lsp::CompletionParams p;
    p.textDocument.uri   = lsp::DocumentUri::fromPath("/cov.sv");
    p.position.line      = e.line;
    p.position.character = e.col;
    auto result = CompletionProvider::getCompletion(p, f.sdb, e.text);
    if (result.isNull()) return std::nullopt;
    std::set<std::string> out;
    const auto& v = result.value();
    if (std::holds_alternative<lsp::CompletionList>(v))
        for (const auto& i : std::get<lsp::CompletionList>(v).items) out.insert(i.label);
    else
        for (const auto& i : std::get<std::vector<lsp::CompletionItem>>(v)) out.insert(i.label);
    return out;
}

const std::set<std::string> kAllInstance = {
    "name", "weight", "goal", "comment", "at_least", "auto_bin_max",
    "cross_num_print_missing", "detect_overlap", "per_instance", "get_inst_coverage"};
const std::set<std::string> kAllType = {"weight", "goal", "comment", "strobe",
                                        "merge_instances", "distribute_first"};

std::set<std::string> only(const std::set<std::string>& all, std::set<std::string> drop)
{
    std::set<std::string> out;
    for (const auto& s : all)
        if (!drop.count(s)) out.insert(s);
    return out;
}

// The hover text for the word at `col` on the line `marker` is replaced by `typed`.
std::string hoverAt(Fixture& f, const std::string& marker, const std::string& typed,
                    const std::string& word)
{
    const auto e = edit(marker, typed);
    lsp::HoverParams p;
    p.textDocument.uri   = lsp::DocumentUri::fromPath("/cov.sv");
    p.position.line      = e.line;
    p.position.character = static_cast<unsigned>(typed.rfind(word) + 1);
    auto result = HoverProvider::getHover(p, f.sdb, e.text);
    if (result.isNull()) return "";
    return std::string(std::get<lsp::MarkupContent>(result->contents).value);
}

} // namespace

TEST_CASE("coverageLevelAt: the covergroup level from the text", "[covergroup][block_context]")
{
    auto at = [](const std::string& marker) {
        const size_t pos = kSrc.find(marker);
        REQUIRE(pos != std::string::npos);
        return coverageLevelAt(kSrc, pos);
    };
    CHECK(at("//@cg") == COV_COVERGROUP);
    CHECK(at("//@cp") == COV_COVERPOINT);
    CHECK(at("//@cross") == COV_CROSS);
    CHECK_FALSE(at("//@proc").has_value());
    CHECK_FALSE(at("int a_var").has_value());
    CHECK_FALSE(coverageLevelAt(kSrc, kSrc.find("(int w)")).has_value()); // the header
    CHECK_FALSE(coverageLevelAt(kSrc, kSrc.find("[0:3]")).has_value());   // a bins value list
}

TEST_CASE("Completion: option. and type_option. in a covergroup definition, by level",
          "[covergroup][completion]")
{
    Fixture f;
    f.ctrl.compile("/cov.sv", kSrc);
    // Table 19-2: everything at the covergroup level.
    CHECK(labels(f, "//@cg", "    option.") == kAllInstance);
    CHECK(labels(f, "//@cp", "      option.") ==
          only(kAllInstance, {"name", "cross_num_print_missing", "per_instance",
                              "get_inst_coverage"}));
    CHECK(labels(f, "//@cross", "      option.") ==
          only(kAllInstance, {"name", "auto_bin_max", "detect_overlap", "per_instance",
                              "get_inst_coverage"}));
    // Table 19-4.
    CHECK(labels(f, "//@cg", "    type_option.") == kAllType);
    CHECK(labels(f, "//@cp", "      type_option.") ==
          std::set<std::string>{"weight", "goal", "comment"});
    CHECK(labels(f, "//@cross", "      type_option.") ==
          std::set<std::string>{"weight", "goal", "comment"});
    CHECK(labels(f, "//@cp", "      option.we") == std::set<std::string>{"weight"});
    // The heads themselves among the bare names in a covergroup.
    auto bare = labels(f, "//@cg", "    opt");
    REQUIRE(bare);
    CHECK(bare->count("option"));
    auto bareType = labels(f, "//@cp", "      type_o");
    REQUIRE(bareType);
    CHECK(bareType->count("type_option"));
    // Outside a covergroup, `option` is no name at all.
    auto outside = labels(f, "//@proc", "    opti");
    CHECK((!outside || !outside->count("option")));
}

TEST_CASE("Completion: procedural option access through an instance or the type",
          "[covergroup][completion]")
{
    Fixture f;
    f.ctrl.compile("/cov.sv", kSrc);
    // The instance: coverpoints, crosses, methods, options.
    auto gi = labels(f, "//@proc", "    cov_gi.");
    REQUIRE(gi);
    for (const char* w : {"cov_a", "b_var", "cov_x", "sample", "get_coverage", "option",
                          "type_option"})
        CHECK(gi->count(w));
    // A coverpoint: Table 19-5's coverpoint column, and its options.
    auto cp = labels(f, "//@proc", "    cov_gi.cov_a.");
    REQUIRE(cp);
    for (const char* w : {"get_coverage", "get_inst_coverage", "start", "stop", "option",
                          "type_option"})
        CHECK(cp->count(w));
    CHECK_FALSE(cp->count("sample"));
    // Definition-only members are not offered procedurally (19.7).
    CHECK(labels(f, "//@proc", "    cov_gi.option.") ==
          only(kAllInstance, {"per_instance", "get_inst_coverage", "auto_bin_max",
                              "detect_overlap"}));
    CHECK(labels(f, "//@proc", "    cov_gi.cov_a.option.") ==
          std::set<std::string>{"weight", "goal", "comment", "at_least"});
    CHECK(labels(f, "//@proc", "    cov_gi.cov_x.option.") ==
          std::set<std::string>{"weight", "goal", "comment", "at_least",
                                "cross_num_print_missing"});
    CHECK(labels(f, "//@proc", "    cov_g::type_option.") ==
          only(kAllType, {"strobe"}));
    CHECK(labels(f, "//@proc", "    cov_g::cov_a::type_option.") ==
          std::set<std::string>{"weight", "goal", "comment"});
    CHECK(labels(f, "//@proc", "    cov_arr[0].option.") ==
          only(kAllInstance, {"per_instance", "get_inst_coverage", "auto_bin_max",
                              "detect_overlap"}));
}

TEST_CASE("Hover: coverage options and their members", "[covergroup][hover]")
{
    Fixture f;
    f.ctrl.compile("/cov.sv", kSrc);
    const std::string w = hoverAt(f, "//@cp", "      option.at_least = 2;", "at_least");
    CHECK(w.find("**Coverage option** `option.at_least` → `int`") != std::string::npos);
    CHECK(w.find("default `1`") != std::string::npos);
    CHECK(w.find("Minimum number of hits") != std::string::npos);
    CHECK(w.find("Table 19-1") != std::string::npos);
    const std::string m =
        hoverAt(f, "//@cg", "    type_option.merge_instances = 1;", "merge_instances");
    CHECK(m.find("**Coverage type option** `type_option.merge_instances` → `bit`") !=
          std::string::npos);
    CHECK(m.find("set at covergroup") != std::string::npos);
    const std::string p = hoverAt(f, "//@proc", "    cov_gi.option.comment = \"c\";", "comment");
    CHECK(p.find("`option.comment`") != std::string::npos);
    const std::string head = hoverAt(f, "//@cp", "      option.weight = 2;", "option");
    CHECK(head.find("**Coverage options** `option` of a coverpoint") != std::string::npos);
    const std::string thead = hoverAt(f, "//@proc", "    cov_g::type_option.goal = 9;", "type_option");
    CHECK(thead.find("**Coverage type options** `type_option` of a covergroup") !=
          std::string::npos);
    // A coverpoint is a row of its own.
    const std::string cp = hoverAt(f, "//@proc", "    cov_gi.cov_a.start();", "cov_a");
    CHECK(cp.find("**Coverpoint** `cov_a`") != std::string::npos);
    // An unknown member has no hover, and no other `bogus`/`weight` is found.
    CHECK(hoverAt(f, "//@cp", "      option.bogus = 2;", "bogus").empty());
}

TEST_CASE("Definition: a coverpoint through an instance or the type; an option member has none",
          "[covergroup][definition]")
{
    Fixture f;
    f.ctrl.compile("/cov.sv", kSrc);
    auto def = [&](const std::string& typed, const std::string& word) -> int {
        const auto e = edit("//@proc", typed);
        lsp::DefinitionParams p;
        p.textDocument.uri   = lsp::DocumentUri::fromPath("/cov.sv");
        p.position.line      = e.line;
        p.position.character = static_cast<unsigned>(typed.rfind(word) + 1);
        auto r = DefinitionProvider::getDefinition(p, f.sdb, e.text);
        if (r.isNull() || !r.holdsAlternative<lsp::Definition>()) return -1;
        const auto& d = r.get<lsp::Definition>();
        if (std::holds_alternative<lsp::Location>(d))
            return static_cast<int>(std::get<lsp::Location>(d).range.start.line);
        const auto& v = std::get<std::vector<lsp::Location>>(d);
        return v.empty() ? -1 : static_cast<int>(v.front().range.start.line);
    };
    CHECK(def("    cov_gi.cov_a.stop();", "cov_a") == 5);
    CHECK(def("    cov_g::cov_x::type_option.weight = 1;", "cov_x") == 10);
    CHECK(def("    cov_gi.option.weight = 1;", "weight") == -1);
}

TEST_CASE("The coverage check is stored and returned under its own source",
          "[covergroup][diagnostics]")
{
    Fixture f;
    const std::string src = "module cov_d(input logic clk); int v;\n"
                            "  covergroup g @(posedge clk);\n"
                            "    option.bogus = 1;\n"
                            "    c : coverpoint v { option.name = \"x\"; }\n"
                            "  endgroup\n"
                            "endmodule\n";
    const auto errs = f.ctrl.compile("/cov_d.sv", src);
    std::vector<svfront::ParseError> cov;
    for (const auto& e : errs)
        if (e.code == "coverage") cov.push_back(e);
    REQUIRE(cov.size() == 2);
    CHECK(cov[0].line == 3);
    CHECK(cov[1].line == 4);
    CHECK(std::none_of(errs.begin(), errs.end(),
                       [](const svfront::ParseError& e) { return e.code == "syntax"; }));
    const auto rows = f.sdb.diagnosticsForFile("/cov_d.sv");
    CHECK(std::count_if(rows.begin(), rows.end(),
                        [](const auto& r) { return r.source == "coverage"; }) == 2);
    // Cached: the same diagnostics, with the same code.
    const auto again = f.ctrl.compile("/cov_d.sv", src);
    CHECK(std::count_if(again.begin(), again.end(),
                        [](const svfront::ParseError& e) { return e.code == "coverage"; }) == 2);
    // Fixed: gone.
    const auto fixed = f.ctrl.compile(
        "/cov_d.sv", "module cov_d(input logic clk); int v;\n"
                     "  covergroup g @(posedge clk); option.weight = 1; endgroup\n"
                     "endmodule\n");
    CHECK(std::none_of(fixed.begin(), fixed.end(),
                       [](const svfront::ParseError& e) { return e.code == "coverage"; }));
}
