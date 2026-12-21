#include <catch2/catch_test_macros.hpp>
#include "db/database.h"
#include "db/symbol_database.h"
#include "db/schema.h"
#include "db/compilation_controller.h"
#include "compiler/parse_record.h"
#include <algorithm>
#include <filesystem>
#include <unordered_set>

// ---------------------------------------------------------------------------
// Phase 5.3 — SymbolDatabase typed query API
// ---------------------------------------------------------------------------

namespace {
struct Fixture {
    Database      db{":memory:"};
    SymbolDatabase sdb{db};
    Fixture() { db.initSchema(); }
};
}

// ---------------------------------------------------------------------------
// File upsert / hash
// ---------------------------------------------------------------------------

TEST_CASE("upsertFile creates a new entry and returns positive id", "[db][symbol-db]") {
    Fixture f;
    auto id = f.sdb.upsertFile("/path/to/a.sv", "hash1");
    CHECK(id > 0);
}

TEST_CASE("upsertFile returns the same id for the same path", "[db][symbol-db]") {
    Fixture f;
    auto id1 = f.sdb.upsertFile("/a.sv", "hash1");
    auto id2 = f.sdb.upsertFile("/a.sv", "hash2");
    CHECK(id1 == id2);
}

TEST_CASE("getFileHash returns empty string for unknown path", "[db][symbol-db]") {
    Fixture f;
    CHECK(f.sdb.getFileHash("/nonexistent.sv").empty());
}

TEST_CASE("getFileHash returns the stored hash after upsert", "[db][symbol-db]") {
    Fixture f;
    f.sdb.upsertFile("/a.sv", "abc123");
    CHECK(f.sdb.getFileHash("/a.sv") == "abc123");
}

TEST_CASE("upsertFile updates the hash on second call", "[db][symbol-db]") {
    Fixture f;
    f.sdb.upsertFile("/a.sv", "old");
    f.sdb.upsertFile("/a.sv", "new");
    CHECK(f.sdb.getFileHash("/a.sv") == "new");
}

// ---------------------------------------------------------------------------
// Symbol storage and retrieval
// ---------------------------------------------------------------------------

TEST_CASE("replaceSymbols stores records and symbolsForFile returns them", "[db][symbol-db]") {
    Fixture f;
    auto fid = f.sdb.upsertFile("/a.sv", "h");

    std::vector<ParseRecord> recs{{ParseRecordKind::Module, "top", 1, 0, "", ""}};
    f.sdb.replaceSymbols(fid, recs);

    auto got = f.sdb.symbolsForFile("/a.sv");
    REQUIRE(got.size() == 1);
    CHECK(got[0].name == "top");
    CHECK(got[0].kind == "Module");
    CHECK(got[0].line == 1);
}

TEST_CASE("replaceSymbols replaces existing symbols", "[db][symbol-db]") {
    Fixture f;
    auto fid = f.sdb.upsertFile("/a.sv", "h");

    f.sdb.replaceSymbols(fid, {{ParseRecordKind::Module, "old", 1, 0, "", ""}});
    f.sdb.replaceSymbols(fid, {{ParseRecordKind::Module, "new", 2, 0, "", ""}});

    auto got = f.sdb.symbolsForFile("/a.sv");
    REQUIRE(got.size() == 1);
    CHECK(got[0].name == "new");
}

TEST_CASE("symbolsForFile returns empty for unknown path", "[db][symbol-db]") {
    Fixture f;
    CHECK(f.sdb.symbolsForFile("/none.sv").empty());
}

TEST_CASE("findSymbolsByName finds across files", "[db][symbol-db]") {
    Fixture f;
    auto f1 = f.sdb.upsertFile("/a.sv", "h1");
    auto f2 = f.sdb.upsertFile("/b.sv", "h2");
    f.sdb.replaceSymbols(f1, {{ParseRecordKind::Module, "clk_gen", 1, 0, "", ""}});
    f.sdb.replaceSymbols(f2, {{ParseRecordKind::Module, "clk_gen", 5, 0, "", ""}});

    auto got = f.sdb.findSymbolsByName("clk_gen");
    CHECK(got.size() == 2);
}

TEST_CASE("findSymbolsByName returns empty for unknown name", "[db][symbol-db]") {
    Fixture f;
    CHECK(f.sdb.findSymbolsByName("no_such").empty());
}

TEST_CASE("symbol parent and detail stored correctly", "[db][symbol-db]") {
    Fixture f;
    auto fid = f.sdb.upsertFile("/a.sv", "h");
    f.sdb.replaceSymbols(fid, {{ParseRecordKind::Port, "clk", 3, 0, "top", "input"}});

    auto got = f.sdb.symbolsForFile("/a.sv");
    REQUIRE(got.size() == 1);
    CHECK(got[0].parent == "top");
    CHECK(got[0].detail == "input");
}

// ---------------------------------------------------------------------------
// Diagnostics storage and retrieval
// ---------------------------------------------------------------------------

TEST_CASE("replaceDiagnostics stores errors", "[db][symbol-db]") {
    Fixture f;
    auto fid = f.sdb.upsertFile("/a.sv", "h");

    f.sdb.replaceDiagnostics(fid, {{2, 5, "syntax error"}});

    auto got = f.sdb.diagnosticsForFile("/a.sv");
    REQUIRE(got.size() == 1);
    CHECK(got[0].line    == 2);
    CHECK(got[0].col     == 5);
    CHECK(got[0].message == "syntax error");
}

TEST_CASE("replaceDiagnostics replaces previous diagnostics", "[db][symbol-db]") {
    Fixture f;
    auto fid = f.sdb.upsertFile("/a.sv", "h");

    f.sdb.replaceDiagnostics(fid, {{1, 0, "err1"}, {2, 0, "err2"}});
    f.sdb.replaceDiagnostics(fid, {{3, 0, "err3"}});

    auto got = f.sdb.diagnosticsForFile("/a.sv");
    REQUIRE(got.size() == 1);
    CHECK(got[0].message == "err3");
}

TEST_CASE("diagnosticsForFile returns empty for clean file", "[db][symbol-db]") {
    Fixture f;
    auto fid = f.sdb.upsertFile("/a.sv", "h");
    f.sdb.replaceDiagnostics(fid, {});
    CHECK(f.sdb.diagnosticsForFile("/a.sv").empty());
}

TEST_CASE("diagnosticsForFile returns empty for unknown path", "[db][symbol-db]") {
    Fixture f;
    CHECK(f.sdb.diagnosticsForFile("/none.sv").empty());
}

// ---------------------------------------------------------------------------
// Package imports
// ---------------------------------------------------------------------------

TEST_CASE("replaceImports stores wildcard import", "[db][symbol-db][import]") {
    Fixture f;
    auto fid = f.sdb.upsertFile("/a.sv", "h");
    f.sdb.replaceImports(fid, {{"util_pkg", "*"}});
    // Verify indirectly via findSymbolsVisibleAt: after storing a symbol in
    // util_pkg, it should appear in completion for /a.sv.
    auto pkgFid = f.sdb.upsertFile("/util_pkg.sv", "h");
    f.sdb.replaceSymbols(pkgFid, {
        {ParseRecordKind::Class, "MyClass", 2, 0, "util_pkg", "", 5, "util_pkg"}
    });
    // Module in a.sv so scopeAtPosition can return a scope for line 10.
    f.sdb.replaceSymbols(fid, {
        {ParseRecordKind::Module, "top", 1, 0, "", "", 20, ""}
    });
    auto visible = f.sdb.findSymbolsVisibleAt("/a.sv", {10, 0});
    auto it = std::find_if(visible.begin(), visible.end(),
                           [](const SymbolRow& r){ return r.name == "MyClass"; });
    CHECK(it != visible.end());
}

TEST_CASE("replaceImports: wildcard import excludes other package symbols",
          "[db][symbol-db][import]") {
    Fixture f;
    auto fid = f.sdb.upsertFile("/a.sv", "h");
    // Import only pkg_a::*, not pkg_b
    f.sdb.replaceImports(fid, {{"pkg_a", "*"}});

    auto fidA = f.sdb.upsertFile("/pkg_a.sv", "h");
    f.sdb.replaceSymbols(fidA, {
        {ParseRecordKind::Class, "Alpha", 2, 0, "pkg_a", "", 5, "pkg_a"}
    });
    auto fidB = f.sdb.upsertFile("/pkg_b.sv", "h");
    f.sdb.replaceSymbols(fidB, {
        {ParseRecordKind::Class, "Beta", 2, 0, "pkg_b", "", 5, "pkg_b"}
    });
    f.sdb.replaceSymbols(fid, {
        {ParseRecordKind::Module, "top", 1, 0, "", "", 20, ""}
    });

    auto visible = f.sdb.findSymbolsVisibleAt("/a.sv", {10, 0});
    auto hasAlpha = std::any_of(visible.begin(), visible.end(),
                                [](const SymbolRow& r){ return r.name == "Alpha"; });
    auto hasBeta  = std::any_of(visible.begin(), visible.end(),
                                [](const SymbolRow& r){ return r.name == "Beta"; });
    CHECK(hasAlpha);
    CHECK_FALSE(hasBeta);
}

