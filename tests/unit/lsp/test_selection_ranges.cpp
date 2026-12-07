// textDocument/selectionRange (plan.md §6.58): the chain
// lsp-extend-selection walks.

#include <catch2/catch_test_macros.hpp>
#include "lsp/selection_ranges.h"
#include <string>
#include <vector>

namespace {

// The text of each step, innermost first.
std::vector<std::string> chain(const std::string& text, unsigned line, unsigned ch)
{
    std::vector<size_t> starts{0};
    for (size_t i = 0; i < text.size(); ++i)
        if (text[i] == '\n') starts.push_back(i + 1);
    auto off = [&](const lsp::Position& p) { return starts[p.line] + p.character; };
    lsp::SelectionRangeParams params;
    params.textDocument.uri = lsp::DocumentUri::fromPath("/sel.sv");
    params.positions = {lsp::Position{line, ch}};
    auto r = SelectionRangesProvider::getRanges(params, text);
    std::vector<std::string> out;
    const lsp::SelectionRange* s = &r.value()[0];
    while (s) {
        const size_t b = off(s->range.start), e = off(s->range.end);
        out.push_back(text.substr(b, e - b));
        s = s->parent.get();
    }
    return out;
}


} // namespace

TEST_CASE("SelectionRanges: a call inside an if inside a function", "[selection]")
{
    const std::string fn =
        "  function void f();\n"
        "    if (ok) begin\n"
        "      x = cfg.get(a, b);\n"
        "      y = 1;\n"
        "    end\n"
        "  endfunction";
    const std::string text = "class sel_c;\n" + fn + "\nendclass\n";
    // On `a` (line 3, col 18).
    const auto c = chain(text, 3, 18);
    REQUIRE(c.size() >= 8);
    CHECK(c[0] == "a");
    CHECK(c[1] == "a, b");
    CHECK(c[2] == "(a, b)");
    CHECK(c[3] == "x = cfg.get(a, b);");
    CHECK(c[4] == "x = cfg.get(a, b);\n      y = 1;"); // the begin's body
    CHECK(c[5] == "begin\n      x = cfg.get(a, b);\n      y = 1;\n    end");
    // The function's body, the function, the class's body, the class, the file.
    CHECK(c[6] == "if (ok) begin\n      x = cfg.get(a, b);\n      y = 1;\n    end");
    CHECK(c[7] == fn.substr(2));
    CHECK(c.back() == text);
}

TEST_CASE("SelectionRanges: a dotted name is one step after the word", "[selection]")
{
    const std::string text =
        "module sel_m;\n"
        "  initial v = pkg::cfg.item.val + 1;\n"
        "endmodule\n";
    const auto c = chain(text, 1, 24); // in `item`
    REQUIRE(c.size() >= 3);
    CHECK(c[0] == "item");
    CHECK(c[1] == "pkg::cfg.item.val");
    CHECK(c[2] == "initial v = pkg::cfg.item.val + 1;");
}
