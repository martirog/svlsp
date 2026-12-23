#include <catch2/catch_test_macros.hpp>
#include "lsp/rename.h"
#include "db/database.h"
#include "db/symbol_database.h"
#include "compiler/parse_record.h"
#include "db/compilation_controller.h"
#include <functional>
#include <lsp/error.h>
#include <map>
#include <optional>
#include <set>
#include <tuple>

namespace {

struct Fixture {
    Database       db{":memory:"};
    SymbolDatabase sdb{db};

    Fixture() { db.initSchema(); }
};

lsp::RenameParams makeParams(std::string_view path, unsigned line, unsigned col,
                              std::string_view newName)
{
    lsp::RenameParams p;
    p.textDocument.uri   = lsp::DocumentUri::fromPath(path);
    p.position.line      = line;
    p.position.character = col;
    p.newName            = newName;
    return p;
}

std::function<std::optional<std::string>(const std::string&)> textMapLookup(
    const std::map<std::string, std::string>& files)
{
    return [&files](const std::string& path) -> std::optional<std::string> {
        auto it = files.find(path);
        if (it == files.end()) return std::nullopt;
        return it->second;
    };
}

struct RealCompileFixture {
    Database              db{":memory:"};
    SymbolDatabase        sdb{db};
    CompilationController ctrl{sdb};
    std::map<std::string, std::string> files;

    RealCompileFixture() { db.initSchema(); }

    void add(const std::string& path, const std::string& text)
    {
        files[path] = text;
        ctrl.compile(path, text);
    }
};

using Edit = std::tuple<std::string, unsigned, unsigned>; // path, 0-based line, col

// Every edit's position; also checks each replaces exactly `oldLen` chars.
std::set<Edit> editPositions(const lsp::TextDocument_RenameResult& result, size_t oldLen)
{
    std::set<Edit> out;
    if (result.isNull() || !result.value().changes) return out;
    for (const auto& [uri, edits] : *result.value().changes)
        for (const auto& te : edits) {
            CHECK(te.range.end.character - te.range.start.character == oldLen);
            out.insert({std::string(uri.path()), te.range.start.line, te.range.start.character});
        }
    return out;
}

} // namespace

TEST_CASE("RenameProvider: null when cursor is not on an identifier", "[rename]")
{
    Fixture f;
    const std::string text = "  module top;";
    auto result = RenameProvider::getRename(
        makeParams("/t.sv", 0, 0, "new_name"), f.sdb, text, textMapLookup({}));
    REQUIRE(result.isNull());
}

TEST_CASE("RenameProvider: null when identifier is not a known symbol", "[rename]")
{
    Fixture f;
    const std::string text = "module unknown_sym;";
    auto result = RenameProvider::getRename(
        makeParams("/t.sv", 0, 7, "renamed"), f.sdb, text, textMapLookup({}));
    REQUIRE(result.isNull());
}

TEST_CASE("RenameProvider: throws InvalidParams for an illegal new identifier", "[rename]")
{
    Fixture f;
    const std::string text = "module top; logic data; endmodule\n";
    auto fid = f.sdb.upsertFile("/t.sv", "h");
    f.sdb.replaceSymbols(fid, {{ParseRecordKind::Signal, "data", 1, 19, "", "", 0, ""}});

    std::map<std::string, std::string> files{{"/t.sv", text}};
    CHECK_THROWS_AS(
        RenameProvider::getRename(
            makeParams("/t.sv", 0, 19, "1_not_legal"), f.sdb, text, textMapLookup(files)),
        lsp::RequestError);
}

TEST_CASE("RenameProvider: rejects a name containing invalid characters", "[rename]")
{
    Fixture f;
    const std::string text = "module top; logic data; endmodule\n";
    auto fid = f.sdb.upsertFile("/t.sv", "h");
    f.sdb.replaceSymbols(fid, {{ParseRecordKind::Signal, "data", 1, 19, "", "", 0, ""}});

    std::map<std::string, std::string> files{{"/t.sv", text}};
    CHECK_THROWS_AS(
        RenameProvider::getRename(
            makeParams("/t.sv", 0, 19, "not-legal"), f.sdb, text, textMapLookup(files)),
        lsp::RequestError);
}

