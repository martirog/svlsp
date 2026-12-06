// Type hierarchy (plan.md §6.53): the standard 3.17 requests and
// lsp-treemacs's pre-3.17 textDocument/typeHierarchy.

#include <catch2/catch_test_macros.hpp>
#include "lsp/type_hierarchy.h"
#include "db/compilation_controller.h"
#include "db/database.h"
#include "db/symbol_database.h"
#include <algorithm>
#include <string>
#include <vector>

namespace {

struct ThFixture {
    Database              db{":memory:"};
    SymbolDatabase        sdb{db};
    CompilationController ctrl{sdb};
    ThFixture() { db.initSchema(); }
};

const std::string kPath = "/th.sv";
const std::string kText =
    "class th_item; endclass\n"                              // 0
    "class th_base #(type T = int);\n"                       // 1
    "endclass\n"                                             // 2
    "interface class th_if; endclass\n"                      // 3
    "class th_mid extends th_base #(th_item) implements th_if;\n" // 4
    "endclass\n"                                             // 5
    "class th_leaf1 extends th_mid; endclass\n"              // 6
    "class th_leaf2 extends th_mid; endclass\n"              // 7
    "module th_m;\n"                                         // 8
    "  th_mid h;\n"                                          // 9
    "endmodule\n";

std::vector<std::string> names(const lsp::Array<lsp::TypeHierarchyItem>& items)
{
    std::vector<std::string> out;
    for (const auto& i : items) out.push_back(i.name + (i.detail ? " [" + *i.detail + "]" : ""));
    std::sort(out.begin(), out.end());
    return out;
}

lsp::TypeHierarchyItem prepareAt(ThFixture& f, unsigned line, unsigned character)
{
    lsp::TypeHierarchyPrepareParams p;
    p.textDocument.uri   = lsp::DocumentUri::fromPath(kPath);
    p.position.line      = line;
    p.position.character = character;
    auto r = TypeHierarchyProvider::prepare(p, f.sdb, kText);
    REQUIRE_FALSE(r.isNull());
    REQUIRE(r.value().size() == 1);
    return r.value()[0];
}

// The `key` array of `v` (an item object): its names, sorted.
std::vector<std::string> jsonNames(const lsp::json::Value& v, const char* key)
{
    std::vector<std::string> out;
    const auto* arr = v.object().find(key);
    if (!arr) return out;
    for (const auto& e : arr->array()) out.push_back(e.object().get("name").string());
    std::sort(out.begin(), out.end());
    return out;
}

lsp::json::Value legacyParams(unsigned line, unsigned character, int direction, int resolve)
{
    lsp::json::Object pos;
    pos["line"]      = lsp::json::Integer(line);
    pos["character"] = lsp::json::Integer(character);
    lsp::json::Object td;
    td["uri"] = lsp::json::String{"file://" + kPath};
    lsp::json::Object o;
    o["textDocument"] = lsp::json::Value{std::move(td)};
    o["position"]     = lsp::json::Value{std::move(pos)};
    o["direction"]    = lsp::json::Integer(direction);
    o["resolve"]      = lsp::json::Integer(resolve);
    return lsp::json::Value{std::move(o)};
}

} // namespace

