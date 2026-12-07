// Folding ranges and the block scanner under them (plan.md §6.57).

#include <catch2/catch_test_macros.hpp>
#include "lsp/block_scanner.h"
#include "lsp/folding_ranges.h"
#include <algorithm>
#include <string>
#include <vector>

namespace {

// "start-end[kind]" per range, 0-based lines, sorted.
std::vector<std::string> folds(const std::string& text, bool lineOnly = true)
{
    auto r = FoldingRangesProvider::getRanges(text, lineOnly);
    std::vector<std::string> out;
    for (const auto& f : r.value()) {
        std::string s = std::to_string(f.startLine) + "-" + std::to_string(f.endLine);
        if (f.kind)
            s += *f.kind == lsp::FoldingRangeKind::Comment   ? "[c]"
                 : *f.kind == lsp::FoldingRangeKind::Imports ? "[i]"
                                                             : "[r]";
        out.push_back(s);
    }
    std::sort(out.begin(), out.end());
    return out;
}

std::vector<std::string> openers(const std::string& text)
{
    std::vector<std::string> out;
    for (const auto& b : scanBlocks(text))
        if (b.kind == TextBlock::Kind::Block)
            out.push_back(b.opener + "@" + std::to_string(b.startLine) + "-" +
                          std::to_string(b.endLine));
    std::sort(out.begin(), out.end());
    return out;
}

using V = std::vector<std::string>;

} // namespace

TEST_CASE("Folding: openers, closers and nesting", "[folding]")
{
    const std::string text =
        "module fr_m;\n"                       // 0
        "  initial begin\n"                    // 1
        "    case (x)\n"                       // 2
        "      1: y = 0;\n"                    // 3
        "    endcase\n"                        // 4
        "    fork\n"                           // 5
        "      #1;\n"                          // 6
        "    join_none\n"                      // 7
        "  end : blk\n"                        // 8
        "  function int f();\n"                // 9
        "    return 0;\n"                      // 10
        "  endfunction\n"                      // 11
        "endmodule\n";                         // 12
    CHECK(openers(text) == V{"begin@1-8", "case@2-4", "fork@5-7", "function@9-11",
                             "module@0-12"});
    // A block folds to the line before its closer; one-line bodies too.
    CHECK(folds(text) == V{"0-11", "1-7", "2-3", "5-6", "9-10"});
    // Characters only when the client takes them.
    const auto r = FoldingRangesProvider::getRanges(text, false).value();
    const auto mod = std::find_if(r.begin(), r.end(), [](auto& f) { return f.startLine == 0; });
    REQUIRE(mod != r.end());
    CHECK(mod->startCharacter == 12u);
    CHECK(mod->endCharacter == 13u); // "  endfunction"
    CHECK_FALSE(FoldingRangesProvider::getRanges(text, true).value()[0].startCharacter);
}

TEST_CASE("Folding: words that open nothing", "[folding]")
{
    const std::string text =
        "typedef class fr_c;\n"                                    // 0
        "interface class fr_if;\n"                                 // 1
        "  pure virtual function void f();\n"                      // 2
        "endclass\n"                                               // 3
        "import \"DPI-C\" function int dpi_f(int x);\n"            // 4
        "class fr_c;\n"                                            // 5
        "  extern function void g();\n"                            // 6
        "  virtual fr_bus vif;\n"                                  // 7
        "  virtual interface fr_bus vif2;\n"                       // 8
        "  covergroup cg with function sample(int v);\n"           // 9
        "  endgroup\n"                                             // 10
        "  task t();\n"                                            // 11
        "    disable fork;\n"                                      // 12
        "    wait fork;\n"                                         // 13
        "    assert property (@(posedge clk) a);\n"                // 14
        "  endtask\n"                                              // 15
        "endclass\n"                                               // 16
        "`define FR_M(x) begin \\\n"                               // 17
        "   x; end\n"                                              // 18
        "module fr_m2;\n"                                          // 19
        "  default clocking cb;\n"                                 // 20
        "  clocking cb2 @(posedge clk);\n"                         // 21
        "  endclocking\n"                                          // 22
        "  string s = \"begin\"; // begin\n"                       // 23
        "endmodule\n";                                             // 24
    CHECK(openers(text) == V{"class@1-3", "class@5-16", "clocking@21-22", "covergroup@9-10",
                             "module@19-24", "task@11-15"});
}

TEST_CASE("Folding: an unbalanced file gives what pairs", "[folding]")
{
    const std::string text =
        "module fr_u;\n"        // 0
        "  initial begin\n"     // 1
        "    if (x) begin\n"    // 2
        "      y = 1;\n"        // 3
        "  endmodule\n"         // 4: closes the module; the begins stay open
        "  end\n"               // 5: no opener left
        "  endtask\n";          // 6
    CHECK(openers(text) == V{"module@0-4"});
    CHECK(openers("end end endmodule begin").empty());
    CHECK(openers("").empty());
}

TEST_CASE("Folding: conditionals, comments and runs", "[folding]")
{
    const std::string text =
        "// one\n"                  // 0
        "// two\n"                  // 1
        "`include \"a.svh\"\n"      // 2
        "`include \"b.svh\"\n"      // 3
        "package fr_p;\n"           // 4
        "  import a::*;\n"          // 5
        "  import b::x;\n"          // 6
        "  /* a\n"                  // 7
        "     b */\n"               // 8
        "`ifdef FR_A\n"             // 9
        "  int a;\n"                // 10
        "`elsif FR_B\n"             // 11
        "  int b;\n"                // 12
        "`else\n"                   // 13
        "  int c;\n"                // 14
        "`endif\n"                  // 15
        "endpackage\n";             // 16
    CHECK(folds(text) == V{"0-1[c]", "11-12[r]", "13-14[r]", "2-3[i]", "4-15", "5-6[i]",
                           "7-8[c]", "9-10[r]"});
}
