// Class type parameters bound from `#(...)` actuals (plan.md §6.44 S6):
// `C::type_id::create(...).` completes C's members, `req.` in a
// `uvm_driver #(item)` subclass completes item's. A small UVM-shaped
// fixture; each case types on a blank `// @name` line of the clean compile.

#include <catch2/catch_test_macros.hpp>
#include "lsp/completion.h"
#include "lsp/symbol_resolution.h"
#include "db/database.h"
#include "db/symbol_database.h"
#include "db/compilation_controller.h"
#include <algorithm>
#include <string>
#include <vector>

namespace {

struct Fixture {
    Database              db{":memory:"};
    SymbolDatabase        sdb{db};
    CompilationController ctrl{sdb};
    Fixture() { db.initSchema(); }
};

std::optional<std::vector<std::string>> labelsAfter(Fixture& f, const std::string& text,
                                                    const std::string& marker,
                                                    const std::string& typed)
{
    const size_t at = text.find(marker);
    REQUIRE(at != std::string::npos);
    const size_t lineStart = text.rfind('\n', at) + 1;
    const size_t lineEnd   = text.find('\n', at);
    const std::string doc  = text.substr(0, lineStart) + typed + text.substr(lineEnd);
    lsp::CompletionParams p;
    p.textDocument.uri   = lsp::DocumentUri::fromPath("/spec.sv");
    p.position.line      = static_cast<unsigned>(std::count(text.begin(), text.begin() + at, '\n'));
    p.position.character = static_cast<unsigned>(typed.size());
    auto result = CompletionProvider::getCompletion(p, f.sdb, doc);
    if (result.isNull()) return std::nullopt;
    std::vector<std::string> labels;
    for (auto& item : result.get<lsp::Array<lsp::CompletionItem>>()) labels.emplace_back(item.label);
    return labels;
}

bool has(const std::vector<std::string>& labels, const std::string& name)
{
    return std::find(labels.begin(), labels.end(), name) != labels.end();
}

const std::string kSrc =
    "package mini_uvm;\n"
    "  class uvm_object;\n"
    "    function string get_name(); return \"\"; endfunction\n"
    "  endclass\n"
    "  class uvm_component extends uvm_object;\n"
    "  endclass\n"
    "  class uvm_component_registry #(type T = uvm_component, string Tname = \"<unknown>\");\n"
    "    static function T create(string name, uvm_component parent); return null; endfunction\n"
    "    static function uvm_component_registry #(T, Tname) get(); return null; endfunction\n"
    "  endclass\n"
    "  class uvm_object_registry #(type T = uvm_object, string Tname = \"<unknown>\");\n"
    "    static function T create(string name = \"\"); return null; endfunction\n"
    "  endclass\n"
    "  class uvm_sequence_item extends uvm_object;\n"
    "  endclass\n"
    "  class uvm_driver #(type REQ = uvm_sequence_item, type RSP = REQ) extends uvm_component;\n"
    "    REQ req;\n"
    "    RSP rsp;\n"
    "  endclass\n"
    "  class uvm_tlm_fifo #(type T = int);\n"
    "    T last;\n"
    "    function T peek(); return last; endfunction\n"
    "  endclass\n"
    "endpackage\n"
    "package my_pkg;\n"
    "  import mini_uvm::*;\n"
    "  class my_item extends uvm_sequence_item;\n"
    "    int addr;\n"
    "    typedef uvm_object_registry #(my_item, \"my_item\") type_id;\n"
    "  endclass\n"
    "  class my_comp extends uvm_component;\n"
    "    int comp_field;\n"
    "    typedef uvm_component_registry #(my_comp, \"my_comp\") type_id;\n"
    "  endclass\n"
    "  class my_drv extends uvm_driver #(my_item);\n"
    "    uvm_tlm_fifo #(.T(my_item)) fifo;\n"
    "    function void run();\n"
    "                // @in_drv\n"
    "    endfunction\n"
    "    function void drain(uvm_tlm_fifo #(my_item) q, ref uvm_tlm_fifo #(.T(my_comp)) r,\n"
    "                        input uvm_tlm_fifo #(my_item) s1, s2, uvm_tlm_fifo u);\n"
    "                // @in_drain\n"
    "    endfunction\n"
    "  endclass\n"
    "  class mid_drv #(type X = uvm_sequence_item) extends uvm_driver #(X);\n"
    "  endclass\n"
    "  class leaf_drv extends mid_drv #(my_item);\n"
    "    function void run();\n"
    "                // @in_leaf\n"
    "    endfunction\n"
    "  endclass\n"
    "  class plain_drv extends uvm_driver;\n"
    "    uvm_tlm_fifo plain_fifo;\n"
    "    function void run();\n"
    "                // @in_plain\n"
    "    endfunction\n"
    "  endclass\n"
    "endpackage\n"
    "module tb;\n"
    "  import mini_uvm::*;\n"
    "  import my_pkg::*;\n"
    "  my_comp c;\n"
    "  initial begin\n"
    "                // @tb\n"
    "  end\n"
    "endmodule\n";

} // namespace