TEST_CASE("TypeHierarchy: prepare, supertypes and subtypes", "[type_hierarchy]")
{
    ThFixture f;
    f.ctrl.compile(kPath, kText);

    // A use of the class name prepares the class.
    const auto mid = prepareAt(f, 9, 2);
    CHECK(mid.name == "th_mid");
    CHECK(mid.selectionRange.start.line == 4);
    CHECK(mid.selectionRange.start.character == 6);

    lsp::TypeHierarchySupertypesParams sp;
    sp.item = mid;
    auto supers = TypeHierarchyProvider::supertypes(sp, f.sdb);
    REQUIRE_FALSE(supers.isNull());
    // The base with its #(...) actuals, then the interface class.
    CHECK(names(supers.value()) ==
          std::vector<std::string>{"th_base [th_base #(th_item)]", "th_if"});

    lsp::TypeHierarchySubtypesParams sb;
    sb.item = mid;
    auto subs = TypeHierarchyProvider::subtypes(sb, f.sdb);
    REQUIRE_FALSE(subs.isNull());
    CHECK(names(subs.value()) == std::vector<std::string>{"th_leaf1", "th_leaf2"});

    // Two levels: the base's subtypes, then theirs.
    sb.item = prepareAt(f, 1, 6);
    auto lvl1 = TypeHierarchyProvider::subtypes(sb, f.sdb);
    REQUIRE(lvl1.value().size() == 1);
    sb.item = lvl1.value()[0];
    CHECK(names(TypeHierarchyProvider::subtypes(sb, f.sdb).value()) ==
          std::vector<std::string>{"th_leaf1", "th_leaf2"});

    // An item without data is found by its uri and selection range.
    sb.item = mid;
    sb.item.data.reset();
    CHECK(names(TypeHierarchyProvider::subtypes(sb, f.sdb).value()) ==
          std::vector<std::string>{"th_leaf1", "th_leaf2"});
}

TEST_CASE("TypeHierarchy: a variable or keyword has none", "[type_hierarchy]")
{
    ThFixture f;
    f.ctrl.compile(kPath, kText);
    lsp::TypeHierarchyPrepareParams p;
    p.textDocument.uri   = lsp::DocumentUri::fromPath(kPath);
    p.position.line      = 9;
    p.position.character = 9; // h
    CHECK(TypeHierarchyProvider::prepare(p, f.sdb, kText).isNull());
    p.position.line      = 0;
    p.position.character = 1; // class
    CHECK(TypeHierarchyProvider::prepare(p, f.sdb, kText).isNull());
}

TEST_CASE("TypeHierarchy: lsp-treemacs's textDocument/typeHierarchy", "[type_hierarchy]")
{
    ThFixture f;
    f.ctrl.compile(kPath, kText);

    // Sub (0), one level.
    auto sub = TypeHierarchyProvider::legacy(legacyParams(4, 6, 0, 1), kPath, kText, f.sdb);
    REQUIRE(sub.isObject());
    CHECK(sub.object().get("name").string() == "th_mid");
    CHECK(jsonNames(sub, "children") == std::vector<std::string>{"th_leaf1", "th_leaf2"});
    CHECK_FALSE(sub.object().contains("parents"));
    // A child's own children aren't filled at resolve 1.
    CHECK_FALSE(sub.object().get("children").array()[0].object().contains("children"));

    // Super (1).
    auto super = TypeHierarchyProvider::legacy(legacyParams(4, 6, 1, 1), kPath, kText, f.sdb);
    CHECK(jsonNames(super, "parents") == std::vector<std::string>{"th_base", "th_if"});
    CHECK_FALSE(super.object().contains("children"));

    // Both (2), two levels from the base.
    auto both = TypeHierarchyProvider::legacy(legacyParams(1, 6, 2, 2), kPath, kText, f.sdb);
    CHECK(jsonNames(both, "children") == std::vector<std::string>{"th_mid"});
    CHECK(jsonNames(both, "parents").empty());
    CHECK(jsonNames(both.object().get("children").array()[0], "children") ==
          std::vector<std::string>{"th_leaf1", "th_leaf2"});

    // A child's range start asks again for that child (lsp-treemacs does).
    const auto& child = sub.object().get("children").array()[0].object();
    const auto& start = child.get("range").object().get("start").object();
    auto again = TypeHierarchyProvider::legacy(
        legacyParams(static_cast<unsigned>(start.get("line").integer()),
                     static_cast<unsigned>(start.get("character").integer()), 1, 1),
        kPath, kText, f.sdb);
    CHECK(jsonNames(again, "parents") == std::vector<std::string>{"th_mid"});

    // Not on a class: null.
    CHECK(TypeHierarchyProvider::legacy(legacyParams(9, 9, 0, 1), kPath, kText, f.sdb).isNull());
}
