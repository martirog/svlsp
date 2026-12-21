// Lint rules (plan.md §6.50 S1-S3): the loader, the globs, the engine's
// declaration, text and call rules, and --build-db's inline lint.
#include <catch2/catch_test_macros.hpp>
#include "db/database.h"
#include "db/symbol_database.h"
#include "lint/lint_engine.h"
#include "lint/lint_filter.h"
#include "lint/lint_rules.h"
#include "lsp/library_db_builder.h"
#include "lsp/lint_report.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <map>

namespace fs = std::filesystem;

namespace {

const std::string kRoot = "/tmp/svlsp_test_lint";

void writeFile(const std::string& path, const std::string& content)
{
    fs::create_directories(fs::path(path).parent_path());
    std::ofstream f(path);
    f << content;
}

LintRuleSet rules(const std::string& json, const std::string& base = "/p")
{
    return parseLintRules(json, base + "/.svlsp-lint.json", base);
}

std::vector<int> lines(const std::vector<LintFinding>& fs)
{
    std::vector<int> out;
    for (const auto& f : fs) out.push_back(f.diag.line);
    return out;
}

// The rule the user asked for as a stress case (plan.md §6.50 S2): every
// if, loop, forever and else ends its line with `begin` (or a constraint's
// `{`). An `else if` is the `if`'s; an assertion's `else $error` is left
// alone.
const char* kBeginEnd = R"J({"rules": [{
  "id": "begin-end", "match": "text", "severity": "warning",
  "pattern": "\\b(?:(?:if|for|foreach|while|repeat)\\s*\\(|forever\\b|else\\b(?!\\s*(?:if\\b|\\$)))(?!.*(?:\\bbegin\\s*(?::\\s*\\w+\\s*)?|\\{)\\s*$)",
  "message": "use begin ... end here"
}]})J";

} // namespace

TEST_CASE("lint rules: a valid file loads every rule", "[lint][rules]")
{
    const auto set = rules(R"J({
      "rules": [
        { "id": "class-name", "match": "declaration", "kind": "Class",
          "name": "^(?![a-z][a-z0-9_]*_c$)", "severity": "warning",
          "message": "class '{name}' should end in _c" },
        { "id": "no-display", "match": "text", "pattern": "\\$display\\b",
          "within": ["Class"], "severity": "info", "message": "use `uvm_info" },
        { "id": "no-set-config", "match": "call", "name": "^set_config_int$",
          "severity": "error", "message": "{name} is deprecated" },
        { "id": "off", "match": "text", "pattern": "x", "enabled": false, "message": "m" }
      ],
      "overrides": [ { "source": "reference", "files": ["legacy/**"], "severity": "off" } ]
    })J");
    CHECK(set.problems.empty());
    REQUIRE(set.rules.size() == 3);
    CHECK(set.rules[0].match == LintRule::Match::Declaration);
    CHECK(set.rules[0].kinds == std::vector<std::string>{"Class"});
    CHECK(set.rules[1].severity == 3);
    CHECK(set.rules[1].pattern->literal == "$display");
    CHECK(set.rules[2].severity == 1);
    REQUIRE(set.overrides.size() == 1);
    CHECK(set.overrides[0].severity == 0);
}

TEST_CASE("lint rules: what doesn't load is reported, the rest still runs", "[lint][rules]")
{
    const auto set = rules(R"J({
  "rules": [
    { "id": "a", "match": "text", "pattern": "(", "message": "m" },
    { "match": "text", "pattern": "x", "message": "m" },
    { "id": "b", "match": "declaration", "kind": "Klass", "message": "m" },
    { "id": "c", "match": "text", "pattern": "x", "within": ["Room"], "message": "m" },
    { "id": "d", "match": "text", "message": "m" },
    { "id": "e", "match": "call", "message": "m" },
    { "id": "f", "match": "text", "pattern": "x", "severity": "loud", "message": "m" },
    { "id": "ok", "match": "text", "pattern": "x", "message": "m" },
    { "id": "ok", "match": "text", "pattern": "y", "message": "m" }
  ]
})J");
    REQUIRE(set.rules.size() == 1);
    CHECK(set.rules[0].id == "ok");
    REQUIRE(set.problems.size() == 8);
    CHECK(set.problems[0].first == 3); // rule a's line
    CHECK(set.problems[0].second.find("bad regex") != std::string::npos);
    CHECK(set.problems[1].second.find("missing \"id\"") != std::string::npos);
    CHECK(set.problems[2].second.find("unknown kind 'Klass'") != std::string::npos);
    CHECK(set.problems[3].second.find("unknown scope kind 'Room'") != std::string::npos);
    CHECK(set.problems[4].second.find("needs \"pattern\"") != std::string::npos);
    CHECK(set.problems[5].second.find("needs \"name\"") != std::string::npos);
    CHECK(set.problems[6].second.find("\"severity\"") != std::string::npos);
    CHECK(set.problems[7].second.find("duplicate id") != std::string::npos);

    const auto bad = rules("{ not json");
    CHECK(bad.rules.empty());
    REQUIRE(bad.problems.size() == 1);
    CHECK(bad.problems[0].second.find("not valid JSON") != std::string::npos);
    CHECK(bad.hash != rules("{}").hash);
}

