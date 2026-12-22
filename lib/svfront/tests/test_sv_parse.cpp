#include <catch2/catch_test_macros.hpp>
#include <svfront/sv_parse.h>
#include <antlr4-runtime.h>
#include <string>
#include <utility>

using namespace svfront;

// plan.md §6.47 S2: the parse apart from the walk.

namespace {
const char* kClean = "module m;\n  logic a;\nendmodule\n";
const char* kBad = "module m;\n  logic 1bad;\nendmodule\n";
} // namespace

TEST_CASE("parseSource: a clean file gives a tree and no errors in every mode", "[compiler][parse]") {
    for (auto p : {ParsePrediction::TwoStage, ParsePrediction::LL, ParsePrediction::SLL}) {
        auto parsed = parseSource(kClean, {}, p);
        REQUIRE(parsed.tree);
        CHECK(parsed.parseErrors.empty());
        CHECK(parsed.tree->getText().find("module") == 0);
    }
}

TEST_CASE("parseSource: TwoStage reports LL's errors for a syntax error", "[compiler][parse]") {
    auto two = parseSource(kBad, {}, ParsePrediction::TwoStage);
    auto ll = parseSource(kBad, {}, ParsePrediction::LL);
    REQUIRE(!two.parseErrors.empty());
    REQUIRE(two.parseErrors.size() == ll.parseErrors.size());
    for (size_t i = 0; i < ll.parseErrors.size(); ++i) {
        CHECK(two.parseErrors[i].line == ll.parseErrors[i].line);
        CHECK(two.parseErrors[i].column == ll.parseErrors[i].column);
        CHECK(two.parseErrors[i].message == ll.parseErrors[i].message);
        CHECK(two.parseErrors[i].code.empty());
    }
    CHECK(two.parseErrors[0].line == 2);
    REQUIRE(two.tree); // error recovery still gives the whole tree
}

TEST_CASE("parseSource: an error maps through the source map to its file", "[compiler][parse]") {
    // Line 2 of the preprocessed text came from line 7 of an included file,
    // and an expansion earlier on it shifted columns by +3 from column 0.
    std::vector<SourceLine> map{{"", 1}, {"inc.svh", 7, {{0, 3}}}, {"", 3}};
    auto parsed = parseSource(kBad, map);
    REQUIRE(!parsed.parseErrors.empty());
    const auto& e = parsed.parseErrors[0];
    CHECK(e.file == "inc.svh");
    CHECK(e.line == 7);
    const auto unmapped = parseSource(kBad).parseErrors[0];
    CHECK(e.column == unmapped.column + 3);
}

TEST_CASE("parseSource: a moved ParsedSource keeps its tree and tokens", "[compiler][parse]") {
    ParsedSource moved;
    {
        auto parsed = parseSource(kClean);
        moved = std::move(parsed);
    }
    REQUIRE(moved.tree);
    REQUIRE(moved.tokens);
    CHECK(moved.tree->getText().find("logica;") != std::string::npos);
    CHECK(moved.tokens->size() > 5);
}

TEST_CASE("parseSource: assigning over a held parse frees the old one first", "[compiler][parse]") {
    auto held = parseSource(kBad);
    REQUIRE(!held.parseErrors.empty());
    auto other = parseSource(kClean);
    held = std::move(other); // the old parse's objects go, the new ones arrive
    REQUIRE(held.tree);
    CHECK(held.parseErrors.empty());
    CHECK(held.tree->getText().find("logica;") != std::string::npos);
    CHECK(other.tree == nullptr); // NOLINT(bugprone-use-after-move): moved-from is empty
    ParsedSource again(std::move(held));
    CHECK(held.tree == nullptr); // NOLINT(bugprone-use-after-move)
    CHECK(again.tree);
}


// ---------------------------------------------------------------------------
// An error stays on its line (plan.md §6.78). A syntax error in a statement or
// declaration that its `;` closes must be reported on that line only: the
// lines after it are correct and must not show errors. Every case has its
// error on line 3 and correct code after it.
//
// [!shouldfail]: known gap. ANTLR's single-token deletion repairs
// `x = y + ;` by deleting the `;` ("extraneous input ';'"); the expression
// then runs on into the next line, which gets a second, false error. When a
// case starts passing, Catch reports it as a failure -- drop the tag.
// ---------------------------------------------------------------------------

