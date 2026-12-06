// textDocument/prepareRename (plan.md §6.61): the name's range and text, or
// a RequestError saying why it can't be renamed -- without a search.

#include <catch2/catch_test_macros.hpp>
#include "lsp/rename.h"
#include "db/compilation_controller.h"
#include "db/database.h"
#include "db/symbol_database.h"
#include <filesystem>
#include <lsp/error.h>
#include <string>

namespace fs = std::filesystem;

namespace {

struct PrFixture {
    Database              db{":memory:"};
    SymbolDatabase        sdb{db};
    CompilationController ctrl{sdb};
    PrFixture() { db.initSchema(); }
};

lsp::TextDocument_PrepareRenameResult prep(SymbolDatabase& sdb, const std::string& path,
                                           const std::string& text, unsigned line, unsigned ch)
{
    lsp::PrepareRenameParams p;
    p.textDocument.uri   = lsp::DocumentUri::fromPath(path);
    p.position.line      = line;
    p.position.character = ch;
    return RenameProvider::prepareRename(p, sdb, text);
}

// The RequestError's message, or "" when none is thrown.
std::string refusal(SymbolDatabase& sdb, const std::string& path, const std::string& text,
                    unsigned line, unsigned ch)
{
    try {
        prep(sdb, path, text, line, ch);
    } catch (const lsp::RequestError& e) {
        return e.what();
    }
    return "";
}

const std::string kText =
    "`define PR_W 8\n"                           // 0
    "class pr_c;\n"                              // 1
    "  function new(); endfunction\n"            // 2
    "endclass\n"                                 // 3
    "module pr_m;\n"                             // 4
    "  int pr_local;\n"                          // 5
    "  int q[$];\n"                              // 6
    "  initial begin\n"                          // 7
    "    pr_local = `PR_W + `PR_CMDLINE;\n"      // 8
    "    q.push_back(1); $display(pr_local);\n"  // 9
    "  end\n"                                    // 10
    "endmodule\n";

} // namespace

TEST_CASE("PrepareRename: a local gives its range and name", "[prepare_rename]")
{
    PrFixture f;
    f.ctrl.compile("/pr.sv", kText);
    auto r = prep(f.sdb, "/pr.sv", kText, 8, 7); // inside pr_local
    REQUIRE_FALSE(r.isNull());
    const auto& rp = std::get<lsp::PrepareRenameResult_Range_Placeholder>(r.value());
    CHECK(rp.placeholder == "pr_local");
    CHECK(rp.range.start.line == 8);
    CHECK(rp.range.start.character == 4);
    CHECK(rp.range.end.character == 12);
    // A macro with a `define: the name after the backtick.
    auto m = prep(f.sdb, "/pr.sv", kText, 8, 17);
    REQUIRE_FALSE(m.isNull());
    CHECK(std::get<lsp::PrepareRenameResult_Range_Placeholder>(m.value()).placeholder == "PR_W");
}

TEST_CASE("PrepareRename: each refusal says why", "[prepare_rename]")
{
    PrFixture f;
    f.ctrl.compile("/pr.sv", kText);
    CHECK(refusal(f.sdb, "/pr.sv", kText, 7, 11) == "'begin' is a SystemVerilog keyword");
    CHECK(refusal(f.sdb, "/pr.sv", kText, 9, 22) == "'$display' is a system task or function");
    CHECK(refusal(f.sdb, "/pr.sv", kText, 9, 6).find("no declaration of 'push_back'") == 0);
    CHECK(refusal(f.sdb, "/pr.sv", kText, 8, 25).find("no `define of 'PR_CMDLINE'") == 0);
    CHECK(refusal(f.sdb, "/pr.sv", kText, 2, 12) ==
          "a class constructor is always named 'new' and can't be renamed");
    // Off any identifier: null, no error.
    CHECK(prep(f.sdb, "/pr.sv", kText, 10, 0).isNull());
}

TEST_CASE("PrepareRename: a library symbol is refused", "[prepare_rename]")
{
    const std::string libDb =
        (fs::temp_directory_path() / "svlsp_test_prepare_rename/lib.db").string();
    fs::create_directories(fs::path(libDb).parent_path());
    fs::remove(libDb);
    {
        Database lib(libDb);
        lib.initSchema();
        SymbolDatabase libSdb(lib);
        CompilationController c(libSdb);
        c.compile("/lib/pr_lib.sv", "package pr_lib; class pr_base; endclass endpackage\n");
    }
    Database db{":memory:"};
    db.initSchema();
    SymbolDatabase sdb{db};
    sdb.attachLibraryDbs({libDb});
    const std::string text = "module pr_u; import pr_lib::*; pr_base b; endmodule\n";
    CompilationController c(sdb);
    c.compile("/proj/pr_u.sv", text);
    CHECK(refusal(sdb, "/proj/pr_u.sv", text, 0, 33) ==
          "'pr_base' is declared in the library file /lib/pr_lib.sv, which can't be edited");
}