TEST_CASE("lint rules: globs and which files a rule lints (D3)", "[lint][rules]")
{
    CHECK(globMatch("*.sv", "a.sv"));
    CHECK_FALSE(globMatch("*.sv", "d/a.sv"));
    CHECK(globMatch("**/*.sv", "a.sv"));
    CHECK(globMatch("**/*.sv", "d/e/a.sv"));
    CHECK(globMatch("env/**", "env/x/a.sv"));
    CHECK(globMatch("a?.sv", "ab.sv"));
    CHECK_FALSE(globMatch("a?.sv", "a/.sv"));

    CHECK(lintAppliesTo("/p/a.sv", "/p", {}, {}));
    CHECK_FALSE(lintAppliesTo("/uvm/src/base.svh", "/p", {}, {})); // outside the project
    CHECK(lintAppliesTo("/uvm/src/base.svh", "/p", {"/uvm/**"}, {}));
    CHECK_FALSE(lintAppliesTo("/p/env/a.sv", "/p", {}, {"env/**"}));
    CHECK(lintAppliesTo("/p/env/a.sv", "/p", {"env/*.sv"}, {}));
    CHECK_FALSE(lintAppliesTo("/p/tb/a.sv", "/p", {"env/*.sv"}, {}));
}

TEST_CASE("lint engine: declaration rules filter by kind, name, type, scope and within",
          "[lint][engine]")
{
    const auto set = rules(R"J({"rules": [
      { "id": "class-name", "match": "declaration", "kind": "Class",
        "name": "^(?![a-z][a-z0-9_]*_c$)", "message": "class '{name}' ({kind}) should end in _c" },
      { "id": "active-low", "match": "declaration", "kind": "Port", "name": "(rst|reset)(?!_n$)",
        "within": ["Module"], "severity": "info", "message": "'{name}' in {scope}: {1}" },
      { "id": "no-int", "match": "declaration", "type": "^int$", "scope": "^m$",
        "message": "{name} is {type}" }
    ]})J");
    REQUIRE(set.problems.empty());
    LintInput in;
    in.path = "/p/a.sv";
    in.rows = {{"m", "Module", "", "", 1, 7, 20},
               {"rst", "Port", "m", "logic", 2, 10, 0},
               {"rst_n", "Port", "m", "logic", 3, 10, 0},
               {"count", "Signal", "m", "int", 4, 6, 0},
               {"Driver", "Class", "", "", 10, 6, 15},
               {"driver_c", "Class", "", "", 16, 6, 18},
               {"reset", "Port", "f", "input logic", 17, 2, 0},
               {"f", "Function", "driver_c", "void", 17, 2, 17}};
    const auto out = lintFile(set, in);
    REQUIRE(out.size() == 3);
    CHECK(out[0].ruleId == "active-low");
    CHECK(out[0].diag.line == 2);
    CHECK(out[0].diag.severity == 3);
    CHECK(out[0].diag.message == "'rst' in m: rst");
    CHECK(out[0].diag.endColumn == 13);
    CHECK(out[1].ruleId == "no-int");
    CHECK(out[1].diag.message == "count is int");
    CHECK(out[2].diag.message == "class 'Driver' (Class) should end in _c");
    CHECK(out[2].diag.severity == 2);

    // Outside the project's directory: nothing.
    in.path = "/elsewhere/a.sv";
    CHECK(lintFile(set, in).empty());
}