TEST_CASE("replaceImports: specific import makes only that symbol visible",
          "[db][symbol-db][import]") {
    Fixture f;
    auto fid = f.sdb.upsertFile("/a.sv", "h");
    // Specific import: only Foo, not Bar
    f.sdb.replaceImports(fid, {{"util_pkg", "Foo"}});

    auto pkgFid = f.sdb.upsertFile("/util_pkg.sv", "h");
    f.sdb.replaceSymbols(pkgFid, {
        {ParseRecordKind::Class, "Foo", 2, 0, "util_pkg", "", 4, "util_pkg"},
        {ParseRecordKind::Class, "Bar", 5, 0, "util_pkg", "", 7, "util_pkg"}
    });
    f.sdb.replaceSymbols(fid, {
        {ParseRecordKind::Module, "top", 1, 0, "", "", 20, ""}
    });

    auto visible = f.sdb.findSymbolsVisibleAt("/a.sv", {10, 0});
    auto hasFoo = std::any_of(visible.begin(), visible.end(),
                              [](const SymbolRow& r){ return r.name == "Foo"; });
    auto hasBar = std::any_of(visible.begin(), visible.end(),
                              [](const SymbolRow& r){ return r.name == "Bar"; });
    CHECK(hasFoo);
    CHECK_FALSE(hasBar);
}

// plan.md §6.30 step 1: a wildcard-imported package declared in the *same*
// file as the importer. Part 1 of findSymbolsVisibleAt only covers the
// cursor's own scope chain, and Part 2 used to exclude the cursor's own file
// for every cross-file scope, wildcard packages included -- so these rows
// were reachable by neither arm.
TEST_CASE("findSymbolsVisibleAt: wildcard import of a package declared in the same file",
          "[db][symbol-db][import]") {
    Fixture f;
    auto fid = f.sdb.upsertFile("/a.sv", "h");
    f.sdb.replaceImports(fid, {{"same_pkg", "*"}});
    f.sdb.replaceSymbols(fid, {
        {ParseRecordKind::Package, "same_pkg", 1, 8, "", "", 3, ""},
        {ParseRecordKind::Class,   "SameCls",  2, 8, "same_pkg", "same_pkg", 2, "same_pkg"},
        {ParseRecordKind::Module,  "top",      5, 7, "", "", 9, ""},
    });

    auto visible = f.sdb.findSymbolsVisibleAt("/a.sv", {7, 0});
    auto n = std::count_if(visible.begin(), visible.end(),
                           [](const SymbolRow& r){ return r.name == "SameCls"; });
    CHECK(n == 1);
}

TEST_CASE("findSymbolsVisibleAt: same-file wildcard import still excludes other packages",
          "[db][symbol-db][import]") {
    Fixture f;
    auto fid = f.sdb.upsertFile("/a.sv", "h");
    f.sdb.replaceImports(fid, {{"pkg_a", "*"}});
    f.sdb.replaceSymbols(fid, {
        {ParseRecordKind::Package, "pkg_a", 1, 8, "", "", 3, ""},
        {ParseRecordKind::Class,   "Alpha", 2, 8, "pkg_a", "pkg_a", 2, "pkg_a"},
        {ParseRecordKind::Package, "pkg_b", 4, 8, "", "", 6, ""},
        {ParseRecordKind::Class,   "Beta",  5, 8, "pkg_b", "pkg_b", 5, "pkg_b"},
        {ParseRecordKind::Module,  "top",   8, 7, "", "", 12, ""},
    });

    auto visible = f.sdb.findSymbolsVisibleAt("/a.sv", {10, 0});
    auto has = [&](const char* name) {
        return std::any_of(visible.begin(), visible.end(),
                           [&](const SymbolRow& r){ return r.name == name; });
    };
    CHECK(has("Alpha"));
    CHECK_FALSE(has("Beta"));
}

TEST_CASE("findSymbolsVisibleAt: a cursor inside a package that is also wildcard-imported by "
          "its own file sees each member once, not twice",
          "[db][symbol-db][import]") {
    Fixture f;
    auto fid = f.sdb.upsertFile("/a.sv", "h");
    f.sdb.replaceImports(fid, {{"self_pkg", "*"}});
    f.sdb.replaceSymbols(fid, {
        {ParseRecordKind::Package, "self_pkg", 1, 8, "", "", 6, ""},
        {ParseRecordKind::Class,   "SelfCls",  2, 8, "self_pkg", "self_pkg", 2, "self_pkg"},
    });

    // Line 4 is inside self_pkg: SelfCls is reachable both through the
    // local scope chain (Part 1) and through the wildcard import.
    auto visible = f.sdb.findSymbolsVisibleAt("/a.sv", {4, 0});
    auto n = std::count_if(visible.begin(), visible.end(),
                           [](const SymbolRow& r){ return r.name == "SelfCls"; });
    CHECK(n == 1);
}

TEST_CASE("replaceImports replaces previous imports", "[db][symbol-db][import]") {
    Fixture f;
    auto fid    = f.sdb.upsertFile("/a.sv", "h");
    auto pkgFid = f.sdb.upsertFile("/pkg.sv", "h");
    f.sdb.replaceSymbols(pkgFid, {
        {ParseRecordKind::Class, "C", 2, 0, "pkg", "", 4, "pkg"}
    });
    f.sdb.replaceSymbols(fid, {
        {ParseRecordKind::Module, "top", 1, 0, "", "", 20, ""}
    });

    // Store wildcard import then replace with empty.
    f.sdb.replaceImports(fid, {{"pkg", "*"}});
    f.sdb.replaceImports(fid, {});

    auto visible = f.sdb.findSymbolsVisibleAt("/a.sv", {10, 0});
    auto hasC = std::any_of(visible.begin(), visible.end(),
                            [](const SymbolRow& r){ return r.name == "C"; });
    CHECK_FALSE(hasC);
}

// ---------------------------------------------------------------------------
// Package exports — transitive visibility
// ---------------------------------------------------------------------------

TEST_CASE("plain import is not transitive: second-level import stays hidden",
          "[db][symbol-db][import][export]") {
    Fixture f;
    // a.sv imports pkg_a::* only.
    auto fid = f.sdb.upsertFile("/a.sv", "h");
    f.sdb.replaceImports(fid, {{"pkg_a", "*"}});

    // pkg_a itself plainly imports pkg_b::* — no export, so this must not leak.
    auto fidA = f.sdb.upsertFile("/pkg_a.sv", "h");
    f.sdb.replaceSymbols(fidA, {
        {ParseRecordKind::Package, "pkg_a", 1, 0, "", "", 10, ""},
        {ParseRecordKind::Class,   "Alpha", 2, 0, "pkg_a", "", 5, "pkg_a"}
    });
    f.sdb.replaceImports(fidA, {{"pkg_b", "*"}});

    auto fidB = f.sdb.upsertFile("/pkg_b.sv", "h");
    f.sdb.replaceSymbols(fidB, {
        {ParseRecordKind::Package, "pkg_b", 1, 0, "", "", 10, ""},
        {ParseRecordKind::Class,   "Beta",  2, 0, "pkg_b", "", 5, "pkg_b"}
    });

    f.sdb.replaceSymbols(fid, {
        {ParseRecordKind::Module, "top", 1, 0, "", "", 20, ""}
    });

    auto visible = f.sdb.findSymbolsVisibleAt("/a.sv", {10, 0});
    auto hasAlpha = std::any_of(visible.begin(), visible.end(),
                                [](const SymbolRow& r){ return r.name == "Alpha"; });
    auto hasBeta  = std::any_of(visible.begin(), visible.end(),
                                [](const SymbolRow& r){ return r.name == "Beta"; });
    CHECK(hasAlpha);      // the immediately imported scope is visible
    CHECK_FALSE(hasBeta); // its own (non-exported) import is not
}

