#include <catch2/catch_test_macros.hpp>
#include "lsp/workspace_symbols.h"
#include "db/database.h"
#include "db/symbol_database.h"
#include "compiler/parse_record.h"
#include <algorithm>
#include <map>

namespace {

struct Fixture {
    Database       db{":memory:"};
    SymbolDatabase sdb{db};

    Fixture() { db.initSchema(); }
};

lsp::WorkspaceSymbolParams makeParams(std::string_view query) {
    lsp::WorkspaceSymbolParams p;
    p.query = query;
    return p;
}

} // namespace

TEST_CASE("WorkspaceSymbolsProvider: null when DB has no symbols", "[workspace_symbols]")
{
    Fixture f;
    auto result = WorkspaceSymbolsProvider::getWorkspaceSymbols(makeParams("adder"), f.sdb);
    REQUIRE(result.isNull());
}

TEST_CASE("WorkspaceSymbolsProvider: null when prefix matches nothing", "[workspace_symbols]")
{
    Fixture f;
    int64_t fid = f.sdb.upsertFile("/a.sv", "h");
    f.sdb.replaceSymbols(fid, {{ParseRecordKind::Module, "adder", 1, 0, "", "", 10, ""}});

    auto result = WorkspaceSymbolsProvider::getWorkspaceSymbols(makeParams("xyz"), f.sdb);
    REQUIRE(result.isNull());
}

TEST_CASE("WorkspaceSymbolsProvider: returns matching symbols by prefix", "[workspace_symbols]")
{
    Fixture f;
    int64_t fid = f.sdb.upsertFile("/a.sv", "h");
    f.sdb.replaceSymbols(fid, {
        {ParseRecordKind::Module,    "adder",   1, 0, "",      "", 10, ""},
        {ParseRecordKind::Module,    "arbiter", 20, 0, "",      "", 30, ""},
        {ParseRecordKind::Parameter, "WIDTH",    5, 4, "adder", "", 0,  "adder"},
    });

    auto result = WorkspaceSymbolsProvider::getWorkspaceSymbols(makeParams("a"), f.sdb);
    REQUIRE_FALSE(result.isNull());

    auto& syms = result.get<lsp::Array<lsp::WorkspaceSymbol>>();
    // "adder" and "arbiter" start with "a"; "WIDTH" doesn't
    REQUIRE(syms.size() == 2);
    bool foundAdder   = std::any_of(syms.begin(), syms.end(), [](const auto& s){ return s.name == "adder"; });
    bool foundArbiter = std::any_of(syms.begin(), syms.end(), [](const auto& s){ return s.name == "arbiter"; });
    CHECK(foundAdder);
    CHECK(foundArbiter);
}

TEST_CASE("WorkspaceSymbolsProvider: empty query returns all symbols", "[workspace_symbols]")
{
    Fixture f;
    int64_t fid = f.sdb.upsertFile("/b.sv", "h");
    f.sdb.replaceSymbols(fid, {
        {ParseRecordKind::Module,   "foo", 1, 0, "", "", 5, ""},
        {ParseRecordKind::Function, "bar", 7, 0, "foo", "void", 9, "foo"},
    });

    auto result = WorkspaceSymbolsProvider::getWorkspaceSymbols(makeParams(""), f.sdb);
    REQUIRE_FALSE(result.isNull());

    auto& syms = result.get<lsp::Array<lsp::WorkspaceSymbol>>();
    CHECK(syms.size() == 2);
}

TEST_CASE("WorkspaceSymbolsProvider: location points to correct file and line", "[workspace_symbols]")
{
    Fixture f;
    int64_t fid = f.sdb.upsertFile("/mod.sv", "h");
    f.sdb.replaceSymbols(fid, {{ParseRecordKind::Module, "top", 3, 7, "", "", 20, ""}});

    auto result = WorkspaceSymbolsProvider::getWorkspaceSymbols(makeParams("top"), f.sdb);
    REQUIRE_FALSE(result.isNull());

    auto& syms = result.get<lsp::Array<lsp::WorkspaceSymbol>>();
    REQUIRE(syms.size() == 1);

    // Location should be a proper Location (not a URI-only location)
    REQUIRE(std::holds_alternative<lsp::Location>(syms[0].location));
    const auto& loc = std::get<lsp::Location>(syms[0].location);
    CHECK(loc.range.start.line == 2u);      // 1-based line 3 → 0-based 2
    CHECK(loc.range.start.character == 7u);
}