TEST_CASE("lint engine: text rules skip comments and strings, and honour within",
          "[lint][engine]")
{
    const auto set = rules(R"J({"rules": [
      { "id": "no-display", "match": "text", "pattern": "\\$display\\b", "within": ["Class"],
        "message": "no {match}" },
      { "id": "todo", "match": "text", "pattern": "TODO\\((\\w+)\\)", "in": "comments",
        "severity": "hint", "message": "todo for {1}" }
    ]})J");
    REQUIRE(set.problems.empty());
    const std::string text = "module m;\n"                         // 1
                             "  initial $display(\"hi\");\n"       // 2: a module
                             "endmodule\n"                         // 3
                             "class c;\n"                          // 4
                             "  function void f();\n"              // 5
                             "    $display(\"x\"); // $display\n"  // 6
                             "    $info(\"$display\"); /* TODO(ann) */\n" // 7
                             "  endfunction\n"                     // 8
                             "  // $display, TODO(bob)\n"          // 9
                             "endclass\n";                         // 10
    LintInput in;
    in.path = "/p/a.sv";
    in.text = &text;
    in.rows = {{"m", "Module", "", "", 1, 7, 3},
               {"c", "Class", "", "", 4, 6, 10},
               {"f", "Function", "c", "void", 5, 16, 8}};
    // `within` is the innermost scope: line 6 is in f, a Function.
    auto out = lintFile(set, in);
    CHECK(lines(out) == std::vector<int>{7, 9});
    CHECK(out[0].diag.message == "todo for ann");
    CHECK(out[0].diag.severity == 4);
    CHECK(out[1].diag.message == "todo for bob");

    const auto inClass = rules(R"J({"rules": [{ "id": "no-display", "match": "text",
      "pattern": "\\$display\\b", "within": ["Class", "Function", "Task"], "message": "no {match}" }]})J");
    out = lintFile(inClass, in);
    REQUIRE(lines(out) == std::vector<int>{6});
    CHECK(out[0].diag.column == 4);
    CHECK(out[0].diag.endColumn == 12);
    CHECK(out[0].diag.message == "no $display");
}

TEST_CASE("lint engine: the begin/end rule flags every if, loop and else without one",
          "[lint][engine][begin-end]")
{
    const auto set = rules(kBeginEnd);
    REQUIRE(set.problems.empty());
    REQUIRE(set.rules[0].pattern->literal.empty()); // alternation: no prefilter
    const std::string text =
        "module m;\n"                                        // 1
        "  always_comb begin\n"                              // 2
        "    if (a) begin\n"                                 // 3  ok
        "      x = 1;\n"                                     // 4
        "    end else if (b) begin : named\n"                // 5  ok
        "      x = 2;\n"                                     // 6
        "    end else\n"                                     // 7  flagged
        "      x = 3;\n"                                     // 8
        "    if (c) y = 0;\n"                                // 9  flagged
        "    for (int i = 0; i < 4; i++) z[i] = 0;\n"        // 10 flagged
        "    foreach (w[i]) begin   // trailing comment\n"   // 11 ok
        "    end\n"                                          // 12
        "    if ((p) || q) begin\n"                          // 13 ok
        "    end\n"                                          // 14
        "  end\n"                                            // 15
        "  initial forever #5 clk = ~clk;\n"                 // 16 flagged
        "  a1: assert property (p) else $error(\"if (x)\");\n" // 17 ok
        "  `ifdef FOO\n"                                     // 18 ok
        "  `endif\n"                                         // 19
        "endmodule\n"                                        // 20
        "class k;\n"                                         // 21
        "  constraint c { if (m) { n == 1; } foreach (a[i]) {\n" // 22 ok ({ at the end)
        "    a[i] < 3; } }\n"                                // 23
        "  constraint d { if (m) n == 2; }\n"                // 24 flagged
        "endclass\n";                                        // 25
    LintInput in;
    in.path = "/p/a.sv";
    in.text = &text;
    CHECK(lines(lintFile(set, in)) == std::vector<int>{7, 9, 10, 16, 24});
}