TEST_CASE("export re-exports a wildcard-imported package transitively",
          "[db][symbol-db][import][export]") {
    Fixture f;
    // base_pkg declares Alpha.
    auto fidBase = f.sdb.upsertFile("/base_pkg.sv", "h");
    f.sdb.replaceSymbols(fidBase, {
        {ParseRecordKind::Package, "base_pkg", 1, 0, "", "", 10, ""},
        {ParseRecordKind::Class,   "Alpha",    2, 0, "base_pkg", "", 5, "base_pkg"}
    });

    // middle_pkg declares Beta, imports base_pkg::*, and re-exports it.
    auto fidMiddle = f.sdb.upsertFile("/middle_pkg.sv", "h");
    f.sdb.replaceSymbols(fidMiddle, {
        {ParseRecordKind::Package, "middle_pkg", 1, 0, "", "", 10, ""},
        {ParseRecordKind::Class,   "Beta",       2, 0, "middle_pkg", "", 5, "middle_pkg"}
    });
    f.sdb.replaceImports(fidMiddle, {
        {"base_pkg", "*", 0, "", false}, // import base_pkg::*;
        {"base_pkg", "*", 0, "", true}   // export base_pkg::*;
    });

    // a.sv imports middle_pkg::* only — never mentions base_pkg.
    auto fid = f.sdb.upsertFile("/a.sv", "h");
    f.sdb.replaceImports(fid, {{"middle_pkg", "*"}});
    f.sdb.replaceSymbols(fid, {
        {ParseRecordKind::Module, "top", 1, 0, "", "", 20, ""}
    });

    auto visible = f.sdb.findSymbolsVisibleAt("/a.sv", {10, 0});
    auto hasBeta  = std::any_of(visible.begin(), visible.end(),
                                [](const SymbolRow& r){ return r.name == "Beta"; });
    auto hasAlpha = std::any_of(visible.begin(), visible.end(),
                                [](const SymbolRow& r){ return r.name == "Alpha"; });
    CHECK(hasBeta);   // middle_pkg's own symbol
    CHECK(hasAlpha);  // re-exported from base_pkg via export base_pkg::*
}

TEST_CASE("export of a specific symbol re-exports only that item",
          "[db][symbol-db][import][export]") {
    Fixture f;
    auto fidBase = f.sdb.upsertFile("/base_pkg.sv", "h");
    f.sdb.replaceSymbols(fidBase, {
        {ParseRecordKind::Package, "base_pkg", 1, 0, "", "", 10, ""},
        {ParseRecordKind::Class,   "Foo", 2, 0, "base_pkg", "", 4, "base_pkg"},
        {ParseRecordKind::Class,   "Bar", 5, 0, "base_pkg", "", 7, "base_pkg"}
    });

    auto fidMiddle = f.sdb.upsertFile("/middle_pkg.sv", "h");
    f.sdb.replaceSymbols(fidMiddle, {
        {ParseRecordKind::Package, "middle_pkg", 1, 0, "", "", 10, ""}
    });
    f.sdb.replaceImports(fidMiddle, {
        {"base_pkg", "Foo", 0, "", false}, // import base_pkg::Foo;
        {"base_pkg", "Foo", 0, "", true}   // export base_pkg::Foo;
    });

    auto fid = f.sdb.upsertFile("/a.sv", "h");
    f.sdb.replaceImports(fid, {{"middle_pkg", "*"}});
    f.sdb.replaceSymbols(fid, {
        {ParseRecordKind::Module, "top", 1, 0, "", "", 20, ""}
    });

    auto visible = f.sdb.findSymbolsVisibleAt("/a.sv", {10, 0});
    auto hasFoo = std::any_of(visible.begin(), visible.end(),
                              [](const SymbolRow& r){ return r.name == "Foo"; });
    auto hasBar = std::any_of(visible.begin(), visible.end(),
                              [](const SymbolRow& r){ return r.name == "Bar"; });
    CHECK(hasFoo);
    CHECK_FALSE(hasBar);
}

TEST_CASE("a specific import of a re-exported name resolves to its declaring package",
          "[db][symbol-db][import][export]") {
    Fixture f;
    auto fidBase = f.sdb.upsertFile("/base_pkg.sv", "h");
    f.sdb.replaceSymbols(fidBase, {
        {ParseRecordKind::Package, "base_pkg", 1, 0, "", "", 10, ""},
        {ParseRecordKind::Class,   "Foo", 2, 0, "base_pkg", "", 4, "base_pkg"},
        {ParseRecordKind::Class,   "Bar", 5, 0, "base_pkg", "", 7, "base_pkg"}
    });

    // middle_pkg re-exports only Foo, by name; all_pkg everything, by wildcard.
    auto fidMiddle = f.sdb.upsertFile("/middle_pkg.sv", "h");
    f.sdb.replaceSymbols(fidMiddle, {
        {ParseRecordKind::Package, "middle_pkg", 1, 0, "", "", 10, ""}
    });
    f.sdb.replaceImports(fidMiddle, {
        {"base_pkg", "Foo", 0, "", false}, // import base_pkg::Foo;
        {"base_pkg", "Foo", 0, "", true}   // export base_pkg::Foo;
    });
    auto fidAll = f.sdb.upsertFile("/all_pkg.sv", "h");
    f.sdb.replaceSymbols(fidAll, {
        {ParseRecordKind::Package, "all_pkg", 1, 0, "", "", 10, ""}
    });
    f.sdb.replaceImports(fidAll, {
        {"base_pkg", "*", 0, "", false}, // import base_pkg::*;
        {"base_pkg", "*", 0, "", true}   // export base_pkg::*;
    });

    // a.sv: import middle_pkg::Foo; import middle_pkg::Bar; (Bar not exported)
    auto fid = f.sdb.upsertFile("/a.sv", "h");
    f.sdb.replaceImports(fid, {{"middle_pkg", "Foo"}, {"middle_pkg", "Bar"}});
    f.sdb.replaceSymbols(fid, {
        {ParseRecordKind::Module, "top", 1, 0, "", "", 20, ""}
    });
    auto has = [](const std::vector<SymbolRow>& v, const char* n) {
        return std::any_of(v.begin(), v.end(), [&](const SymbolRow& r){ return r.name == n; });
    };
    auto visible = f.sdb.findSymbolsVisibleAt("/a.sv", {10, 0});
    CHECK(has(visible, "Foo"));       // middle_pkg exports base_pkg::Foo
    CHECK_FALSE(has(visible, "Bar")); // ... but not Bar

    // a.sv: import all_pkg::Bar; -- exported through all_pkg's wildcard.
    f.sdb.replaceImports(fid, {{"all_pkg", "Bar"}});
    visible = f.sdb.findSymbolsVisibleAt("/a.sv", {10, 0});
    CHECK(has(visible, "Bar"));
    CHECK_FALSE(has(visible, "Foo")); // only the imported name
}

// ---------------------------------------------------------------------------
// Instantiations
// ---------------------------------------------------------------------------

TEST_CASE("replaceInstantiations stores records", "[db][symbol-db][instantiation]") {
    Fixture f;
    auto fid = f.sdb.upsertFile("/top.sv", "h");
    f.sdb.replaceInstantiations(fid, {{"sub", "u0", 3, ""}});

    // Indirect check via unresolvedInstantiatedTypeNames: with no "sub" symbol
    // declared anywhere, it must show up as unresolved.
    auto unresolved = f.sdb.unresolvedInstantiatedTypeNames();
    CHECK(std::find(unresolved.begin(), unresolved.end(), "sub") != unresolved.end());
}

TEST_CASE("replaceInstantiations replaces previous instantiations",
          "[db][symbol-db][instantiation]") {
    Fixture f;
    auto fid = f.sdb.upsertFile("/top.sv", "h");
    f.sdb.replaceInstantiations(fid, {{"old_sub", "u0", 3, ""}});
    f.sdb.replaceInstantiations(fid, {{"new_sub", "u0", 3, ""}});

    auto unresolved = f.sdb.unresolvedInstantiatedTypeNames();
    CHECK(std::find(unresolved.begin(), unresolved.end(), "old_sub") == unresolved.end());
    CHECK(std::find(unresolved.begin(), unresolved.end(), "new_sub") != unresolved.end());
}