TEST_CASE("RenameProvider: builds a WorkspaceEdit renaming every occurrence, "
          "including the declaration", "[rename]")
{
    Fixture f;
    const std::string text =
        "module top;\n"
        "  logic data;\n"
        "  assign data = 1;\n"
        "endmodule\n";
    auto fid = f.sdb.upsertFile("/t.sv", "h");
    f.sdb.replaceSymbols(fid, {{ParseRecordKind::Signal, "data", 2, 8, "", "", 0, ""}});

    std::map<std::string, std::string> files{{"/t.sv", text}};
    auto result = RenameProvider::getRename(
        makeParams("/t.sv", 1, 8, "value"), f.sdb, text, textMapLookup(files));
    REQUIRE_FALSE(result.isNull());

    const auto& edit = result.value();
    REQUIRE(edit.changes.has_value());
    REQUIRE(edit.changes->size() == 1);
    const auto& edits = edit.changes->begin()->second;
    REQUIRE(edits.size() == 2); // declaration + the one use
    for (const auto& te : edits)
        CHECK(te.newText == "value");
}

TEST_CASE("RenameProvider: edits span every file the DB knows about", "[rename]")
{
    Fixture f;
    const std::string declText = "module m; logic shared_sig; endmodule\n";
    const std::string useText  = "module consumer; assign x = shared_sig; endmodule\n";

    auto declFid = f.sdb.upsertFile("/decl.sv", "h1");
    f.sdb.replaceSymbols(declFid, {{ParseRecordKind::Signal, "shared_sig", 1, 16, "", "", 0, ""}});
    f.sdb.upsertFile("/use.sv", "h2");

    std::map<std::string, std::string> files{{"/decl.sv", declText}, {"/use.sv", useText}};
    auto result = RenameProvider::getRename(
        makeParams("/decl.sv", 0, 16, "renamed_sig"), f.sdb, declText, textMapLookup(files));
    REQUIRE_FALSE(result.isNull());

    const auto& edit = result.value();
    REQUIRE(edit.changes.has_value());
    CHECK(edit.changes->size() == 2); // one edit list per file
}

// Rename edits exactly what references reports (plan.md §6.30 step B): a
// same-named but unrelated declaration must be left alone -- renaming it
// too silently breaks code that never referred to the renamed symbol.
TEST_CASE("RenameProvider: leaves a same-named signal in another module untouched",
          "[rename][scoped]")
{
    RealCompileFixture f;
    f.add("/m.sv",
          "module rn_m1;\n"
          "  logic rn_clk;\n"
          "  assign rn_clk = 1'b0;\n"
          "endmodule\n"
          "module rn_m2;\n"
          "  logic rn_clk;\n"
          "  assign rn_clk = 1'b1;\n"
          "endmodule\n");

    auto result = RenameProvider::getRename(makeParams("/m.sv", 5, 8, "rn_clock"), f.sdb,
                                            f.files.at("/m.sv"), textMapLookup(f.files));
    CHECK(editPositions(result, 6) == std::set<Edit>{{"/m.sv", 5, 8}, {"/m.sv", 6, 9}});
}

// Escaped identifiers (LRM 5.6.1, plan.md §6.77 S2): `\\cpu3 ` is cpu3.
TEST_CASE("RenameProvider: `\\cpu3` and cpu3 are one name", "[rename][escaped]")
{
    RealCompileFixture f;
    f.add("/e.sv",
          "module rn_e;\n"
          "  logic \\cpu3 ;\n"
          "  assign cpu3 = 1'b0;\n"
          "  wire w = \\cpu3 ;\n"
          "endmodule\n");
    // From the plain use and from the escaped declaration: the same three
    // edits, each over `cpu3` (the `\\` stays, and `\\cpu4` is cpu4).
    for (auto [line, col] : {std::pair{2u, 9u}, std::pair{1u, 9u}}) {
        INFO(line << ":" << col);
        auto result = RenameProvider::getRename(makeParams("/e.sv", line, col, "cpu4"), f.sdb,
                                                f.files.at("/e.sv"), textMapLookup(f.files));
        CHECK(editPositions(result, 4) ==
              std::set<Edit>{{"/e.sv", 1, 9}, {"/e.sv", 2, 9}, {"/e.sv", 3, 12}});
    }
}

TEST_CASE("RenameProvider: to an escaped name writes it with the space that ends it",
          "[rename][escaped]")
{
    RealCompileFixture f;
    f.add("/e2.sv",
          "module rn_e2;\n"
          "  logic rn_s;\n"
          "  assign \\rn_s = 1'b0;\n"
          "endmodule\n");
    auto result = RenameProvider::getRename(makeParams("/e2.sv", 1, 8, "\\rn+s"), f.sdb,
                                            f.files.at("/e2.sv"), textMapLookup(f.files));
    REQUIRE_FALSE(result.isNull());
    std::set<std::tuple<unsigned, unsigned, unsigned, std::string>> edits;
    for (const auto& [uri, es] : *result.value().changes)
        for (const auto& te : es)
            edits.insert({te.range.start.line, te.range.start.character,
                          te.range.end.character - te.range.start.character, te.newText});
    // `rn_s;` -> `\\rn+s ;`; `\\rn_s =` -> `\\rn+s =` (the old `\\` replaced, the
    // space already there).
    CHECK(edits == std::set<std::tuple<unsigned, unsigned, unsigned, std::string>>{
                       {1, 8, 4, "\\rn+s "}, {2, 9, 5, "\\rn+s"}});
}