TEST_CASE("lint engine: call and type rules read the stored records", "[lint][engine]")
{
    const auto set = rules(R"J({"rules": [
      { "id": "no-set-config", "match": "call", "name": "^set_config_(int|string)$",
        "message": "{name} is deprecated ({1})" },
      { "id": "imp", "match": "type", "name": "^uvm_.*_imp$", "qualifier": "^$",
        "within": ["Class"], "message": "{name}" }
    ]})J");
    REQUIRE(set.problems.empty());
    LintInput in;
    in.path = "/p/a.sv";
    in.rows = {{"c", "Class", "", "", 1, 6, 9}};
    in.calls = {{"set_config_int", "", 3, 4}, {"set_config_object", "", 4, 4},
                {"set_config_string", "", 12, 4}};
    in.types = {{"uvm_analysis_imp", "", 2, 2}, {"uvm_analysis_imp", "uvm_pkg", 5, 2},
                {"uvm_seq_item_pull_imp", "", 11, 2}};
    const auto out = lintFile(set, in);
    REQUIRE(lines(out) == std::vector<int>{2, 3, 12});
    CHECK(out[1].diag.message == "set_config_int is deprecated (int)");
    CHECK(out[1].diag.endColumn == 4 + 14);
}

TEST_CASE("lint: --build-db lints the project's files with .svlsp-lint.json beside its config",
          "[lint][build-db]")
{
    const std::string root = kRoot + "/build-db";
    fs::remove_all(root);
    writeFile(root + "/top.sv", "module top;\n  initial if (1) $display(\"x\");\nendmodule\n"
                                "class Driver; endclass\n");
    writeFile(root + "/proj.f", "top.sv\n");
    writeFile(root + "/.svlsp-lint.json", R"J({"rules": [
      { "id": "class-name", "match": "declaration", "kind": "Class", "name": "^(?!.*_c$)",
        "message": "class '{name}' should end in _c" },
      { "id": "bad", "match": "text", "pattern": "(", "message": "m" }
    ]})J");
    const std::string dbPath = root + "/out.db";
    auto result = LibraryDbBuilder::build(root + "/proj.f", dbPath);
    REQUIRE(result.ok);
    CHECK(std::any_of(result.libraryWarnings.begin(), result.libraryWarnings.end(),
                      [](const std::string& w) { return w.find("bad regex") != std::string::npos; }));
    {
        Database db(dbPath);
        auto stmt = db.prepare("SELECT line, message, subject FROM diagnostics WHERE source = 'lint'");
        REQUIRE(stmt.step());
        CHECK(stmt.columnInt(0) == 4);
        CHECK(stmt.columnText(1) == "class 'Driver' should end in _c");
        CHECK(stmt.columnText(2) == "class-name");
        CHECK_FALSE(stmt.step());
    }

    // The rules gone: so are their rows.
    fs::remove(root + "/.svlsp-lint.json");
    result = LibraryDbBuilder::build(root + "/proj.f", dbPath);
    REQUIRE(result.ok);
    Database db(dbPath);
    auto stmt = db.prepare("SELECT COUNT(*) FROM diagnostics WHERE source = 'lint'");
    REQUIRE(stmt.step());
    CHECK(stmt.columnInt(0) == 0);
}

TEST_CASE("lint filter: overrides change or drop any source's diagnostics, the last match wins",
          "[lint][filter]")
{
    const auto set = rules(R"J({"overrides": [
      { "source": "reference", "files": ["legacy/**"], "severity": "info" },
      { "source": "call", "message": "missing argument 'phase'", "severity": "off" },
      { "rule": "class-name", "severity": "hint" },
      { "rule": "class-name", "excludeFiles": ["keep/**"], "severity": "error" }
    ]})J");
    REQUIRE(set.problems.empty());
    auto row = [](int line, const std::string& msg, const std::string& source,
                  const std::string& subject = "") {
        svfront::ParseError e{line, 0, msg};
        e.severity = 2;
        return FilterRow{e, source, subject};
    };
    const std::vector<FilterRow> rows{
        row(1, "unknown type 'T'", "reference"),
        row(2, "missing argument 'phase' of 'build'", "call"),
        row(3, "missing argument 'x' of 'f'", "call"),
        row(4, "class 'C' should end in _c", "lint", "class-name"),
        row(5, "syntax error", "compile")};
    auto sev = [](const std::vector<svfront::ParseError>& out) {
        std::vector<std::pair<int, int>> v;
        for (const auto& e : out) v.emplace_back(e.line, e.severity);
        return v;
    };
    CHECK(sev(filterDiagnostics(&set, "/p/legacy/a.sv", nullptr, rows)) ==
          std::vector<std::pair<int, int>>{{1, 3}, {3, 2}, {4, 1}, {5, 2}});
    CHECK(sev(filterDiagnostics(&set, "/p/keep/a.sv", nullptr, rows)) ==
          std::vector<std::pair<int, int>>{{1, 2}, {3, 2}, {4, 4}, {5, 2}});
    // Each kept row's code is its id (plan.md §6.55 S0).
    std::vector<std::string> codes;
    for (const auto& e : filterDiagnostics(&set, "/p/keep/a.sv", nullptr, rows)) codes.push_back(e.code);
    CHECK(codes == std::vector<std::string>{"reference", "call", "class-name", "syntax"});
    CHECK(lintFilterApplies(&set, nullptr));
    CHECK_FALSE(lintFilterApplies(nullptr, nullptr));
}