TEST_CASE("unresolvedInstantiatedTypeNames excludes declared-and-instantiated names",
          "[db][symbol-db][instantiation]") {
    Fixture f;
    auto fidTop = f.sdb.upsertFile("/top.sv", "h");
    auto fidSub = f.sdb.upsertFile("/sub.sv", "h");
    f.sdb.replaceSymbols(fidSub, {
        {ParseRecordKind::Module, "sub", 1, 0, "", "", 5, ""}
    });
    f.sdb.replaceInstantiations(fidTop, {{"sub", "u0", 3, ""}});

    auto unresolved = f.sdb.unresolvedInstantiatedTypeNames();
    CHECK(std::find(unresolved.begin(), unresolved.end(), "sub") == unresolved.end());
}

TEST_CASE("unresolvedInstantiatedTypeNames excludes names declared in a different file",
          "[db][symbol-db][instantiation]") {
    Fixture f;
    auto fidTop = f.sdb.upsertFile("/top.sv", "h");
    auto fidLib = f.sdb.upsertFile("/lib/sub.sv", "h");
    f.sdb.replaceSymbols(fidLib, {
        {ParseRecordKind::Interface, "bus_if", 1, 0, "", "", 5, ""}
    });
    f.sdb.replaceInstantiations(fidTop, {{"bus_if", "u_bus", 4, ""}});

    auto unresolved = f.sdb.unresolvedInstantiatedTypeNames();
    CHECK(std::find(unresolved.begin(), unresolved.end(), "bus_if") == unresolved.end());
}

TEST_CASE("appendDiagnostics adds without deleting existing diagnostics",
          "[db][symbol-db][instantiation]") {
    Fixture f;
    auto fid = f.sdb.upsertFile("/top.sv", "h");
    f.sdb.replaceDiagnostics(fid, {{1, 0, "existing error"}});
    f.sdb.appendDiagnostics(fid, {{3, 0, "unresolved instantiation of 'sub'"}});

    auto diags = f.sdb.diagnosticsForFile("/top.sv");
    REQUIRE(diags.size() == 2);
    auto hasExisting = std::any_of(diags.begin(), diags.end(),
                                   [](const DiagnosticRow& d){ return d.message == "existing error"; });
    auto hasNew = std::any_of(diags.begin(), diags.end(),
                              [](const DiagnosticRow& d){ return d.message.find("unresolved") != std::string::npos; });
    CHECK(hasExisting);
    CHECK(hasNew);
}

// ---------------------------------------------------------------------------
// scopeKindAtPosition (keyword-completion context, plan.md §6.9)
// ---------------------------------------------------------------------------

TEST_CASE("scopeKindAtPosition returns empty string outside any tracked scope",
          "[db][symbol-db][scope-kind]") {
    Fixture f;
    f.sdb.replaceSymbols(f.sdb.upsertFile("/a.sv", "h"), {
        {ParseRecordKind::Module, "top", 5, 0, "", "", 10, ""}
    });
    CHECK(f.sdb.scopeKindAtPosition("/a.sv", {1, 0}) == "");   // before the module
    CHECK(f.sdb.scopeKindAtPosition("/a.sv", {20, 0}) == "");  // after the module
}

TEST_CASE("scopeKindAtPosition returns the innermost enclosing kind",
          "[db][symbol-db][scope-kind]") {
    Fixture f;
    f.sdb.replaceSymbols(f.sdb.upsertFile("/a.sv", "h"), {
        {ParseRecordKind::Module,   "top",  1, 0,     "",    "", 20, ""},
        {ParseRecordKind::Class,    "Cls",  5, 0,     "top", "", 15, "top"},
        {ParseRecordKind::Function, "meth", 8, 0,     "Cls", "", 12, "top::Cls"},
    });
    CHECK(f.sdb.scopeKindAtPosition("/a.sv", {3, 0})  == "Module");
    CHECK(f.sdb.scopeKindAtPosition("/a.sv", {6, 0})  == "Class");
    CHECK(f.sdb.scopeKindAtPosition("/a.sv", {10, 0}) == "Function");
}

// ---------------------------------------------------------------------------
// enclosingClassNameAt (this/super resolution, plan.md §6.14)
// ---------------------------------------------------------------------------

TEST_CASE("enclosingClassNameAt finds the class directly containing a position",
          "[db][symbol-db][chain]") {
    Fixture f;
    f.sdb.replaceSymbols(f.sdb.upsertFile("/a.sv", "h"), {
        {ParseRecordKind::Module, "top", 1, 0, "",    "", 20, ""},
        {ParseRecordKind::Class,  "Cls", 5, 0, "top", "", 15, "top"},
    });
    CHECK(f.sdb.enclosingClassNameAt("/a.sv", {6, 0}) == "Cls");
}

TEST_CASE("enclosingClassNameAt finds the enclosing class even nested inside one of its methods",
          "[db][symbol-db][chain]") {
    Fixture f;
    f.sdb.replaceSymbols(f.sdb.upsertFile("/a.sv", "h"), {
        {ParseRecordKind::Module,   "top",  1, 0, "",    "",        20, ""},
        {ParseRecordKind::Class,    "Cls",  5, 0, "top", "",        15, "top"},
        {ParseRecordKind::Function, "meth", 8, 0, "Cls", "void",    12, "top::Cls"},
    });
    // Line 10 is inside meth's body -- scopeKindAtPosition would report
    // "Function" there, but enclosingClassNameAt must still find "Cls".
    CHECK(f.sdb.enclosingClassNameAt("/a.sv", {10, 0}) == "Cls");
}

TEST_CASE("enclosingClassNameAt returns empty string outside any class",
          "[db][symbol-db][chain]") {
    Fixture f;
    f.sdb.replaceSymbols(f.sdb.upsertFile("/a.sv", "h"), {
        {ParseRecordKind::Module, "top", 1, 0, "", "", 20, ""},
    });
    CHECK(f.sdb.enclosingClassNameAt("/a.sv", {2, 0}) == "");
}

TEST_CASE("enclosingClassNameAt finds the class of an out-of-class method body",
          "[db][symbol-db][chain][outofclass]") {
    // plan.md §6.30 step D: `function void C::m(); ... endfunction` after
    // `endclass` is recorded in scope "p::C" -- outside the class's own line
    // range, so only the scope chain says which class it belongs to.
    Fixture f;
    f.sdb.replaceSymbols(f.sdb.upsertFile("/a.sv", "h"), {
        {ParseRecordKind::Package,  "p", 1, 8, "",  "",     20, ""},
        {ParseRecordKind::Class,    "C", 2, 8, "p", "",      4, "p"},
        {ParseRecordKind::Function, "m", 3, 25, "C", "void", 0, "p::C"},
        {ParseRecordKind::Function, "m", 6, 22, "C", "void", 9, "p::C"},
    });
    CHECK(f.sdb.enclosingClassNameAt("/a.sv", {7, 0}) == "C");
    CHECK(f.sdb.enclosingClassNameAt("/a.sv", {12, 0}) == "");
}

TEST_CASE("enclosingClassScopesAt lists the qualified enclosing classes, innermost first",
          "[db][symbol-db][chain][access]") {
    Fixture f;
    f.sdb.replaceSymbols(f.sdb.upsertFile("/a.sv", "h"), {
        {ParseRecordKind::Package,  "p",     1, 8,  "",      "",     30, ""},
        {ParseRecordKind::Class,    "Outer", 2, 8,  "p",     "",     12, "p"},
        {ParseRecordKind::Class,    "Inner", 4, 10, "Outer", "",     10, "p::Outer"},
        {ParseRecordKind::Function, "f",     5, 20, "Inner", "void",  8, "p::Outer::Inner"},
        {ParseRecordKind::Function, "m",     3, 25, "Outer", "void",  0, "p::Outer"},
        {ParseRecordKind::Function, "m",    14, 22, "Outer", "void", 16, "p::Outer"},
        // A non-class scope named like a class one level up isn't a class.
        {ParseRecordKind::Function, "g",    20, 15, "p",     "void", 22, "p"},
    });
    using V = std::vector<std::string>;
    CHECK(f.sdb.enclosingClassScopesAt("/a.sv", {6, 0}) == V{"p::Outer::Inner", "p::Outer"});
    CHECK(f.sdb.enclosingClassScopesAt("/a.sv", {4, 10}) == V{"p::Outer::Inner", "p::Outer"});
    // Before the class's name on its own line is still outside it.
    CHECK(f.sdb.enclosingClassScopesAt("/a.sv", {4, 0}) == V{"p::Outer"});
    CHECK(f.sdb.enclosingClassScopesAt("/a.sv", {11, 0}) == V{"p::Outer"});
    CHECK(f.sdb.enclosingClassScopesAt("/a.sv", {15, 0}) == V{"p::Outer"}); // out-of-class body
    CHECK(f.sdb.enclosingClassScopesAt("/a.sv", {21, 0}).empty());
    CHECK(f.sdb.enclosingClassScopesAt("/a.sv", {40, 0}).empty());
}

