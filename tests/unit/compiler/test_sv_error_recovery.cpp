#include <catch2/catch_test_macros.hpp>
#include "compiler/sv_tree_walker.h"

// ---------------------------------------------------------------------------
// Phase 4.5 — Error Recovery
// Verifies that the custom ANTLR4 error listener collects parse errors into
// WalkResult::parseErrors as ParseError { line, column, message }.
// ---------------------------------------------------------------------------

TEST_CASE("valid source produces no parse errors", "[compiler][error-recovery]") {
    auto result = SvTreeWalker::walk("module ok; endmodule\n");
    CHECK(result.parseErrors.empty());
}

TEST_CASE("a parse error carries the offending token's line, column and message",
          "[compiler][error-recovery]") {
    auto result = SvTreeWalker::walk("module bad { endmodule\n");
    REQUIRE(result.parseErrors.size() == 1);
    const auto& e = result.parseErrors[0];
    CHECK(e.line == 1);
    CHECK(e.column == 11);  // 0-based: the `{`
    CHECK(e.message.find("module bad {") != std::string::npos);
}

TEST_CASE("parse error line number is 1-based and correct", "[compiler][error-recovery]") {
    // Error is on line 2 (blank first line)
    auto result = SvTreeWalker::walk("\nmodule bad { endmodule\n");
    REQUIRE(result.parseErrors.size() == 1);
    CHECK(result.parseErrors[0].line == 2);
    CHECK(result.parseErrors[0].column == 11);
}

TEST_CASE("multiple syntax errors are all collected", "[compiler][error-recovery]") {
    // Two modules, each missing a `;`: the parser recovers after the first
    // (single-token insertion), so both errors are reported, each at its own
    // `endmodule`, and both modules are still recorded.
    auto result = SvTreeWalker::walk("module a; logic x endmodule\n"
                                     "module b; logic y endmodule\n");
    REQUIRE(result.parseErrors.size() == 2);
    for (int i = 0; i < 2; ++i) {
        CHECK(result.parseErrors[i].line == i + 1);
        CHECK(result.parseErrors[i].column == 18);
        CHECK(result.parseErrors[i].message.find("missing ';'") != std::string::npos);
    }
    int modules = 0;
    for (const auto& r : result.records)
        if (r.kind == ParseRecordKind::Module && (r.name == "a" || r.name == "b")) ++modules;
    CHECK(modules == 2);
}

TEST_CASE("unclosed module body produces a parse error", "[compiler][error-recovery]") {
    auto result = SvTreeWalker::walk("module m;\n  logic x;\n");
    REQUIRE(result.parseErrors.size() == 1);
    CHECK(result.parseErrors[0].line == 3);  // at end of input
}

#include <algorithm>

TEST_CASE("records extracted from valid header despite body error", "[compiler][error-recovery]") {
    // ANTLR4 error recovery continues after body-level errors: the module header
    // parses cleanly so the Module record is emitted even though the body fails.
    auto result = SvTreeWalker::walk("module ok;\n  logic 1bad;\nendmodule\n");
    CHECK(!result.parseErrors.empty());
    const bool found = std::any_of(result.records.begin(), result.records.end(),
        [](const ParseRecord& r){ return r.kind == ParseRecordKind::Module && r.name == "ok"; });
    CHECK(found);
}
