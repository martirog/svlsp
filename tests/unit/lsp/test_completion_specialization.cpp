// Class type parameters bound from `#(...)` actuals (plan.md §6.44 S6):
// `C::type_id::create(...).` completes C's members, `req.` in a
// `uvm_driver #(item)` subclass completes item's. A small UVM-shaped
// fixture; each case types on a blank `// @name` line of the clean compile.

#include <catch2/catch_test_macros.hpp>
#include "lsp/completion.h"
#include "lsp/hover.h"
#include "lsp/signature_help.h"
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

// `typed` put on the `marker` line; the 0-based line and the column of
// `at` in it (or the line's end when `at` is empty).
struct Typed { std::string doc; unsigned line; unsigned col; };
Typed typeAt(const std::string& text, const std::string& marker, const std::string& typed,
             const std::string& at = "")
{
    const size_t m = text.find(marker);
    REQUIRE(m != std::string::npos);
    const size_t lineStart = text.rfind('\n', m) + 1;
    const size_t lineEnd   = text.find('\n', m);
    const auto line = static_cast<unsigned>(std::count(text.begin(), text.begin() + m, '\n'));
    const size_t col = at.empty() ? typed.size() : typed.find(at);
    REQUIRE(col != std::string::npos);
    return {text.substr(0, lineStart) + typed + text.substr(lineEnd), line,
            static_cast<unsigned>(col)};
}

std::string hoverText(Fixture& f, const Typed& t)
{
    lsp::HoverParams p;
    p.textDocument.uri   = lsp::DocumentUri::fromPath("/spec.sv");
    p.position.line      = t.line;
    p.position.character = t.col;
    auto r = HoverProvider::getHover(p, f.sdb, t.doc);
    if (r.isNull()) return "";
    return std::string(std::get<lsp::MarkupContent>(r->contents).value);
}

std::optional<lsp::SignatureInformation> signatureAt(Fixture& f, const Typed& t)
{
    lsp::SignatureHelpParams p;
    p.textDocument.uri   = lsp::DocumentUri::fromPath("/spec.sv");
    p.position.line      = t.line;
    p.position.character = t.col;
    auto r = SignatureHelpProvider::getSignatureHelp(p, f.sdb, t.doc);
    if (r.isNull() || r.value().signatures.empty()) return std::nullopt;
    return r.value().signatures[0];
}

std::string docOf(const lsp::SignatureInformation& sig)
{
    if (!sig.documentation) return "";
    if (auto* str = std::get_if<lsp::String>(&*sig.documentation)) return std::string(*str);
    return std::string(std::get<lsp::MarkupContent>(*sig.documentation).value);
}