TEST_CASE("RenameProvider: a keyword is refused, with the escape that would allow it",
          "[rename][escaped]")
{
    RealCompileFixture f;
    f.add("/e3.sv", "module rn_e3;\n  logic rn_k;\nendmodule\n");
    try {
        RenameProvider::getRename(makeParams("/e3.sv", 1, 8, "logic"), f.sdb,
                                  f.files.at("/e3.sv"), textMapLookup(f.files));
        FAIL("no error");
    } catch (const lsp::RequestError& e) {
        CHECK(std::string(e.what()).find("write \\logic") != std::string::npos);
    }
    auto result = RenameProvider::getRename(makeParams("/e3.sv", 1, 8, "\\logic"), f.sdb,
                                            f.files.at("/e3.sv"), textMapLookup(f.files));
    CHECK_FALSE(result.isNull());
}

TEST_CASE("RenameProvider: renames a virtual method with its overrides and calls, not an "
          "unrelated class's same-named method",
          "[rename][scoped]")
{
    RealCompileFixture f;
    f.add("/c.sv",
          "class RnBase;\n"
          "  virtual function void rn_run(); endfunction\n"
          "endclass\n"
          "class RnDerived extends RnBase;\n"
          "  virtual function void rn_run();\n"
          "    super.rn_run();\n"
          "  endfunction\n"
          "endclass\n"
          "class RnOther;\n"
          "  function void rn_run(); endfunction\n"
          "endclass\n");
    f.add("/use.sv",
          "module rn_top;\n"
          "  RnDerived d; RnOther o;\n"
          "  initial begin\n"
          "    d.rn_run();\n"
          "    o.rn_run();\n"
          "  end\n"
          "endmodule\n");

    // Cursor on the derived override; the base declaration comes along.
    auto result = RenameProvider::getRename(makeParams("/c.sv", 4, 24, "rn_exec"), f.sdb,
                                            f.files.at("/c.sv"), textMapLookup(f.files));
    CHECK(editPositions(result, 6) == std::set<Edit>{{"/c.sv", 1, 24},
                                                     {"/c.sv", 4, 24},
                                                     {"/c.sv", 5, 10},
                                                     {"/use.sv", 3, 6}});
}

TEST_CASE("RenameProvider: renames a macro's define, uses and directive operands, not a "
          "same-named parameter",
          "[rename][scoped][macro][phase6.29]")
{
    RealCompileFixture f;
    f.add("/rm.sv",
          "`define RN_M(X) X\n"
          "module rn_mm;\n"
          "  parameter RN_M = 1;\n"
          "  int a = `RN_M(RN_M);\n"
          "`ifdef RN_M\n"
          "`endif\n"
          "endmodule\n");

    // Cursor on the use after the backtick.
    auto result = RenameProvider::getRename(makeParams("/rm.sv", 3, 11, "RN_LOG"), f.sdb,
                                            f.files.at("/rm.sv"), textMapLookup(f.files));
    CHECK(editPositions(result, 4) == std::set<Edit>{{"/rm.sv", 0, 8},
                                                     {"/rm.sv", 3, 11},
                                                     {"/rm.sv", 4, 7}});
}

TEST_CASE("RenameProvider: a constructor can't be renamed", "[rename][ctor]")
{
    RealCompileFixture f;
    f.add("/t.sv",
          "class RnCtorA;\n"
          "  function new(int a); endfunction\n"
          "endclass\n"
          "module top;\n"
          "  RnCtorA x = new(1);\n"
          "endmodule\n");
    const auto& text = f.files.at("/t.sv");
    CHECK_THROWS_AS(
        RenameProvider::getRename(makeParams("/t.sv", 1, 11, "make"), f.sdb, text,
                                  textMapLookup(f.files)),
        lsp::RequestError);
    CHECK_THROWS_AS(
        RenameProvider::getRename(makeParams("/t.sv", 4, 14, "make"), f.sdb, text,
                                  textMapLookup(f.files)),
        lsp::RequestError);
}