namespace {

struct ErrorCase {
    const char* what;
    const char* source;
};

// The error-on-line-3 cases, in a module, a class and a procedural block.
const ErrorCase kMissingOperand[] = {
    {"module: declaration initializer",
     "module m;\n  logic a;\n  logic d = 1 +;\n  logic b;\n  assign a = b;\nendmodule\n"},
    {"module: continuous assignment",
     "module m;\n  logic a, b, c;\n  assign a = b & ;\n  assign c = a;\n  always_comb b = c;\nendmodule\n"},
    {"class: member initializer",
     "class k;\n  int a;\n  int d = 1 *;\n  int b;\n  function void f(); a = b; endfunction\nendclass\n"},
    {"procedural: blocking assignment",
     "module m;\n  logic a, b, c;\n  initial begin a = 0;\n    a = b + ;\n    b = a;\n    c = b;\n  end\nendmodule\n"},
};

// Errors the default recovery already keeps on their line: the guard.
const ErrorCase kStaysOnLine[] = {
    {"missing ')'", "module m;\n  logic a, b, c;\n  assign a = (b & c;\n  assign c = a;\nendmodule\n"},
    {"missing ']'", "module m;\n  logic a;\n  logic [7:0 d;\n  logic b;\nendmodule\n"},
    {"extra token", "module m;\n  logic a, b, c;\n  assign a = b c;\n  assign c = a;\nendmodule\n"},
    {"bad identifier", "module m;\n  logic a;\n  int 1bad;\n  logic b;\nendmodule\n"},
    {"unknown words", "module m;\n  logic a;\n  foo bar baz;\n  logic b;\nendmodule\n"},
    {"missing initializer", "module m;\n  logic a;\n  my_t x = ;\n  logic b;\nendmodule\n"},
    {"call missing ')'",
     "module m;\n  logic a;\n  initial $display(\"x\", a;\n  logic b;\nendmodule\n"},
};

int errorLine(const ErrorCase& c) {
    // The procedural case has its error on line 4 (the `begin` line is 3).
    return std::string(c.what).rfind("procedural", 0) == 0 ? 4 : 3;
}

void checkOnlyOnItsLine(const ErrorCase& c) {
    for (auto p : {ParsePrediction::TwoStage, ParsePrediction::LL}) {
        INFO(c.what << (p == ParsePrediction::LL ? " (LL)" : " (TwoStage)") << "\n" << c.source);
        auto parsed = parseSource(c.source, {}, p);
        REQUIRE(!parsed.parseErrors.empty());
        for (const auto& e : parsed.parseErrors) {
            INFO(e.line << ":" << e.column << " " << e.message);
            CHECK(e.line == errorLine(c));
        }
    }
}

} // namespace

TEST_CASE("parseSource: an expression missing its operand before ';' is reported on its own line only",
          "[compiler][parse][error-lines][!shouldfail]") {
    for (const auto& c : kMissingOperand) checkOnlyOnItsLine(c);
}

TEST_CASE("parseSource: an expression missing its operand before ';' gives one error",
          "[compiler][parse][error-lines][!shouldfail]") {
    for (const auto& c : kMissingOperand) {
        INFO(c.what);
        CHECK(parseSource(c.source, {}, ParsePrediction::TwoStage).parseErrors.size() == 1);
    }
}

TEST_CASE("parseSource: other errors before ';' stay on their own line",
          "[compiler][parse][error-lines]") {
    for (const auto& c : kStaysOnLine) checkOnlyOnItsLine(c);
}

TEST_CASE("parseSource: the error for a missing operand says what is missing, not every token",
          "[compiler][parse][error-lines][!shouldfail]") {
    // Today: "extraneous input ';' expecting {'(', 'type', '{', ...}" -- a
    // few hundred token names. Wanted: the line's real problem, short.
    for (const auto& c : kMissingOperand) {
        INFO(c.what);
        auto parsed = parseSource(c.source, {}, ParsePrediction::TwoStage);
        REQUIRE(!parsed.parseErrors.empty());
        const auto& msg = parsed.parseErrors[0].message;
        INFO(msg);
        CHECK(msg.find("expression") != std::string::npos);
        CHECK(msg.find("expecting {") == std::string::npos);
        CHECK(msg.size() < 120);
    }
}
