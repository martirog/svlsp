// textDocument/inlayHint (plan.md §6.56): argument names at positional
// arguments.

#include <catch2/catch_test_macros.hpp>
#include "lsp/inlay_hints.h"
#include "db/compilation_controller.h"
#include "db/database.h"
#include "db/symbol_database.h"
#include "lsp/symbol_resolution.h"
#include <string>
#include <vector>

namespace {

struct IhFixture {
    Database              db{":memory:"};
    SymbolDatabase        sdb{db};
    CompilationController ctrl{sdb};
    IhFixture()
    {
        db.initSchema();
        ctrl.setCalleeResolver(resolveCallees);
    }
};

// "line:col:label" per hint, in the range [l0, l1) (whole lines).
std::vector<std::string> hints(IhFixture& f, const std::string& path, const std::string& text,
                               unsigned l0 = 0, unsigned l1 = 1000)
{
    lsp::InlayHintParams p;
    p.textDocument.uri = lsp::DocumentUri::fromPath(path);
    p.range = {{l0, 0}, {l1, 0}};
    auto r = InlayHintsProvider::getHints(p, f.sdb, text);
    std::vector<std::string> out;
    if (r.isNull()) return out;
    for (const auto& h : r.value())
        out.push_back(std::to_string(h.position.line) + ":" +
                      std::to_string(h.position.character) + ":" +
                      std::get<lsp::String>(h.label));
    return out;
}

using V = std::vector<std::string>;

} // namespace

TEST_CASE("InlayHints: positional arguments of functions and tasks", "[inlay_hints]")
{
    IhFixture f;
    const std::string text =
        "module ih_m;\n"                                                    // 0
        "  function int ih_f(int a, int b); return a + b; endfunction\n"    // 1
        "  task ih_t(input int x, input int y); endtask\n"                  // 2
        "  int a, v;\n"                                                     // 3
        "  initial begin\n"                                                 // 4
        "    v = ih_f(1, v);\n"                                             // 5
        "    ih_t(.x(1), .y(2));\n"                                         // 6
        "    v = ih_f(a, ih_f(2, 3));\n"                                    // 7
        "    v = ih_f(, 4) /* (5) */;\n"                                    // 8
        "    if (v) v = 0;\n"                                               // 9
        "  end\n"
        "endmodule\n";
    f.ctrl.compile("/ih1.sv", text);
    CHECK(hints(f, "/ih1.sv", text, 5, 6) == V{"5:13:a:", "5:16:b:"});
    CHECK(hints(f, "/ih1.sv", text, 6, 7).empty()); // named
    // D1: `a` for formal a; nested calls.
    CHECK(hints(f, "/ih1.sv", text, 7, 8) == V{"7:16:b:", "7:21:a:", "7:24:b:"});
    // D2: an empty slot; a comment's paren is no call.
    CHECK(hints(f, "/ih1.sv", text, 8, 9) == V{"8:15:b:"});
    CHECK(hints(f, "/ih1.sv", text, 9, 10).empty());
    // Only the range's: a call outside gets nothing.
    CHECK(hints(f, "/ih1.sv", text, 0, 5).empty());
}

TEST_CASE("InlayHints: a method called through a handle", "[inlay_hints]")
{
    IhFixture f;
    const std::string text =
        "class ih_c;\n"                                                     // 0
        "  function void set(int idx, int val); endfunction\n"              // 1
        "endclass\n"                                                        // 2
        "module ih_m2;\n"                                                   // 3
        "  ih_c h;\n"                                                       // 4
        "  initial h.set(0, 1);\n"                                          // 5
        "  initial ih_unknown(0, 1);\n"                                     // 6
        "endmodule\n";
    f.ctrl.compile("/ih2.sv", text);
    CHECK(hints(f, "/ih2.sv", text, 5, 6) == V{"5:16:idx:", "5:19:val:"});
    CHECK(hints(f, "/ih2.sv", text, 6, 7).empty()); // unresolved
    CHECK(hints(f, "/ih2.sv", text, 0, 3).empty());  // a method's own header
}

TEST_CASE("InlayHints: macro arguments", "[inlay_hints]")
{
    IhFixture f;
    const std::string text =
        "`define IH_LOG(ID, MSG) $display(ID, MSG)\n"                       // 0
        "module ih_m3;\n"                                                   // 1
        "  initial `IH_LOG(\"drv\", \"a, b\");\n"                           // 2
        "endmodule\n";
    f.ctrl.compile("/ih3.sv", text);
    // A comma inside a string splits nothing; a system task gets none.
    CHECK(hints(f, "/ih3.sv", text, 2, 3) == V{"2:18:ID:", "2:25:MSG:"});
    CHECK(hints(f, "/ih3.sv", text, 0, 1).empty());
}

TEST_CASE("InlayHints: an instance's positional ports and parameters", "[inlay_hints]")
{
    IhFixture f;
    const std::string leaf =
        "module ih_leaf #(parameter int W = 1, parameter int D = 2)\n"
        "  (input logic clk, input logic rst);\n"
        "endmodule\n";
    f.ctrl.compile("/ih_leaf.sv", leaf);
    CHECK(hints(f, "/ih_leaf.sv", leaf).empty()); // its own header
    const std::string text =
        "module ih_top;\n"                                                  // 0
        "  logic c, r;\n"                                                   // 1
        "  ih_leaf #(8, 4) u0 (c, r);\n"                                    // 2
        "  ih_leaf u1 (.clk(c), .rst(r));\n"                                // 3
        "  ih_leaf u2 (c, rst);\n"                                          // 4
        "endmodule\n";
    f.ctrl.compile("/ih4.sv", text);
    CHECK(hints(f, "/ih4.sv", text, 2, 3) ==
          V{"2:12:W:", "2:15:D:", "2:22:clk:", "2:25:rst:"});
    CHECK(hints(f, "/ih4.sv", text, 3, 4).empty());
    CHECK(hints(f, "/ih4.sv", text, 4, 5) == V{"4:14:clk:"}); // D1: rst
}