TEST_CASE("portsOf lists one declaration's ports in order when a prototype and its body share "
          "the scope",
          "[db][symbol-db][ports][outofclass]") {
    Fixture f;
    f.sdb.replaceSymbols(f.sdb.upsertFile("/a.sv", "h"), {
        {ParseRecordKind::Class,    "C", 1, 6, "",  "",       3, ""},
        {ParseRecordKind::Function, "m", 2, 23, "C", "void",   0, "C"},
        {ParseRecordKind::Port,     "a", 2, 29, "m", "int",    0, "C::m"},
        {ParseRecordKind::Port,     "b", 2, 36, "m", std::string("int") + PARAM_DEFAULT_VALUE_SEP + " = 1", 0, "C::m"},
        {ParseRecordKind::Function, "m", 4, 17, "C", "void",   6, "C"},
        {ParseRecordKind::Port,     "a", 4, 23, "C::m", "int", 0, "C::m"},
        {ParseRecordKind::Port,     "b", 4, 30, "C::m", "int", 0, "C::m"},
        {ParseRecordKind::Signal,   "t", 5, 8, "C::m", "",     0, "C::m"},
    });
    const auto ports = f.sdb.portsOf("C::m");
    REQUIRE(ports.size() == 2);
    CHECK(ports[0].name == "a");
    CHECK(ports[0].line == 2);
    CHECK(ports[1].name == "b");
    CHECK(ports[1].line == 2);
    CHECK(f.sdb.portsOf("C::nope").empty());
}

TEST_CASE("portsOfScopes answers many scopes at once, as portsOf does for each",
          "[db][symbol-db][ports][phase6.46]") {
    Fixture f;
    f.sdb.replaceSymbols(f.sdb.upsertFile("/a.sv", "h"), {
        {ParseRecordKind::Class,    "C", 1, 6, "",  "",       9, ""},
        {ParseRecordKind::Function, "m", 2, 23, "C", "void",   0, "C"},
        {ParseRecordKind::Port,     "a", 2, 29, "m", "int",    0, "C::m"},
        {ParseRecordKind::Port,     "b", 2, 36, "m", "int",    0, "C::m"},
        {ParseRecordKind::Task,     "t", 3, 7,  "C", "",       5, "C"},
        {ParseRecordKind::Port,     "p", 3, 14, "t", "input bit", 0, "C::t"},
        {ParseRecordKind::Function, "n", 6, 16, "C", "int",    7, "C"},
        {ParseRecordKind::Function, "m", 10, 17, "C", "void", 12, "C"},
        {ParseRecordKind::Port,     "a", 10, 23, "C::m", "int", 0, "C::m"},
        {ParseRecordKind::Port,     "b", 10, 30, "C::m", "int", 0, "C::m"},
    });
    const auto all = f.sdb.portsOfScopes({"C::m", "C::t", "C::n", "C::m", "C::nope"});
    for (const std::string scope : {"C::m", "C::t", "C::n", "C::nope"}) {
        const auto one = f.sdb.portsOf(scope);
        const auto it = all.find(scope);
        if (one.empty()) {
            CHECK(it == all.end());
            continue;
        }
        REQUIRE(it != all.end());
        REQUIRE(it->second.size() == one.size());
        for (size_t i = 0; i < one.size(); ++i) {
            CHECK(it->second[i].name == one[i].name);
            CHECK(it->second[i].line == one[i].line);
        }
    }
    CHECK(all.at("C::m").size() == 2);
    CHECK(all.at("C::t").size() == 1);
    CHECK(f.sdb.portsOfScopes({}).empty());
}

TEST_CASE("portsOfScopes splits a long scope list into chunks", "[db][symbol-db][ports][phase6.46]") {
    Fixture f;
    std::vector<ParseRecord> recs;
    std::vector<std::string> scopes;
    for (int i = 0; i < 2000; ++i) {
        const std::string fn = "f" + std::to_string(i);
        recs.push_back({ParseRecordKind::Function, fn, i + 1, 9, "", "int", 0, ""});
        recs.push_back({ParseRecordKind::Port, "x", i + 1, 20, fn, "int", 0, fn});
        scopes.push_back(fn);
    }
    f.sdb.replaceSymbols(f.sdb.upsertFile("/many.sv", "h"), recs);
    const auto all = f.sdb.portsOfScopes(scopes);
    CHECK(all.size() == 2000);
    CHECK(all.at("f1999").at(0).name == "x");
}

// ---------------------------------------------------------------------------
// baseClassChain (plan.md §6.26 -- scope/type-aware
// method-call resolution, fixing the false positives §6.23's own
// UVM-corpus probe surfaced)
// ---------------------------------------------------------------------------

TEST_CASE("baseClassChain walks two extends levels outward", "[db][symbol-db][chain]") {
    Fixture f;
    f.sdb.replaceSymbols(f.sdb.upsertFile("/a.sv", "h"), {
        {ParseRecordKind::Class, "Base",    1, 0, "", "",     5,  ""},
        {ParseRecordKind::Class, "Derived", 10, 0, "", "Base", 15, ""},
    });
    auto chain = f.sdb.baseClassChain("Derived", "/a.sv");
    REQUIRE(chain.size() == 2);
    CHECK(chain[0] == "Derived");
    CHECK(chain[1] == "Base");
}

TEST_CASE("baseClassChain returns empty for a name that isn't a known class",
          "[db][symbol-db][chain]") {
    Fixture f;
    f.sdb.replaceSymbols(f.sdb.upsertFile("/a.sv", "h"), {
        {ParseRecordKind::Class, "Base", 1, 0, "", "", 5, ""},
    });
    CHECK(f.sdb.baseClassChain("type_id", "/a.sv").empty());
}

TEST_CASE("baseClassChain stops on a cycle rather than looping forever",
          "[db][symbol-db][chain]") {
    Fixture f;
    f.sdb.replaceSymbols(f.sdb.upsertFile("/a.sv", "h"), {
        {ParseRecordKind::Class, "ClassX", 1,  0, "", "ClassY", 5,  ""},
        {ParseRecordKind::Class, "ClassY", 10, 0, "", "ClassX", 15, ""},
    });
    auto chain = f.sdb.baseClassChain("ClassX", "/a.sv");
    REQUIRE(chain.size() == 2);
    CHECK(chain[0] == "ClassX");
    CHECK(chain[1] == "ClassY");
}

// ---------------------------------------------------------------------------
// setLibraryIncludeDirs / libraryIncludeDirs (plan.md §6.19 piece 4 --
// baking a library DB's own build-time includeDirs into the DB file itself)
// ---------------------------------------------------------------------------

TEST_CASE("libraryIncludeDirs is empty before setLibraryIncludeDirs is ever called",
          "[db][symbol-db][library-include-dirs]") {
    Fixture f;
    CHECK(f.sdb.libraryIncludeDirs().empty());
}

TEST_CASE("setLibraryIncludeDirs then libraryIncludeDirs round-trips in order",
          "[db][symbol-db][library-include-dirs]") {
    Fixture f;
    f.sdb.setLibraryIncludeDirs({"/a/dir", "/b/dir", "/c/dir"});
    CHECK(f.sdb.libraryIncludeDirs() == std::vector<std::string>{"/a/dir", "/b/dir", "/c/dir"});
}

TEST_CASE("setLibraryIncludeDirs overwrites whatever was stored before",
          "[db][symbol-db][library-include-dirs]") {
    Fixture f;
    f.sdb.setLibraryIncludeDirs({"/old/dir"});
    f.sdb.setLibraryIncludeDirs({"/new/dir1", "/new/dir2"});
    CHECK(f.sdb.libraryIncludeDirs() == std::vector<std::string>{"/new/dir1", "/new/dir2"});
}

TEST_CASE("setLibraryIncludeDirs with an empty list clears any previously stored dirs",
          "[db][symbol-db][library-include-dirs]") {
    Fixture f;
    f.sdb.setLibraryIncludeDirs({"/old/dir"});
    f.sdb.setLibraryIncludeDirs({});
    CHECK(f.sdb.libraryIncludeDirs().empty());
}

TEST_CASE("libraryIncludeDirs returns empty, not throws, on a DB predating this feature",
          "[db][symbol-db][library-include-dirs]") {
    // Simulates a library DB built before schema v6 added this table --
    // must be treated as "no includeDirs to contribute," not an error, so a
    // project referencing an older prebuilt DB keeps working exactly as it
    // did before this feature existed.
    Fixture f;
    f.db.execute("DROP TABLE library_include_dirs");
    CHECK(f.sdb.libraryIncludeDirs().empty());
}