TEST_CASE("Specialization: C::type_id::create(...). completes C's members",
          "[completion][specialization]")
{
    Fixture f;
    f.ctrl.compile("/spec.sv", kSrc);
    for (const std::string typed : {"    c = my_comp::type_id::create(\"c\", null).",
                                    "    c = my_pkg::my_comp::type_id::create(\"c\", null).",
                                    "    c = my_comp::type_id::get().create(\"c\", null)."}) {
        INFO(typed);
        auto l = labelsAfter(f, kSrc, "@tb", typed);
        REQUIRE(l);
        CHECK(has(*l, "comp_field"));
        CHECK(has(*l, "get_name")); // inherited
        CHECK_FALSE(has(*l, "addr"));
    }
    auto l = labelsAfter(f, kSrc, "@tb", "    void'(my_item::type_id::create().");
    REQUIRE(l);
    CHECK(has(*l, "addr"));
    CHECK_FALSE(has(*l, "comp_field"));
}

TEST_CASE("Specialization: an inherited member typed by a formal takes the subclass's actual",
          "[completion][specialization]")
{
    Fixture f;
    f.ctrl.compile("/spec.sv", kSrc);
    // uvm_driver #(my_item): REQ req -> my_item.
    auto l = labelsAfter(f, kSrc, "@in_drv", "      req.");
    REQUIRE(l);
    CHECK(has(*l, "addr"));
    l = labelsAfter(f, kSrc, "@in_drv", "      this.req.");
    REQUIRE(l);
    CHECK(has(*l, "addr"));
    // Two levels: leaf_drv -> mid_drv #(my_item) -> uvm_driver #(X).
    l = labelsAfter(f, kSrc, "@in_leaf", "      req.");
    REQUIRE(l);
    CHECK(has(*l, "addr"));
}

TEST_CASE("Specialization: a variable's declared #(...) binds its class, named or positional",
          "[completion][specialization]")
{
    Fixture f;
    f.ctrl.compile("/spec.sv", kSrc);
    auto l = labelsAfter(f, kSrc, "@in_drv", "      fifo.peek().");
    REQUIRE(l);
    CHECK(has(*l, "addr"));
    l = labelsAfter(f, kSrc, "@in_drv", "      fifo.last.");
    REQUIRE(l);
    CHECK(has(*l, "addr"));
}

TEST_CASE("Specialization: a function argument's declared #(...) binds its class (plan.md §6.45 S4)",
          "[completion][specialization]")
{
    Fixture f;
    f.ctrl.compile("/spec.sv", kSrc);
    for (const std::string typed : {"      q.peek().", "      q.last.", "      s1.peek().",
                                    "      s2.peek()."}) {
        INFO(typed);
        auto l = labelsAfter(f, kSrc, "@in_drain", typed);
        REQUIRE(l);
        CHECK(has(*l, "addr"));
        CHECK_FALSE(has(*l, "comp_field"));
    }
    auto l = labelsAfter(f, kSrc, "@in_drain", "      r.peek()."); // a ref argument, named actual
    REQUIRE(l);
    CHECK(has(*l, "comp_field"));
    CHECK_FALSE(has(*l, "addr"));
    // No #: T = int, nothing to complete.
    CHECK_FALSE(labelsAfter(f, kSrc, "@in_drain", "      u.peek()."));
}

TEST_CASE("Specialization: an unbound formal is its default", "[completion][specialization]")
{
    Fixture f;
    f.ctrl.compile("/spec.sv", kSrc);
    // plain_drv extends uvm_driver (no #): REQ = uvm_sequence_item.
    auto l = labelsAfter(f, kSrc, "@in_plain", "      req.");
    REQUIRE(l);
    CHECK(has(*l, "get_name"));
    CHECK_FALSE(has(*l, "addr"));
    // uvm_tlm_fifo with no #: T = int, nothing to complete.
    CHECK_FALSE(labelsAfter(f, kSrc, "@in_plain", "      plain_fifo.peek()."));
}

TEST_CASE("Specialization: hover/definition on a member after create(...) resolve exactly",
          "[completion][specialization]")
{
    Fixture f;
    f.ctrl.compile("/spec.sv", kSrc);
    const std::string marker = "                // @tb";
    const std::string typed = "    c = my_comp::type_id::create(\"c\", null).comp_field;";
    std::string doc = kSrc;
    doc.replace(doc.find(marker), marker.size(), typed);
    const auto line =
        static_cast<unsigned>(std::count(doc.begin(), doc.begin() + doc.find(typed), '\n'));
    auto r = resolveSymbolAt(f.sdb, "/spec.sv", doc, line,
                             static_cast<unsigned>(typed.find("comp_field")));
    REQUIRE(r);
    CHECK(r->exact);
    CHECK(r->row.scope == "my_pkg::my_comp");
}
