#include <catch2/catch_test_macros.hpp>
#include <svfront/doc_comment.h>
#include <svfront/sv_preprocessor.h>

// Doc comments (plan.md §6.31): cleanDocComment and a macro's doc. The
// declaration cases need svlsp's walker: tests/unit/compiler/
// test_doc_comments_walker.cpp.

using namespace svfront;

// ---------------------------------------------------------------------------
// cleanDocComment
// ---------------------------------------------------------------------------

TEST_CASE("cleanDocComment strips line-comment markers and dedents",
          "[compiler][doc][phase6.31]") {
    CHECK(cleanDocComment({"// Adds two numbers.\n", "//   indented\n"}) ==
          "Adds two numbers.\n  indented");
    CHECK(cleanDocComment({"/// triple slash\n"}) == "triple slash");
}

TEST_CASE("cleanDocComment strips block-comment markers and leading stars",
          "[compiler][doc][phase6.31]") {
    CHECK(cleanDocComment({"/** Summary.\n *\n * Details here.\n */"}) ==
          "Summary.\n\nDetails here.");
    CHECK(cleanDocComment({"/* one line */"}) == "one line");
}

TEST_CASE("cleanDocComment drops separator and tag lines",
          "[compiler][doc][phase6.31]") {
    CHECK(cleanDocComment({"//----------\n", "// CLASS: foo\n", "//==========\n"}) ==
          "CLASS: foo");
    CHECK(cleanDocComment({"// @uvm-ieee 1800.2-2020 auto 13.1.3.3\n"}).empty());
    CHECK(cleanDocComment({"//-------\n", "// ------\n"}).empty());
    CHECK(cleanDocComment({"// Real doc.\n", "// @uvm-ieee 1800.2-2020 auto 5.3.4\n"}) ==
          "Real doc.");
}

TEST_CASE("cleanDocComment trims leading and trailing empty lines",
          "[compiler][doc][phase6.31]") {
    CHECK(cleanDocComment({"//\n", "// text\n", "//\n"}) == "text");
    CHECK(cleanDocComment({"//\r\n", "// text\r\n"}) == "text");
}

// ---------------------------------------------------------------------------
// Preprocessor: the comment above (or after) a `define
// ---------------------------------------------------------------------------

TEST_CASE("a `define gets the comment block above it",
          "[compiler][doc][preprocessor][phase6.31]") {
    SvPreprocessor pp;
    auto result = pp.process(
        "// Max width.\n"
        "// In bits.\n"
        "`define DOC_W 32\n"
        "\n"
        "// Detached.\n"
        "\n"
        "`define DOC_NONE 1\n"
        "`define DOC_TRAIL 2 // Trailing doc.\n"
        "/* Block doc. */\n"
        "`define DOC_F(a) (a)\n"
        "// @uvm-ieee 1800.2-2020 auto B.1\n"
        "`define DOC_TAG 3\n",
        "f.sv");
    REQUIRE(result.errors.empty());
    REQUIRE(result.macros.size() == 5);
    CHECK(result.macros[0].doc == "Max width.\nIn bits.");
    CHECK(result.macros[1].doc.empty());
    CHECK(result.macros[2].doc == "Trailing doc.");
    CHECK(result.macros[2].body == "2");
    CHECK(result.macros[3].doc == "Block doc.");
    CHECK(result.macros[4].doc.empty());
}