// ---------------------------------------------------------------------------
// setBuiltByVersion / builtByVersion / resetAllFiles (stale-cache guard: a
// library DB records which svlsp build produced it, so LibraryDbBuilder::
// build can detect a different binary and force a full rebuild instead of
// trusting per-file content hashes that can't see the parser itself changed)
// ---------------------------------------------------------------------------

TEST_CASE("builtByVersion is empty before setBuiltByVersion is ever called",
          "[db][symbol-db][built-by-version]") {
    Fixture f;
    CHECK(f.sdb.builtByVersion() == "");
}

TEST_CASE("setBuiltByVersion then builtByVersion round-trips",
          "[db][symbol-db][built-by-version]") {
    Fixture f;
    f.sdb.setBuiltByVersion("abc1234");
    CHECK(f.sdb.builtByVersion() == "abc1234");
}

TEST_CASE("setBuiltByVersion overwrites whatever was stored before",
          "[db][symbol-db][built-by-version]") {
    Fixture f;
    f.sdb.setBuiltByVersion("abc1234");
    f.sdb.setBuiltByVersion("def5678-dirty");
    CHECK(f.sdb.builtByVersion() == "def5678-dirty");
}

TEST_CASE("builtByVersion returns empty, not throws, on a DB predating this feature",
          "[db][symbol-db][built-by-version]") {
    // Simulates a library DB built before schema v7 added this table --
    // must be treated as "unknown version," not an error, matching
    // libraryIncludeDirs's own precedent for the same "predates this
    // feature" case.
    Fixture f;
    f.db.execute("DROP TABLE library_build_info");
    CHECK(f.sdb.builtByVersion() == "");
}

TEST_CASE("resetAllFiles clears files and cascades to symbols/diagnostics",
          "[db][symbol-db][built-by-version]") {
    Fixture f;
    auto fileId = f.sdb.upsertFile("/a.sv", "hash1");
    f.sdb.replaceSymbols(fileId, {{ParseRecordKind::Module, "top", 1, 0, "", "", 5}});
    f.sdb.replaceDiagnostics(fileId, {{1, 0, "oops"}});

    f.sdb.resetAllFiles();

    CHECK(f.sdb.getFileHash("/a.sv") == "");
    CHECK(f.sdb.symbolsForFile("/a.sv").empty());
    CHECK(f.sdb.diagnosticsForFile("/a.sv").empty());
}

// ---------------------------------------------------------------------------
// replaceFileIncludes / includersOf -- plan.md §6.4, cross-file invalidation
// ---------------------------------------------------------------------------

TEST_CASE("includersOf is empty before anything is recorded", "[db][symbol-db][includes]") {
    Fixture f;
    f.sdb.upsertFile("/inc.sv", "");
    CHECK(f.sdb.includersOf("/inc.sv").empty());
}

TEST_CASE("includersOf returns the includer after replaceFileIncludes",
          "[db][symbol-db][includes]") {
    Fixture f;
    auto topId = f.sdb.upsertFile("/top.sv", "hash1");
    f.sdb.upsertFile("/inc.sv", "");

    f.sdb.replaceFileIncludes(topId, {"/inc.sv"});

    auto includers = f.sdb.includersOf("/inc.sv");
    REQUIRE(includers.size() == 1);
    CHECK(includers[0] == "/top.sv");
}

TEST_CASE("includersOf returns every top-level file that includes the same file",
          "[db][symbol-db][includes]") {
    Fixture f;
    auto topAId = f.sdb.upsertFile("/top_a.sv", "hash1");
    auto topBId = f.sdb.upsertFile("/top_b.sv", "hash2");
    f.sdb.upsertFile("/shared.svh", "");

    f.sdb.replaceFileIncludes(topAId, {"/shared.svh"});
    f.sdb.replaceFileIncludes(topBId, {"/shared.svh"});

    auto includers = f.sdb.includersOf("/shared.svh");
    CHECK(includers.size() == 2);
    CHECK(std::find(includers.begin(), includers.end(), "/top_a.sv") != includers.end());
    CHECK(std::find(includers.begin(), includers.end(), "/top_b.sv") != includers.end());
}

TEST_CASE("replaceFileIncludes overwrites a file's previous include set",
          "[db][symbol-db][includes]") {
    Fixture f;
    auto topId = f.sdb.upsertFile("/top.sv", "hash1");
    f.sdb.upsertFile("/old_inc.sv", "");
    f.sdb.upsertFile("/new_inc.sv", "");

    f.sdb.replaceFileIncludes(topId, {"/old_inc.sv"});
    f.sdb.replaceFileIncludes(topId, {"/new_inc.sv"});

    CHECK(f.sdb.includersOf("/old_inc.sv").empty());
    REQUIRE(f.sdb.includersOf("/new_inc.sv").size() == 1);
    CHECK(f.sdb.includersOf("/new_inc.sv")[0] == "/top.sv");
}

TEST_CASE("includersOf returns empty for a path with no known file row",
          "[db][symbol-db][includes]") {
    Fixture f;
    CHECK(f.sdb.includersOf("/never_seen.sv").empty());
}

// plan.md §6.30 step A: class names reaching baseClassChain may now carry a
// `pkg::`/`Outer::`/`$unit::` qualifier (userTypeName and a class's own
// `extends` detail keep it). A qualified name must pick the class in exactly
// that scope, never a same-named class elsewhere.
TEST_CASE("baseClassChain resolves a package-qualified name to that package's class",
          "[db][symbol-db][chain][qualified]") {
    Fixture f;
    f.sdb.replaceSymbols(f.sdb.upsertFile("/pkgs.sv", "h"), {
        {ParseRecordKind::Class, "Item", 2, 8, "pkg_a", "", 3, "pkg_a"},
        {ParseRecordKind::Class, "Item", 6, 8, "pkg_b", "", 7, "pkg_b"},
    });
    auto chain = f.sdb.baseClassChain("pkg_b::Item", "/top.sv");
    REQUIRE(chain.size() == 1);
    CHECK(chain[0] == "pkg_b::Item");
}

TEST_CASE("baseClassChain follows a package-qualified extends into the right package",
          "[db][symbol-db][chain][qualified]") {
    Fixture f;
    f.sdb.replaceSymbols(f.sdb.upsertFile("/pkgs.sv", "h"), {
        {ParseRecordKind::Class, "Base",  2, 8, "pkg_a", "",             3,  "pkg_a"},
        {ParseRecordKind::Class, "Base",  6, 8, "pkg_b", "",             7,  "pkg_b"},
        {ParseRecordKind::Class, "Child", 9, 6, "",      "pkg_b::Base", 10, ""},
    });
    auto chain = f.sdb.baseClassChain("Child", "/pkgs.sv");
    REQUIRE(chain.size() == 2);
    CHECK(chain[1] == "pkg_b::Base");
}

TEST_CASE("baseClassChain resolves a nested-class and a $unit-qualified name",
          "[db][symbol-db][chain][qualified]") {
    Fixture f;
    f.sdb.replaceSymbols(f.sdb.upsertFile("/a.sv", "h"), {
        {ParseRecordKind::Class, "Outer", 1, 8, "p",        "", 6, "p"},
        {ParseRecordKind::Class, "Inner", 2, 10, "Outer",   "", 3, "p::Outer"},
        {ParseRecordKind::Class, "Inner", 8, 6, "",         "", 9, ""},
    });
    auto nested = f.sdb.baseClassChain("p::Outer::Inner", "/a.sv");
    REQUIRE(nested.size() == 1);
    CHECK(nested[0] == "p::Outer::Inner");
    auto unit = f.sdb.baseClassChain("$unit::Inner", "/a.sv");
    REQUIRE(unit.size() == 1);
    CHECK(unit[0] == "Inner");
}

TEST_CASE("baseClassChain returns empty for a qualified name whose scope has no such class",
          "[db][symbol-db][chain][qualified]") {
    Fixture f;
    f.sdb.replaceSymbols(f.sdb.upsertFile("/a.sv", "h"), {
        {ParseRecordKind::Class, "Item", 2, 8, "pkg_a", "", 3, "pkg_a"},
    });
    CHECK(f.sdb.baseClassChain("pkg_b::Item", "/a.sv").empty());
}

