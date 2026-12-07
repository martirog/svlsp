// textDocument/linkedEditingRange (plan.md §6.62).

#include <catch2/catch_test_macros.hpp>
#include "lsp/linked_editing.h"
#include <string>
#include <vector>

namespace {

// "line:c0-c1" per range, or "" for none.
std::string ranges(const std::string& text, unsigned line, unsigned ch)
{
    auto r = LinkedEditingProvider::getRanges(text, {line, ch});
    if (r.isNull()) return "";
    std::string out;
    for (const auto& x : r.value().ranges)
        out += (out.empty() ? "" : ",") + std::to_string(x.start.line) + ":" +
               std::to_string(x.start.character) + "-" + std::to_string(x.end.character);
    return out;
}

} // namespace

TEST_CASE("LinkedEditing: a name and its end label", "[linked_editing]")
{
    const std::string text =
        "module le_m #(int W = 1) (input clk);\n"            // 0
        "  initial begin : le_blk\n"                         // 1
        "    fork : le_f\n"                                  // 2
        "    join : le_f\n"                                  // 3
        "  end : le_blk\n"                                   // 4
        "endmodule : le_m\n"                                 // 5
        "class le_c extends le_base;\n"                      // 6
        "  function int le_c::le_fn(int a);\n"               // 7
        "  endfunction : le_fn\n"                            // 8
        "  task le_t; endtask\n"                             // 9
        "endclass : le_other\n"                              // 10
        "package le_p;\n"                                    // 11
        "endpackage : le_p\n";                               // 12
    CHECK(ranges(text, 0, 8) == "0:7-11,5:12-16");   // on the module's name
    CHECK(ranges(text, 5, 14) == "0:7-11,5:12-16");  // on its label
    CHECK(ranges(text, 1, 20) == "1:18-24,4:8-14");  // begin : blk
    CHECK(ranges(text, 3, 12) == "2:11-15,3:11-15"); // fork : f
    CHECK(ranges(text, 7, 24) == "7:21-26,8:16-21"); // C::f
    CHECK(ranges(text, 9, 8) == "9:7-11");           // no label: the name alone
    CHECK(ranges(text, 6, 8) == "");                 // a label that doesn't match
    CHECK(ranges(text, 11, 9) == "11:8-12,12:13-17");
    CHECK(ranges(text, 0, 2) == "");                 // a keyword
    CHECK(ranges(text, 1, 4) == "");
}