TEST_CASE("lint filter: suppression comments by line, next line and region", "[lint][filter]")
{
    const std::string text =
        "x; // svlsp-disable-line\n"                    // 1: all
        "// svlsp-disable-next-line class-name, call\n" // 2
        "y;\n"                                          // 3: class-name and call
        "/* svlsp-disable reference */\n"               // 4
        "z;\n"                                          // 5
        "// svlsp-enable reference\n"                   // 6
        "w;\n"                                          // 7
        "string s = \"svlsp-disable-line\";\n"          // 8: in a string, no comment
        "// svlsp-disable syntax -- legacy parser trouble\n" // 9: to the end
        "v;\n";                                         // 10
    auto row = [](int line, const std::string& source, const std::string& subject = "") {
        svfront::ParseError e{line, 0, "m"};
        return FilterRow{e, source, subject};
    };
    std::vector<FilterRow> rows;
    for (int l = 1; l <= 10; ++l)
        for (const auto& [src, subj] : std::vector<std::pair<std::string, std::string>>{
                 {"compile", ""}, {"call", ""}, {"reference", ""}, {"lint", "class-name"},
                 {"lint", "no-display"}})
            rows.push_back(row(l, src, subj));
    std::map<int, int> perLine;
    for (const auto& e : filterDiagnostics(nullptr, "/p/a.sv", &text, rows)) ++perLine[e.line];
    CHECK(perLine.count(1) == 0);
    CHECK(perLine[3] == 3);  // syntax, reference, no-display
    CHECK(perLine[4] == 4);  // the region starts here: not reference
    CHECK(perLine[5] == 4);
    CHECK(perLine[6] == 4);  // closed on its own line
    CHECK(perLine[7] == 5);
    CHECK(perLine[8] == 5);
    CHECK(perLine[10] == 4); // no syntax
    CHECK(diagnosticId("compile", "") == "syntax");
    CHECK(diagnosticId("lint", "begin-end") == "begin-end");
}

TEST_CASE("lint: --lint's report lists the project's diagnostics and fails at --fail-on",
          "[lint][report]")
{
    const std::string root = kRoot + "/report";
    fs::remove_all(root);
    writeFile(root + "/top.sv",
              "class Driver; endclass\n"
              "class Monitor; endclass // svlsp-disable-line class-name\n"
              "class Agent; endclass\n");
    writeFile(root + "/proj.f", "top.sv\n");
    writeFile(root + "/.svlsp-lint.json", R"J({"rules": [
      { "id": "class-name", "match": "declaration", "kind": "Class", "name": "^(?!.*_c$)",
        "severity": "warning", "message": "class '{name}' should end in _c" }],
      "overrides": [ { "rule": "class-name", "message": "Agent", "severity": "info" } ]})J");
    const std::string dbPath = root + "/out.db";
    REQUIRE(LibraryDbBuilder::build(root + "/proj.f", dbPath).ok);
    const auto report = lintReport(root + "/proj.f", dbPath);
    REQUIRE(report.error.empty());
    CHECK(report.lines == std::vector<std::string>{
        root + "/top.sv:1:7: warning: class 'Driver' should end in _c [class-name]",
        root + "/top.sv:3:7: info: class 'Agent' should end in _c [class-name]"});
    CHECK(report.counts[2] == 1);
    CHECK(report.counts[3] == 1);
    CHECK_FALSE(lintFails(report, "error"));
    CHECK(lintFails(report, "warning"));
    CHECK(lintFails(report, "info"));
    CHECK_FALSE(lintFails(report, "none"));
}
