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

// ---------------------------------------------------------------------------
// An error stays on its line (plan.md §6.78): the correct declarations after
// a broken one are still recorded. [!shouldfail]: known gap -- ANTLR deletes
// the `;` after `1 +`, so `logic b;` is swallowed into the expression and
// its record is lost. When a case starts passing, drop the tag.
// ---------------------------------------------------------------------------

TEST_CASE("the declaration after a missing-operand line is still recorded",
          "[compiler][error-recovery][error-lines][!shouldfail]") {
    auto result = SvTreeWalker::walk("module m;\n"
                                     "  logic a;\n"
                                     "  logic d = 1 +;\n"
                                     "  logic b;\n"
                                     "  logic c;\n"
                                     "endmodule\n");
    REQUIRE(!result.parseErrors.empty());
    for (const auto& e : result.parseErrors) CHECK(e.line == 3);
    for (const char* name : {"a", "b", "c"}) {
        INFO(name);
        CHECK(std::any_of(result.records.begin(), result.records.end(), [&](const ParseRecord& r) {
            return r.kind == ParseRecordKind::Signal && r.name == name;
        }));
    }
}

TEST_CASE("the class member after a missing-operand line is still recorded",
          "[compiler][error-recovery][error-lines][!shouldfail]") {
    auto result = SvTreeWalker::walk("class k;\n"
                                     "  int a;\n"
                                     "  int d = 1 *;\n"
                                     "  int b;\n"
                                     "  function void f(); endfunction\n"
                                     "endclass\n");
    REQUIRE(!result.parseErrors.empty());
    for (const auto& e : result.parseErrors) CHECK(e.line == 3);
    CHECK(std::any_of(result.records.begin(), result.records.end(), [](const ParseRecord& r) {
        return r.name == "b" && r.parent == "k";
    }));
    CHECK(std::any_of(result.records.begin(), result.records.end(), [](const ParseRecord& r) {
        return r.kind == ParseRecordKind::Function && r.name == "f";
    }));
}

// ---------------------------------------------------------------------------
// A function prototype without a return type (plan.md §6.78 S4). A function
// with a body may leave the type out (§13.4: implicit `logic`), but a
// prototype may not (A.2.6 function_prototype: data_type_or_void). The error
// must be on the prototype's line, and the prototype and the lines after it
// recorded as written. [!shouldfail]: known gap --
// - `pure virtual function f();` is also the start of a function *with a
//   body* (method_qualifier allows `pure virtual`), so the parser reads the
//   next lines as that body: `int b;` becomes a local of f and the error
//   lands on the next `function` line;
// - `extern`, interface class and DPI prototypes report "missing
//   IDENTIFIER at '('" on the right line but record a function named
//   "<missing IDENTIFIER>".
// When a case starts passing, drop the tag.
// ---------------------------------------------------------------------------

namespace {

bool hasRecord(const WalkResult& r, ParseRecordKind kind, const std::string& name,
               const std::string& parent) {
    return std::any_of(r.records.begin(), r.records.end(), [&](const ParseRecord& p) {
        return p.kind == kind && p.name == name && p.parent == parent;
    });
}

void checkPrototypeWithoutType(const std::string& src, const std::string& scope) {
    INFO(src);
    auto result = SvTreeWalker::walk(src);
    for (const auto& e : result.parseErrors) {
        INFO(e.line << ":" << e.column << " " << e.message);
        CHECK(e.line == 3);
    }
    CHECK(hasRecord(result, ParseRecordKind::Function, "name_func", scope));
    CHECK(hasRecord(result, ParseRecordKind::Signal, "b", scope));
    CHECK(std::none_of(result.records.begin(), result.records.end(), [](const ParseRecord& p) {
        return p.name.find("<missing") != std::string::npos;
    }));
}

} // namespace

TEST_CASE("a pure virtual prototype without a return type keeps its error on its line",
          "[compiler][error-recovery][error-lines][prototype][!shouldfail]") {
    checkPrototypeWithoutType("virtual class k;\n"
                              "  int a;\n"
                              "  pure virtual function name_func();\n"
                              "  int b;\n"
                              "  function void g(); endfunction\n"
                              "endclass\n",
                              "k");
}

TEST_CASE("an extern prototype without a return type is recorded under its name",
          "[compiler][error-recovery][error-lines][prototype][!shouldfail]") {
    checkPrototypeWithoutType("class k;\n"
                              "  int a;\n"
                              "  extern function name_func(int x);\n"
                              "  int b;\n"
                              "endclass\n",
                              "k");
}

TEST_CASE("a DPI import without a return type is recorded under its name",
          "[compiler][error-recovery][error-lines][prototype][!shouldfail]") {
    checkPrototypeWithoutType("module m;\n"
                              "  logic a;\n"
                              "  import \"DPI-C\" function name_func();\n"
                              "  logic b;\n"
                              "endmodule\n",
                              "m");
}

TEST_CASE("a function with a body may leave out its return type",
          "[compiler][error-recovery][error-lines][prototype]") {
    // The guard: §13.4's implicit return type (plan.md §6.73) parses with
    // no error, also with `virtual` and in a class.
    for (const char* src : {"module m;\n  logic a;\n  function name_func();\n    a = 1;\n"
                            "  endfunction\n  logic b;\nendmodule\n",
                            "class k;\n  int a;\n  virtual function name_func();\n    a = 1;\n"
                            "  endfunction\n  int b;\nendclass\n"}) {
        INFO(src);
        auto result = SvTreeWalker::walk(src);
        CHECK(result.parseErrors.empty());
        CHECK(std::any_of(result.records.begin(), result.records.end(), [](const ParseRecord& p) {
            return p.kind == ParseRecordKind::Function && p.name == "name_func";
        }));
    }
}
