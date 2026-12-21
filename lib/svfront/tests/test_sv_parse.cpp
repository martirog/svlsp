#include <catch2/catch_test_macros.hpp>
#include <svfront/sv_parse.h>
#include <antlr4-runtime.h>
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