TEST_CASE("WorkspaceSymbolsProvider: macros are listed by prefix as constants in `define",
          "[workspace_symbols][macro]")
{
    Fixture f;
    int64_t fid = f.sdb.upsertFile("/defs.svh", "h");
    f.sdb.replaceSymbols(fid, {{ParseRecordKind::Module, "wsm_top", 5, 7, "", "", 6, ""}});
    f.sdb.replaceMacros(fid, {svfront::MacroRecord{"wsm_LOG", "", 2, 8, "", true, {"M"}, {std::nullopt}},
                              svfront::MacroRecord{"other_M", "1", 3, 8}});

    auto result = WorkspaceSymbolsProvider::getWorkspaceSymbols(makeParams("wsm_"), f.sdb);
    REQUIRE_FALSE(result.isNull());
    const auto& syms = result.get<lsp::Array<lsp::WorkspaceSymbol>>();
    REQUIRE(syms.size() == 2);
    auto macro = std::find_if(syms.begin(), syms.end(),
                              [](const lsp::WorkspaceSymbol& s) { return s.name == "wsm_LOG"; });
    REQUIRE(macro != syms.end());
    CHECK(macro->kind == lsp::SymbolKind::Constant);
    REQUIRE(macro->containerName.has_value());
    CHECK(*macro->containerName == "`define");
    const auto& loc = std::get<lsp::Location>(macro->location);
    CHECK(std::string(loc.uri.path()) == "/defs.svh");
    CHECK(loc.range.start.line == 1u);
    CHECK(loc.range.start.character == 8u);
    CHECK(loc.range.end.character == 15u);

    // A query written the way a macro is used (`wsm_) finds only macros.
    auto ticked = WorkspaceSymbolsProvider::getWorkspaceSymbols(makeParams("`wsm_"), f.sdb);
    REQUIRE_FALSE(ticked.isNull());
    const auto& only = ticked.get<lsp::Array<lsp::WorkspaceSymbol>>();
    REQUIRE(only.size() == 1);
    CHECK(only[0].name == "wsm_LOG");
}

TEST_CASE("WorkspaceSymbolsProvider: blocks are not listed; a block local's container "
          "skips unnamed blocks", "[workspace_symbols][block]")
{
    Fixture f;
    int64_t fid = f.sdb.upsertFile("/b.sv", "h");
    f.sdb.replaceSymbols(fid, {
        {ParseRecordKind::Module, "wsb_m", 1, 7, "", "", 9, ""},
        {ParseRecordKind::Block, "wsb_blk", 2, 16, "wsb_m", "", 4, "wsb_m"},
        {ParseRecordKind::Block, "@6.10", 6, 10, "wsb_m", "", 8, "wsb_m"},
        {ParseRecordKind::Signal, "wsb_x", 7, 8, "@6.10", "", 0, "wsb_m::@6.10"},
        {ParseRecordKind::Signal, "wsb_y", 3, 8, "wsb_blk", "", 0, "wsb_m::wsb_blk"},
    });
    auto result = WorkspaceSymbolsProvider::getWorkspaceSymbols(makeParams("wsb_"), f.sdb);
    REQUIRE_FALSE(result.isNull());
    const auto& syms = result.get<lsp::Array<lsp::WorkspaceSymbol>>();
    REQUIRE(syms.size() == 3);
    std::map<std::string, std::string> container;
    for (const auto& s : syms) container[s.name] = s.containerName.value_or("");
    CHECK_FALSE(container.count("wsb_blk"));
    CHECK(container.at("wsb_x") == "wsb_m");
    CHECK(container.at("wsb_y") == "wsb_blk");
}

TEST_CASE("WorkspaceSymbolsProvider: a forward typedef isn't listed", "[workspace_symbols]")
{
    Fixture f;
    f.sdb.replaceSymbols(f.sdb.upsertFile("/fwd.sv", "h"), {
        {ParseRecordKind::Typedef, "fwd_c", 1, 14, "", "class", 0, ""},
        {ParseRecordKind::Class,   "fwd_c", 2, 6,  "", "",      2, ""},
    });
    auto result = WorkspaceSymbolsProvider::getWorkspaceSymbols(makeParams("fwd"), f.sdb);
    REQUIRE_FALSE(result.isNull());
    auto& syms = result.get<lsp::Array<lsp::WorkspaceSymbol>>();
    REQUIRE(syms.size() == 1);
    CHECK(static_cast<lsp::SymbolKind>(syms[0].kind) == lsp::SymbolKind::Class);
}
