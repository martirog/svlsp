// workspace/willRenameFiles (plan.md §6.66): `include names follow a
// renamed file or folder.

#include <catch2/catch_test_macros.hpp>
#include "lsp/file_rename.h"
#include "compiler/project_config.h"
#include "db/compilation_controller.h"
#include "db/database.h"
#include "db/symbol_database.h"
#include <filesystem>
#include <fstream>
#include <string>

namespace fs = std::filesystem;

namespace {

struct Rename {
    std::string edits; // "path:line:c0-c1=text;" ...
    std::vector<std::string> warnings;
};

Rename rename(const SymbolDatabase& sdb, const std::string& text, const std::string& from,
              const std::string& to)
{
    lsp::RenameFilesParams p;
    p.files.push_back(lsp::FileRename{.oldUri = lsp::DocumentUri::fromPath(from).toString(),
                                      .newUri = lsp::DocumentUri::fromPath(to).toString()});
    auto r = FileRenameProvider::willRename(p, sdb, [&](const std::string&) { return text; });
    Rename out;
    out.warnings = r.warnings;
    if (r.edit.changes)
        for (const auto& [uri, list] : *r.edit.changes)
            for (const auto& e : list)
                out.edits += fs::path(std::string(uri.path())).filename().string() + ":" +
                             std::to_string(e.range.start.line) + ":" +
                             std::to_string(e.range.start.character) + "-" +
                             std::to_string(e.range.end.character) + "=" + e.newText + ";";
    return out;
}

} // namespace

TEST_CASE("FileRename: includes follow a renamed file or folder", "[file_rename]")
{
    const fs::path dir = fs::temp_directory_path() / "svlsp_test_filerename";
    fs::remove_all(dir);
    fs::create_directories(dir / "sub");
    fs::create_directories(dir / "inc");
    { std::ofstream(dir / "sub" / "fr_b.svh") << "typedef int fr_b_t;\n"; }
    { std::ofstream(dir / "inc" / "fr_c.svh") << "typedef int fr_c_t;\n"; }
    const std::string top = (dir / "fr_top.sv").string();
    const std::string text =
        "package fr_p;\n"
        "  `include \"sub/fr_b.svh\"\n"
        "  `include \"fr_c.svh\"\n"
        "endpackage\n";
    Database db{":memory:"};
    db.initSchema();
    SymbolDatabase sdb{db};
    CompilationController ctrl{sdb};
    ProjectConfig config;
    config.includeDirs = {(dir / "inc").string()};
    ctrl.compile(top, text, &config);

    const std::string d = dir.string();
    // In place, beside the includer.
    CHECK(rename(sdb, text, d + "/sub/fr_b.svh", d + "/sub/fr_b2.svh").edits ==
          "fr_top.sv:1:12-24=sub/fr_b2.svh;");
    // Within the include dir it resolved through.
    CHECK(rename(sdb, text, d + "/inc/fr_c.svh", d + "/inc/deep/fr_c.svh").edits ==
          "fr_top.sv:2:12-20=deep/fr_c.svh;");
    // Out of the include dir, beside the includer: the name still resolves
    // (the includer's directory is searched first), nothing to change.
    const auto beside = rename(sdb, text, d + "/inc/fr_c.svh", d + "/fr_c.svh");
    CHECK(beside.edits.empty());
    CHECK(beside.warnings.empty());
    // Out of the include dir, below the includer: relative to it.
    CHECK(rename(sdb, text, d + "/inc/fr_c.svh", d + "/sub/fr_c.svh").edits ==
          "fr_top.sv:2:12-20=sub/fr_c.svh;");
    // Nowhere an include dir reaches: left alone, with a warning.
    const auto away = rename(sdb, text, d + "/inc/fr_c.svh", "/elsewhere/fr_c.svh");
    CHECK(away.edits.empty());
    REQUIRE(away.warnings.size() == 1);
    CHECK(away.warnings[0].find("fr_c.svh") != std::string::npos);
    // A folder.
    CHECK(rename(sdb, text, d + "/sub", d + "/sub2").edits == "fr_top.sv:1:12-24=sub2/fr_b.svh;");
    // A file nothing includes.
    CHECK(rename(sdb, text, top, d + "/fr_top2.sv").edits.empty());
}
