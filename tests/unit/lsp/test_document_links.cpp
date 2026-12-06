// textDocument/documentLink (plan.md §6.60): `include file names link to
// the file the compile resolved them to.

#include <catch2/catch_test_macros.hpp>
#include "lsp/document_links.h"
#include "db/compilation_controller.h"
#include "db/database.h"
#include "db/symbol_database.h"
#include <filesystem>
#include <fstream>
#include <string>

namespace fs = std::filesystem;

TEST_CASE("DocumentLinks: resolved includes link to their file, an unresolved one doesn't",
          "[document_links]")
{
    const fs::path dir = fs::temp_directory_path() / "svlsp_test_doclinks";
    fs::create_directories(dir / "sub");
    { std::ofstream(dir / "dl_a.svh") << "typedef int dl_a_t;\n"; }
    { std::ofstream(dir / "sub" / "dl_b.svh") << "typedef int dl_b_t;\n"; }
    const std::string top = (dir / "dl_top.sv").string();
    const std::string text =
        "package dl_p;\n"
        "  `include \"dl_a.svh\"\n"
        "  // `include \"dl_commented.svh\"\n"
        "  `include \"dl_missing.svh\"\n"
        "  `include \"sub/dl_b.svh\" // trailing\n"
        "endpackage\n";
    Database db{":memory:"};
    db.initSchema();
    SymbolDatabase sdb{db};
    CompilationController ctrl{sdb};
    ctrl.compile(top, text);

    lsp::DocumentLinkParams p;
    p.textDocument.uri = lsp::DocumentUri::fromPath(top);
    auto r = DocumentLinksProvider::getLinks(p, sdb, text);
    REQUIRE_FALSE(r.isNull());
    const auto& links = r.value();
    REQUIRE(links.size() == 2);
    CHECK(links[0].range.start.line == 1);
    CHECK(links[0].range.start.character == 12);
    CHECK(links[0].range.end.character == 20);
    REQUIRE(links[0].target);
    CHECK(std::string{links[0].target->path()} == (dir / "dl_a.svh").string());
    CHECK(links[1].range.start.line == 4);
    CHECK(links[1].range.start.character == 12);
    CHECK(links[1].range.end.character == 24);
    CHECK(std::string{links[1].target->path()} == (dir / "sub" / "dl_b.svh").string());

    // A file that includes nothing has none.
    const std::string a = (dir / "dl_a.svh").string();
    p.textDocument.uri = lsp::DocumentUri::fromPath(a);
    CHECK(DocumentLinksProvider::getLinks(p, sdb, "typedef int dl_a_t;\n").isNull());
}
