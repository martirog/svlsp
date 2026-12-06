// textDocument/documentHighlight (plan.md §6.51): the cursor symbol's uses
// in the requesting file, through a real compile.

#include <catch2/catch_test_macros.hpp>
#include "lsp/document_highlight.h"
#include "db/compilation_controller.h"
#include "db/database.h"
#include "db/symbol_database.h"
#include <algorithm>
#include <string>
#include <tuple>
#include <vector>

namespace {

struct HlFixture {
    Database              db{":memory:"};
    SymbolDatabase        sdb{db};
    CompilationController ctrl{sdb};

    HlFixture() { db.initSchema(); }
};

// "line:character:kind", kind T (Text) or W (Write).
using Hl = std::string;

std::vector<Hl> highlights(HlFixture& f, const std::string& path, const std::string& text,
                           unsigned line, unsigned character)
{
    lsp::DocumentHighlightParams p;
    p.textDocument.uri    = lsp::DocumentUri::fromPath(path);
    p.position.line       = line;
    p.position.character  = character;
    auto r = DocumentHighlightProvider::getHighlights(p, f.sdb, text);
    std::vector<Hl> out;
    if (r.isNull()) return out;
    for (const auto& h : r.value())
        out.push_back(std::to_string(h.range.start.line) + ':' +
                      std::to_string(h.range.start.character) + ':' +
                      (h.kind && *h.kind == lsp::DocumentHighlightKind::Write ? 'W' : 'T'));
    return out;
}


} // namespace

TEST_CASE("DocumentHighlight: a local is highlighted only in its own function",
          "[document_highlight]")
{
    HlFixture f;
    const std::string text =
        "module dh_m;\n"                       // 0
        "  function int dh_f1();\n"            // 1
        "    int cnt;\n"                       // 2
        "    cnt = 1;\n"                       // 3
        "    return cnt;\n"                    // 4
        "  endfunction\n"                      // 5
        "  function int dh_f2();\n"            // 6
        "    int cnt;\n"                       // 7
        "    return cnt;\n"                    // 8
        "  endfunction\n"                      // 9
        "endmodule\n";
    f.ctrl.compile("/dh1.sv", text);
    CHECK(highlights(f, "/dh1.sv", text, 3, 4) ==
          std::vector<Hl>{"2:8:W", "3:4:T", "4:11:T"});
    CHECK(highlights(f, "/dh1.sv", text, 8, 11) ==
          std::vector<Hl>{"7:8:W", "8:11:T"});
}

TEST_CASE("DocumentHighlight: a member used bare and through this.", "[document_highlight]")
{
    HlFixture f;
    const std::string text =
        "class dh_c;\n"                        // 0
        "  int count;\n"                       // 1
        "  function void inc();\n"             // 2
        "    count++;\n"                       // 3
        "    this.count = count + 1;\n"        // 4
        "  endfunction\n"                      // 5
        "endclass\n";
    f.ctrl.compile("/dh2.sv", text);
    CHECK(highlights(f, "/dh2.sv", text, 4, 9) ==
          std::vector<Hl>{"1:6:W", "3:4:T", "4:9:T", "4:17:T"});
}

TEST_CASE("DocumentHighlight: a method and its override in one file", "[document_highlight]")
{
    HlFixture f;
    const std::string text =
        "class dh_base;\n"                             // 0
        "  virtual function void run(); endfunction\n" // 1
        "endclass\n"                                   // 2
        "class dh_der extends dh_base;\n"              // 3
        "  function void run(); endfunction\n"         // 4
        "  function void go(); run(); endfunction\n"   // 5
        "endclass\n";
    f.ctrl.compile("/dh3.sv", text);
    CHECK(highlights(f, "/dh3.sv", text, 5, 23) ==
          std::vector<Hl>{"1:24:W", "4:16:W", "5:22:T"});
}

TEST_CASE("DocumentHighlight: a macro", "[document_highlight]")
{
    HlFixture f;
    const std::string text =
        "`define DH_W 8\n"                     // 0
        "module dh_mac;\n"                     // 1
        "  logic [`DH_W-1:0] a;\n"             // 2
        "  localparam int P = `DH_W;\n"        // 3
        "endmodule\n";
    f.ctrl.compile("/dh4.sv", text);
    const auto got = highlights(f, "/dh4.sv", text, 2, 11);
    CHECK(got == std::vector<Hl>{"0:8:W", "2:10:T", "3:22:T"});
}

TEST_CASE("DocumentHighlight: a keyword or unknown name gets null", "[document_highlight]")
{
    HlFixture f;
    const std::string text =
        "module dh_kw;\n"
        "  assign dh_nothing = 1;\n"
        "endmodule\n";
    f.ctrl.compile("/dh5.sv", text);
    CHECK(highlights(f, "/dh5.sv", text, 0, 2).empty());
    CHECK(highlights(f, "/dh5.sv", text, 1, 4).empty());
    CHECK(highlights(f, "/dh5.sv", text, 1, 10).empty());
}

TEST_CASE("DocumentHighlight: uses in other files are not read", "[document_highlight]")
{
    HlFixture f;
    const std::string pkg =
        "package dh_pkg;\n"
        "  int dh_shared;\n"
        "endpackage\n";
    const std::string use =
        "module dh_use;\n"
        "  import dh_pkg::*;\n"
        "  initial dh_shared = 1;\n"
        "endmodule\n";
    f.ctrl.compile("/dh6p.sv", pkg);
    f.ctrl.compile("/dh6u.sv", use);
    CHECK(highlights(f, "/dh6u.sv", use, 2, 10) == std::vector<Hl>{"2:10:T"});
}