TEST_CASE("importsForFile returns a file's imports and {} for an unknown path",
          "[db][symbol-db][import]") {
    Fixture f;
    auto fid = f.sdb.upsertFile("/a.sv", "h");
    f.sdb.replaceImports(fid, {{"pkg_a", "*"}, {"pkg_b", "Item"}});
    auto imps = f.sdb.importsForFile("/a.sv");
    REQUIRE(imps.size() == 2);
    CHECK(std::any_of(imps.begin(), imps.end(),
                      [](const ImportRow& i){ return i.pkgName == "pkg_a" && i.item == "*"; }));
    CHECK(std::any_of(imps.begin(), imps.end(),
                      [](const ImportRow& i){ return i.pkgName == "pkg_b" && i.item == "Item"; }));
    CHECK(f.sdb.importsForFile("/none.sv").empty());
}

// ---------------------------------------------------------------------------
// Macros (plan.md §6.29 part A): a separate table, never mixed into symbols
// ---------------------------------------------------------------------------

TEST_CASE("replaceMacros / findMacros round trip", "[db][symbol-db][phase6.29]") {
    Fixture f;
    auto fid = f.sdb.upsertFile("/m.svh", "h");
    svfront::MacroRecord fn{"M", "A+B", 3, 8, "", true, {"A", "B"}, {std::nullopt, std::string("1")}};
    svfront::MacroRecord obj{"W", "8", 1, 8, "", false, {}, {}};
    f.sdb.replaceMacros(fid, {fn, obj});

    auto rows = f.sdb.findMacros("M");
    REQUIRE(rows.size() == 1);
    CHECK(rows[0].name == "M");
    CHECK(rows[0].filePath == "/m.svh");
    CHECK(rows[0].line == 3);
    CHECK(rows[0].col == 8);
    CHECK(rows[0].isFunctionLike);
    CHECK(rows[0].params == std::vector<std::string>{"A", "B"});
    REQUIRE(rows[0].defaults.size() == 2);
    CHECK_FALSE(rows[0].defaults[0].has_value());
    CHECK(rows[0].defaults[1] == std::optional<std::string>{"1"});

    CHECK(rows[0].body == "A+B");

    auto w = f.sdb.findMacros("W");
    REQUIRE(w.size() == 1);
    CHECK(w[0].body == "8");
    CHECK_FALSE(w[0].isFunctionLike);
    CHECK(w[0].params.empty());

    // Macros never show up as symbols.
    CHECK(f.sdb.findSymbolsByName("M").empty());
    CHECK(f.sdb.findMacros("nope").empty());
}

TEST_CASE("replaceMacros replaces a file's previous macros only", "[db][symbol-db][phase6.29]") {
    Fixture f;
    auto a = f.sdb.upsertFile("/a.svh", "h");
    auto b = f.sdb.upsertFile("/b.svh", "h");
    f.sdb.replaceMacros(a, {svfront::MacroRecord{"M", "1", 1, 8}});
    f.sdb.replaceMacros(b, {svfront::MacroRecord{"M", "2", 5, 8}});
    CHECK(f.sdb.findMacros("M").size() == 2);

    f.sdb.replaceMacros(a, {svfront::MacroRecord{"N", "1", 1, 8}});
    auto m = f.sdb.findMacros("M");
    REQUIRE(m.size() == 1);
    CHECK(m[0].filePath == "/b.svh");
    CHECK(f.sdb.findMacros("N").size() == 1);
}

TEST_CASE("a default value containing '=' and commas survives the round trip",
          "[db][symbol-db][phase6.29]") {
    Fixture f;
    auto fid = f.sdb.upsertFile("/m.svh", "h");
    f.sdb.replaceMacros(fid, {svfront::MacroRecord{"M", "", 1, 8, "", true, {"C"},
                                          {std::string("f(a == b, c)")}}});
    auto rows = f.sdb.findMacros("M");
    REQUIRE(rows.size() == 1);
    CHECK(rows[0].defaults[0] == std::optional<std::string>{"f(a == b, c)"});
}

TEST_CASE("findSymbolsByNamePrefix treats '_' and '%' in the prefix literally",
          "[db][symbol-db][workspace_symbols]") {
    Fixture f;
    int64_t fid = f.sdb.upsertFile("/a.sv", "h");
    f.sdb.replaceSymbols(fid, {
        {ParseRecordKind::Module, "a_b_top", 1, 7, "", "", 2, ""},
        {ParseRecordKind::Module, "aXb_top", 3, 7, "", "", 4, ""},
        {ParseRecordKind::Module, "pct_mod", 5, 7, "", "", 6, ""},
    });
    auto rows = f.sdb.findSymbolsByNamePrefix("a_b");
    REQUIRE(rows.size() == 1);
    CHECK(rows[0].name == "a_b_top");
    CHECK(f.sdb.findSymbolsByNamePrefix("%").empty());
}

TEST_CASE("findMacrosByNamePrefix returns macros whose name starts with the prefix",
          "[db][symbol-db][workspace_symbols]") {
    Fixture f;
    f.sdb.replaceMacros(f.sdb.upsertFile("/m.svh", "h"), {
        svfront::MacroRecord{"ws_log", "", 1, 8, "", true, {"MSG"}, {std::nullopt}},
        svfront::MacroRecord{"ws_WIDTH", "8", 2, 8},
        svfront::MacroRecord{"wsXother", "1", 3, 8},
    });
    auto rows = f.sdb.findMacrosByNamePrefix("ws_");
    REQUIRE(rows.size() == 2);
    CHECK(rows[0].name == "ws_WIDTH");
    CHECK(rows[1].name == "ws_log");
    CHECK(rows[1].line == 1);
    CHECK(rows[1].col == 8);
    CHECK(f.sdb.findMacrosByNamePrefix("").size() == 3);
}

// ---------------------------------------------------------------------------
// Class member access (schema v13)
// ---------------------------------------------------------------------------

namespace {
ParseRecord member(const std::string& name, int line, const std::string& scope,
                   const std::string& access) {
    ParseRecord r{ParseRecordKind::Signal, name, line, 4, "", "", 0, scope};
    r.access = access;
    return r;
}
} // namespace

TEST_CASE("memberAccess returns the qualified members declared directly in a scope",
          "[db][symbol-db][access]") {
    Fixture f;
    auto fid = f.sdb.upsertFile("/p/a.sv", "h");
    f.sdb.replaceSymbols(fid, {member("lm_loc", 2, "p::C", "local"),
                               member("lm_prot", 3, "p::C", "protected"),
                               member("lm_pub", 4, "p::C", ""),
                               member("lm_other", 5, "p::D", "local"),
                               member("lm_nested", 6, "p::C::f", "local")});
    using Access = std::unordered_map<std::string, std::string>;
    CHECK(f.sdb.memberAccess("p::C") == Access{{"lm_loc", "local"}, {"lm_prot", "protected"}});
    CHECK(f.sdb.memberAccess("p::E").empty());
}

TEST_CASE("memberAccess reads attached library DBs, with or without the column",
          "[db][symbol-db][access][library-attach]") {
    const std::string root = "/tmp/svlsp_test_local_members";
    std::filesystem::create_directories(root);
    const std::string libPath = root + "/lib.db", oldPath = root + "/old.db";
    for (const auto& p : {libPath, oldPath}) {
        std::filesystem::remove(p);
        Database db(p);
        db.initSchema();
        SymbolDatabase sdb(db);
        auto fid = sdb.upsertFile(p == libPath ? "/lib/a.sv" : "/old/a.sv", "h");
        sdb.replaceSymbols(fid, {member(p == libPath ? "lm_lib" : "lm_old", 2, "q::C", "local")});
    }
    {
        // Reshape into a v12 library: symbols without access.
        Database db(oldPath);
        db.execute(std::string(db::VIEWS_DROP) +
                   "ALTER TABLE symbols DROP COLUMN access; UPDATE schema_version SET version = 12;");
    }

    Fixture f;
    f.sdb.attachLibraryDbs({oldPath, libPath});
    CHECK(f.sdb.memberAccess("q::C") ==
          std::unordered_map<std::string, std::string>{{"lm_lib", "local"}});
}

namespace {
ParseRecord staticMember(const std::string& name, int line, const std::string& scope,
                         bool isStatic) {
    ParseRecord r{ParseRecordKind::Signal, name, line, 4, "", "", 0, scope};
    r.isStatic = isStatic;
    return r;
}
} // namespace