bool contains(const std::string& s, const std::string& part)
{
    return s.find(part) != std::string::npos;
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
    "    function new(string name, T first = null); endfunction\n"
    "    function T peek(); return last; endfunction\n"
    "  endclass\n"
    "  class uvm_pool #(type KEY = int, type T = uvm_object);\n"
    "    static function uvm_pool #(KEY, T) get_global_pool(); return null; endfunction\n"
    "    static function T get_global(KEY key); return null; endfunction\n"
    "  endclass\n"
    "  class uvm_config_db #(type T = int);\n"
    "    static T last_value;\n"
    "    static function bit get(uvm_component cntxt, string inst_name, string field_name,\n"
    "                            inout T value); return 0; endfunction\n"
    "  endclass\n"
    "  class chain3 #(type A = int, type B = A, type C = B);\n"
    "    C c_val;\n"
    "  endclass\n"
    "  class fifo_holder #(type T = int, type W = uvm_tlm_fifo #(T));\n"
    "    W w;\n"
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
    "  class param_item #(type P = int) extends uvm_sequence_item;\n"
    "    P payload;\n"
    "    typedef uvm_object_registry #(param_item #(P)) type_id;\n"
    "    class inner;\n"
    "      P inner_val;\n"
    "    endclass\n"
    "  endclass\n"
    "  class my_rsp extends uvm_sequence_item;\n"
    "    int status;\n"
    "  endclass\n"
    "  class rsp_drv extends uvm_driver #(my_item, my_rsp);\n"
    "    function void run();\n"
    "                // @in_rsp_drv\n"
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
    "  chain3 #(my_item) ch;\n"
    "  fifo_holder #(my_item) fh;\n"
    "  fifo_holder #(my_item, uvm_tlm_fifo #(my_comp)) fh2;\n"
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

TEST_CASE("Specialization: a default naming another formal follows its binding (plan.md §6.45 S1)",
          "[completion][specialization]")
{
    Fixture f;
    f.ctrl.compile("/spec.sv", kSrc);
    // uvm_driver #(my_item): RSP = REQ -> my_item.
    for (const std::string typed : {"      rsp.", "      this.rsp."}) {
        INFO(typed);
        auto l = labelsAfter(f, kSrc, "@in_drv", typed);
        REQUIRE(l);
        CHECK(has(*l, "addr"));
    }
    // Through a subclass's formal: leaf_drv -> mid_drv #(my_item) -> uvm_driver #(X).
    auto l = labelsAfter(f, kSrc, "@in_leaf", "      rsp.");
    REQUIRE(l);
    CHECK(has(*l, "addr"));
    // Written RSP wins over the default.
    l = labelsAfter(f, kSrc, "@in_rsp_drv", "      rsp.");
    REQUIRE(l);
    CHECK(has(*l, "status"));
    CHECK_FALSE(has(*l, "addr"));
    l = labelsAfter(f, kSrc, "@in_rsp_drv", "      req.");
    REQUIRE(l);
    CHECK(has(*l, "addr"));
    // No actual at all: the defaults chain as before (RSP = REQ = uvm_sequence_item).
    l = labelsAfter(f, kSrc, "@in_plain", "      rsp.");
    REQUIRE(l);
    CHECK(has(*l, "get_name"));
    CHECK_FALSE(has(*l, "addr"));
    // A chain of two defaults: C = B = A.
    l = labelsAfter(f, kSrc, "@tb", "    ch.c_val.");
    REQUIRE(l);
    CHECK(has(*l, "addr"));
    // A default with a #(...) of another formal: W = uvm_tlm_fifo #(T).
    l = labelsAfter(f, kSrc, "@tb", "    fh.w.peek().");
    REQUIRE(l);
    CHECK(has(*l, "addr"));
    l = labelsAfter(f, kSrc, "@tb", "    fh2.w.peek().");
    REQUIRE(l);
    CHECK(has(*l, "comp_field"));
    CHECK_FALSE(has(*l, "addr"));
}

TEST_CASE("Specialization: a qualifier's own #(...) binds its class (plan.md §6.45 S2)",
          "[completion][specialization]")
{
    Fixture f;
    f.ctrl.compile("/spec.sv", kSrc);
    struct Case { std::string typed, want, notWant; };
    for (const Case& c : std::vector<Case>{
             {"    void'(uvm_pool #(string, my_item)::get_global(\"k\").", "addr", "comp_field"},
             {"    void'(uvm_pool #(.T(my_comp))::get_global(\"k\").", "comp_field", "addr"},
             {"    void'(uvm_pool #(string, my_item)::get_global_pool().get_global(\"k\").", "addr",
              "comp_field"},
             {"    void'(uvm_config_db #(my_comp)::last_value.", "comp_field", "addr"},
             {"    void'(my_pkg::param_item #(my_comp)::type_id::create().payload.", "comp_field",
              "addr"},
             // A nested class sees the enclosing class's bindings.
             {"    void'(param_item #(my_item)::inner::inner_val.", "addr", "comp_field"},
         }) {
        INFO(c.typed);
        auto l = labelsAfter(f, kSrc, "@tb", c.typed);
        REQUIRE(l);
        CHECK(has(*l, c.want));
        CHECK_FALSE(has(*l, c.notWant));
    }
    // Unspecialized: the default (T = uvm_object) -- get_name, no addr.
    auto l = labelsAfter(f, kSrc, "@tb", "    void'(uvm_pool::get_global(\"k\").");
    REQUIRE(l);
    CHECK(has(*l, "get_name"));
    CHECK_FALSE(has(*l, "addr"));
    // The member list after `C #(X)::` is the class's, as without #(...).
    l = labelsAfter(f, kSrc, "@tb", "    uvm_config_db #(my_comp)::");
    REQUIRE(l);
    CHECK(has(*l, "get"));
    CHECK(has(*l, "last_value"));
}

TEST_CASE("Specialization: hover shows a bound formal's actual (plan.md §6.45 S3)",
          "[hover][specialization]")
{
    Fixture f;
    f.ctrl.compile("/spec.sv", kSrc);
    std::string h = hoverText(
        f, typeAt(kSrc, "@tb", "    c = my_comp::type_id::create(\"c\", null);", "create"));
    INFO(h);
    CHECK(contains(h, "`my_comp create(string name, uvm_component parent)`"));
    CHECK(contains(h, "with T = my_comp"));
    h = hoverText(f, typeAt(kSrc, "@in_drv", "      req = null;", "req"));
    INFO(h);
    CHECK(contains(h, "→ `my_item`"));
    CHECK(contains(h, "with REQ = my_item"));
    h = hoverText(f, typeAt(kSrc, "@in_drv", "      rsp = null;", "rsp")); // S1's default
    INFO(h);
    CHECK(contains(h, "→ `my_item`"));
    CHECK(contains(h, "with RSP = my_item"));
    h = hoverText(f, typeAt(kSrc, "@in_drv", "      fifo.last = null;", "last"));
    INFO(h);
    CHECK(contains(h, "→ `my_item`"));
    // Unbound: the formal, and no `with` line.
    h = hoverText(f, typeAt(kSrc, "@in_plain", "      plain_fifo.last = 0;", "last"));
    INFO(h);
    CHECK(contains(h, "→ `T`"));
    CHECK_FALSE(contains(h, "with "));
}

TEST_CASE("Specialization: signature help shows bound argument and return types (plan.md §6.45 S3)",
          "[signature_help][specialization]")
{
    Fixture f;
    f.ctrl.compile("/spec.sv", kSrc);
    auto sig = signatureAt(
        f, typeAt(kSrc, "@tb", "    void'(uvm_config_db #(my_comp)::get(null, \"\", \"x\", "));
    REQUIRE(sig);
    CHECK(sig->label == "get(uvm_component cntxt, string inst_name, string field_name, "
                        "inout my_comp value)");
    CHECK(contains(docOf(*sig), "with T = my_comp"));
    sig = signatureAt(f, typeAt(kSrc, "@tb", "    c = my_comp::type_id::create("));
    REQUIRE(sig);
    CHECK(contains(docOf(*sig), "→ `my_comp`"));
    CHECK(contains(docOf(*sig), "with T = my_comp"));
    // A `new(` of a specialized variable takes its bindings.
    sig = signatureAt(f, typeAt(kSrc, "@in_drv", "      fifo = new("));
    REQUIRE(sig);
    CHECK(sig->label == "new(string name, my_item first = null)");
    // Unbound: unchanged.
    sig = signatureAt(f, typeAt(kSrc, "@tb", "    void'(uvm_config_db::get(null, "));
    REQUIRE(sig);
    CHECK(contains(sig->label, "inout T value"));
    CHECK_FALSE(contains(docOf(*sig), "with "));
}

TEST_CASE("substituteFormals: whole bare identifiers only, not in strings or after :: / .",
          "[specialization]")
{
    const TypeBindings b{{"T", TypeBinding{"my_t", "/x.sv", {1, 0}}}};
    std::vector<std::pair<std::string, std::string>> used;
    CHECK(substituteFormals("T x = \"T\"; p::T y.T TT q #(T)", b, &used) ==
          "my_t x = \"T\"; p::T y.T TT q #(my_t)");
    REQUIRE(used.size() == 1);
    CHECK(bindingsNote(used) == "with T = my_t");
    CHECK(substituteFormals("8'hT T", b) == "8'hT my_t");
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

namespace {
lsp::Array<lsp::CompletionItem> itemsAt(Fixture& f, const Typed& t)
{
    lsp::CompletionParams p;
    p.textDocument.uri   = lsp::DocumentUri::fromPath("/spec.sv");
    p.position.line      = t.line;
    p.position.character = t.col;
    auto r = CompletionProvider::getCompletion(p, f.sdb, t.doc);
    REQUIRE_FALSE(r.isNull());
    return r.get<lsp::Array<lsp::CompletionItem>>();
}

const lsp::CompletionItem* item(const lsp::Array<lsp::CompletionItem>& items,
                                const std::string& label)
{
    for (const auto& it : items)
        if (it.label == label) return &it;
    return nullptr;
}
} // namespace

TEST_CASE("Specialization: completion item detail shows bound types (plan.md §6.45 leftover)",
          "[completion][specialization][phase6.46]")
{
    Fixture f;
    f.ctrl.compile("/spec.sv", kSrc);

    // `::` -- the qualifier's bindings: create's return type and resolve's
    // signature line.
    auto items = itemsAt(f, typeAt(kSrc, "@tb", "    c = my_comp::type_id::"));
    const auto* create = item(items, "create");
    REQUIRE(create != nullptr);
    CHECK(create->detail == "my_comp");
    REQUIRE(create->labelDetails.has_value());
    CHECK(create->labelDetails->detail == "(string name, uvm_component parent)");
    CHECK(CompletionProvider::resolve(*create, f.sdb).detail ==
          "my_comp create(string name, uvm_component parent)");

    // `::` with a written `#(...)`: an argument's type.
    items = itemsAt(f, typeAt(kSrc, "@tb", "    void'(uvm_config_db #(my_comp)::"));
    const auto* get = item(items, "get");
    REQUIRE(get != nullptr);
    CHECK(contains(CompletionProvider::resolve(*get, f.sdb).detail.value_or(""),
                   "inout my_comp value)"));
    const auto* last = item(items, "last_value");
    REQUIRE(last != nullptr);
    CHECK(last->detail == "my_comp");

    // A dot receiver of a specialized type.
    items = itemsAt(f, typeAt(kSrc, "@in_drv", "      fifo."));
    REQUIRE(item(items, "last") != nullptr);
    CHECK(item(items, "last")->detail == "my_item");
    REQUIRE(item(items, "peek") != nullptr);
    CHECK(item(items, "peek")->detail == "my_item");

    // A bare name inherited through `extends uvm_driver #(my_item)`, and
    // through a further level (`leaf_drv extends mid_drv #(my_item)`).
    items = itemsAt(f, typeAt(kSrc, "@in_drv", "      r"));
    REQUIRE(item(items, "req") != nullptr);
    CHECK(item(items, "req")->detail == "my_item");
    REQUIRE(item(items, "rsp") != nullptr);
    CHECK(item(items, "rsp")->detail == "my_item");
    items = itemsAt(f, typeAt(kSrc, "@in_leaf", "      r"));
    REQUIRE(item(items, "req") != nullptr);
    CHECK(item(items, "req")->detail == "my_item");

    // Unbound: the formal stays.
    items = itemsAt(f, typeAt(kSrc, "@in_plain", "      plain_fifo."));
    REQUIRE(item(items, "last") != nullptr);
    CHECK(item(items, "last")->detail == "T");
    items = itemsAt(f, typeAt(kSrc, "@in_plain", "      r"));
    REQUIRE(item(items, "req") != nullptr);
    CHECK(item(items, "req")->detail == "REQ");
}