TEST_CASE("staticMembers returns the static members declared directly in a scope "
          "(plan.md §6.44 S2)",
          "[db][symbol-db][static]") {
    Fixture f;
    auto fid = f.sdb.upsertFile("/p/a.sv", "h");
    f.sdb.replaceSymbols(fid, {staticMember("sm_s", 2, "p::C", true),
                               staticMember("sm_i", 3, "p::C", false),
                               staticMember("sm_other", 4, "p::D", true),
                               staticMember("sm_nested", 5, "p::C::f", true)});
    using Names = std::unordered_set<std::string>;
    CHECK(f.sdb.staticMembers("p::C") == Names{"sm_s"});
    CHECK(f.sdb.staticMembers("p::E").empty());
}

TEST_CASE("staticMembers reads attached library DBs; one without the column counts every "
          "member",
          "[db][symbol-db][static][library-attach]") {
    const std::string root = "/tmp/svlsp_test_static_members";
    std::filesystem::create_directories(root);
    const std::string libPath = root + "/lib.db", oldPath = root + "/old.db";
    for (const auto& p : {libPath, oldPath}) {
        std::filesystem::remove(p);
        Database db(p);
        db.initSchema();
        SymbolDatabase sdb(db);
        const bool lib = p == libPath;
        auto fid = sdb.upsertFile(lib ? "/lib/a.sv" : "/old/a.sv", "h");
        sdb.replaceSymbols(fid, {staticMember(lib ? "sm_lib_s" : "sm_old_a", 2, "q::C", true),
                                 staticMember(lib ? "sm_lib_i" : "sm_old_b", 3, "q::C", false)});
    }
    {
        // Reshape into a v23 library: symbols without is_static.
        Database db(oldPath);
        db.execute(std::string(db::VIEWS_DROP) +
                   "ALTER TABLE symbols DROP COLUMN is_static; "
                   "UPDATE schema_version SET version = 23;");
    }

    Fixture f;
    f.sdb.attachLibraryDbs({oldPath, libPath});
    CHECK(f.sdb.staticMembers("q::C") ==
          std::unordered_set<std::string>{"sm_lib_s", "sm_old_a", "sm_old_b"});
}

// ---------------------------------------------------------------------------
// Column-granular scope containment (plan.md §6.30, "column-granular
// scopes"): a scope spans from its row's (line, col) to (end_line,
// end_col), end_col exclusive of the last token's end but containing a
// cursor right after it. end_col 0 (a row without one) spans the whole
// end line.
// ---------------------------------------------------------------------------

TEST_CASE("scopeAtPosition tells two scopes on one line apart by column",
          "[db][symbol-db][scope-col]") {
    Fixture f;
    ParseRecord m{ParseRecordKind::Module, "m", 1, 7, "", "", 6, ""};
    m.endCol = 9;
    ParseRecord fn{ParseRecordKind::Function, "f", 2, 16, "m", "", 2, "m"};
    fn.endCol = 40;
    ParseRecord gn{ParseRecordKind::Function, "g", 2, 57, "m", "", 2, "m"};
    gn.endCol = 80;
    ParseRecord legacy{ParseRecordKind::Function, "h", 4, 16, "m", "", 5, "m"}; // endCol 0
    f.sdb.replaceSymbols(f.sdb.upsertFile("/a.sv", "h"), {m, fn, gn, legacy});

    CHECK(f.sdb.scopeAtPosition("/a.sv", {2, 10}) == "m");   // before f's name
    CHECK(f.sdb.scopeAtPosition("/a.sv", {2, 16}) == "m::f"); // on f's name
    CHECK(f.sdb.scopeAtPosition("/a.sv", {2, 30}) == "m::f");
    CHECK(f.sdb.scopeAtPosition("/a.sv", {2, 40}) == "m::f"); // right after its endfunction
    CHECK(f.sdb.scopeAtPosition("/a.sv", {2, 45}) == "m");   // between the two
    CHECK(f.sdb.scopeAtPosition("/a.sv", {2, 60}) == "m::g");
    CHECK(f.sdb.scopeAtPosition("/a.sv", {2, 85}) == "m");
    CHECK(f.sdb.scopeAtPosition("/a.sv", {5, 999}) == "m::h"); // no end_col: whole end line
    CHECK(f.sdb.scopeKindAtPosition("/a.sv", {2, 45}) == "Module");
    CHECK(f.sdb.scopeKindAtPosition("/a.sv", {2, 60}) == "Function");
}

TEST_CASE("findSymbolsVisibleAt keeps a same-line sibling scope's locals out",
          "[db][symbol-db][scope-col]") {
    Fixture f;
    ParseRecord m{ParseRecordKind::Module, "m", 1, 7, "", "", 3, ""};
    m.endCol = 9;
    ParseRecord fn{ParseRecordKind::Function, "f", 2, 16, "m", "", 2, "m"};
    fn.endCol = 40;
    ParseRecord a{ParseRecordKind::Port, "a", 2, 22, "f", "int", 0, "m::f"};
    f.sdb.replaceSymbols(f.sdb.upsertFile("/a.sv", "h"), {m, fn, a});
    auto names = [&](SrcPos p) {
        std::vector<std::string> out;
        for (auto& r : f.sdb.findSymbolsVisibleAt("/a.sv", p)) out.push_back(r.name);
        return out;
    };
    auto inF = names({2, 30});
    CHECK(std::find(inF.begin(), inF.end(), "a") != inF.end());
    auto after = names({2, 45});
    CHECK(std::find(after.begin(), after.end(), "a") == after.end());
}

// plan.md §6.21 step 3: the declared-type check reads a file's scope rows
// once (scopeSpansOf) and picks each position's scope in memory (scopeAt);
// it must pick exactly what scopeAtPosition does, everywhere.
TEST_CASE("scopeAt over scopeSpansOf agrees with scopeAtPosition at every position",
          "[db][symbol-db][scope-col][phase6.21]") {
    Fixture f;
    CompilationController ctrl{f.sdb};
    const std::string text =
        "package sa_p;\n"
        "  class C; int a; function void f(); begin : blk int b; end endfunction\n"
        "    task t(); fork int c; join endtask\n"
        "  endclass\n"
        "  function void C::g(); for (int i = 0; i < 2; i++) begin end endfunction\n"
        "endpackage\n"
        "module sa_m; initial begin int d; end function int h(); return 0; endfunction endmodule\n"
        "interface sa_if; logic s; endinterface\n";
    ctrl.compile("/sa.sv", text);
    const auto spans = f.sdb.scopeSpansOf("/sa.sv");
    REQUIRE(spans.size() > 6);
    const std::string outside = f.sdb.scopeOutside("/sa.sv");
    int line = 1;
    for (size_t start = 0; start < text.size(); ++line) {
        const size_t end = text.find('\n', start);
        for (int col = 0; col <= static_cast<int>(end - start) + 1; ++col) {
            INFO("line " << line << " col " << col);
            CHECK(SymbolDatabase::scopeAt(spans, {line, col}, outside) ==
                  f.sdb.scopeAtPosition("/sa.sv", {line, col}));
        }
        start = end + 1;
    }
}

TEST_CASE("unit check names: replaced per unit, found by name, complete once every unit has them "
          "(plan.md §6.48 S3)",
          "[db][symbol_database][s48]")
{
    Database db{":memory:"};
    db.initSchema();
    SymbolDatabase sdb{db};
    const int64_t a = sdb.upsertFile("/ucn/a.sv", "h");
    const int64_t b = sdb.upsertFile("/ucn/b.sv", "h");
    sdb.replaceUnitChecks(a, "types", "x");
    sdb.replaceUnitChecks(b, "calls", "y");
    sdb.replaceUnitCheckNames(a, {"C", "p"});
    CHECK_FALSE(sdb.unitCheckNamesComplete()); // b has checks, no names yet
    sdb.replaceUnitCheckNames(b, {"f", "C"});
    CHECK(sdb.unitCheckNamesComplete());
    CHECK(sdb.unitsCheckingNames({"C"}) == std::vector<std::string>{"/ucn/a.sv", "/ucn/b.sv"});
    CHECK(sdb.unitsCheckingNames({"p", "nope"}) == std::vector<std::string>{"/ucn/a.sv"});
    sdb.replaceUnitCheckNames(a, {"D"});
    CHECK(sdb.unitsCheckingNames({"C"}) == std::vector<std::string>{"/ucn/b.sv"});
    // A unit's macro_effect alone doesn't count as checks.
    const int64_t c = sdb.upsertFile("/ucn/c.sv", "h");
    sdb.replaceUnitChecks(c, "macro_effect", "z");
    CHECK(sdb.unitCheckNamesComplete());
}
