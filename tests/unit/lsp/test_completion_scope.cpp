// `::` scope completion (plan.md §6.44 S1): `pkg::`, `C::`, `pkg::C::`,
// `C#(...)::`, `C::type_id::`, `$unit::`, `std::`.
//
// The source is compiled clean; each case then types `<text>` on a blank
// line marked `// @name` (the document text only -- the DB still holds the
// clean compile) and asks for completion at the end of it.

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

lsp::CompletionParams makeParams(std::string_view path, unsigned line, unsigned col)
{
    lsp::CompletionParams p;
    p.textDocument.uri   = lsp::DocumentUri::fromPath(path);
    p.position.line      = line;
    p.position.character = col;
    return p;
}

// Completion after typing `typed` on the line holding `marker` (replacing
// that line). nullopt when the server returns null. With `trigger`, the
// request says it was triggered by that character (plan.md §6.44 S3).
std::optional<std::vector<std::string>> labelsAfter(Fixture& f, const std::string& path,
                                                    const std::string& text,
                                                    const std::string& marker,
                                                    const std::string& typed,
                                                    const std::string& trigger = "")
{
    const size_t at = text.find(marker);
    REQUIRE(at != std::string::npos);
    const size_t lineStart = text.rfind('\n', at) + 1;
    const size_t lineEnd   = text.find('\n', at);
    const std::string doc  = text.substr(0, lineStart) + typed + text.substr(lineEnd);
    const auto line = static_cast<unsigned>(std::count(text.begin(), text.begin() + at, '\n'));
    const auto lastNl = typed.rfind('\n');
    const auto col = static_cast<unsigned>(
        lastNl == std::string::npos ? typed.size() : typed.size() - lastNl - 1);
    const auto rows = static_cast<unsigned>(std::count(typed.begin(), typed.end(), '\n'));

    auto params = makeParams(path, line + rows, col);
    if (!trigger.empty())
        params.context = lsp::CompletionContext{lsp::CompletionTriggerKind::TriggerCharacter, trigger};
    auto result = CompletionProvider::getCompletion(params, f.sdb, doc);
    if (result.isNull()) return std::nullopt;
    std::vector<std::string> labels;
    for (auto& item : result.get<lsp::Array<lsp::CompletionItem>>())
        labels.emplace_back(item.label);
    return labels;
}

bool has(const std::vector<std::string>& labels, const std::string& name)
{
    return std::find(labels.begin(), labels.end(), name) != labels.end();
}

const std::string kSrc =
    "package sc_other;\n"
    "  function int sc_of(); return 0; endfunction\n"
    "endpackage\n"
    "package sc_p;\n"
    "  import sc_other::*;\n"
    "  function int sc_pf(); return 0; endfunction\n"
    "  task sc_pt(); endtask\n"
    "  class ScReg;\n"
    "    static function int create(); return 0; endfunction\n"
    "  endclass\n"
    "  class ScBase;\n"
    "    int sc_bpub;\n"
    "    local int sc_bloc;\n"
    "    protected int sc_bprot;\n"
    "    static function ScBase sc_get(); return null; endfunction\n"
    "    typedef int sc_bint_t;\n"
    "    static int sc_bscount;\n"
    "    const static int sc_bcs = 1;\n"
    "    function static int sc_blife(); return 0; endfunction\n"
    "    extern static function int sc_bext();\n"
    "    local static int sc_blocs;\n"
    "    static ScBase sc_binst;\n"
    "  endclass\n"
    "  function int ScBase::sc_bext(); return 0; endfunction\n"
    "  class ScDer extends ScBase;\n"
    "    typedef ScReg type_id;\n"
    "    int sc_dpub;\n"
    "    function void sc_dm();\n"
    "                // @in_der\n"
    "    endfunction\n"
    "  endclass\n"
    "  int sc_pv;\n"
    "  ScDer sc_pobj;\n"
    "  typedef enum {SC_A, SC_B} sc_e;\n"
    "endpackage\n"
    "class ScTop;\n"
    "  static int sc_tcount;\n"
    "endclass\n"
    "class ScParam #(type T = int);\n"
    "  static int sc_ppv;\n"
    "endclass\n"
    "function int sc_unitf(); return 0; endfunction\n"
    "module sc_m;\n"
    "  import sc_p::*;\n"
    "  int x;\n"
    "  initial begin\n"
    "                // @m\n"
    "  end\n"
    "endmodule\n"
    "virtual class ScOob;\n"
    "  extern function void oob_a();\n"
    "  extern function void oob_b();\n"
    "  extern task oob_t();\n"
    "  extern function new();\n"
    "  function void oob_in(); endfunction\n"
    "  pure virtual function void oob_pv();\n"
    "endclass\n"
    "function void ScOob::oob_b(); endfunction\n"
    "class ScOobD extends ScOob;\n"
    "  extern function void oob_d();\n"
    "endclass\n"
    "                // @top\n";

} // namespace

TEST_CASE("Scope completion: pkg:: offers the package's own declarations only",
          "[completion][scope_completion]")
{
    Fixture f;
    f.ctrl.compile("/sc.sv", kSrc);
    auto l = labelsAfter(f, "/sc.sv", kSrc, "@m", "    x = sc_p::");
    REQUIRE(l);
    CHECK(has(*l, "sc_pf"));
    CHECK(has(*l, "sc_pt"));
    CHECK(has(*l, "ScBase"));
    CHECK(has(*l, "ScDer"));
    CHECK(has(*l, "sc_pv"));
    CHECK(has(*l, "sc_e"));
    CHECK(has(*l, "SC_A"));
    // What sc_p imports isn't reachable through sc_p:: (26.3).
    CHECK_FALSE(has(*l, "sc_of"));
    // No class members, no other scope's names, no keywords.
    CHECK_FALSE(has(*l, "sc_bpub"));
    CHECK_FALSE(has(*l, "sc_unitf"));
    CHECK_FALSE(has(*l, "x"));
    CHECK_FALSE(has(*l, "begin"));
    CHECK_FALSE(has(*l, "module"));
}

TEST_CASE("Scope completion: the typed prefix after :: filters", "[completion][scope_completion]")
{
    Fixture f;
    f.ctrl.compile("/sc.sv", kSrc);
    auto l = labelsAfter(f, "/sc.sv", kSrc, "@m", "    x = sc_p::sc_pf");
    REQUIRE(l);
    CHECK(has(*l, "sc_pf"));
    CHECK_FALSE(has(*l, "ScBase"));
}

TEST_CASE("Scope completion: C:: from outside the class hierarchy offers static members and "
          "types only (8.23), never local or protected ones",
          "[completion][scope_completion]")
{
    Fixture f;
    f.ctrl.compile("/sc.sv", kSrc);
    for (const std::string typed : {"    x = sc_p::ScBase::", "    x = ScBase::"}) {
        INFO(typed);
        auto l = labelsAfter(f, "/sc.sv", kSrc, "@m", typed);
        REQUIRE(l);
        CHECK(has(*l, "sc_get"));
        CHECK(has(*l, "sc_bscount"));
        CHECK(has(*l, "sc_bcs"));  // `const static`: static as the declaration's lifetime
        CHECK(has(*l, "sc_bext")); // static through its extern prototype
        CHECK(has(*l, "sc_bint_t"));
        // Instance members; a method's own `static` lifetime isn't class-static.
        CHECK_FALSE(has(*l, "sc_bpub"));
        CHECK_FALSE(has(*l, "sc_blife"));
        CHECK_FALSE(has(*l, "sc_blocs")); // static but local
        CHECK_FALSE(has(*l, "sc_bloc"));
        CHECK_FALSE(has(*l, "sc_bprot"));
        CHECK_FALSE(has(*l, "randomize")); // an instance method, not via ::
        CHECK_FALSE(has(*l, "new"));
        CHECK_FALSE(has(*l, "sc_pf"));
    }
}

TEST_CASE("Scope completion: Base:: inside a subclass offers protected and instance members, "
          "and C:: includes inherited static ones",
          "[completion][scope_completion]")
{
    Fixture f;
    f.ctrl.compile("/sc.sv", kSrc);
    auto l = labelsAfter(f, "/sc.sv", kSrc, "@in_der", "      ScBase::");
    REQUIRE(l);
    CHECK(has(*l, "sc_bprot"));
    CHECK(has(*l, "sc_bpub"));  // an instance member, from a subclass
    CHECK(has(*l, "sc_blife"));
    CHECK_FALSE(has(*l, "sc_bloc"));
    CHECK_FALSE(has(*l, "sc_blocs"));

    l = labelsAfter(f, "/sc.sv", kSrc, "@m", "    x = sc_p::ScDer::");
    REQUIRE(l);
    CHECK(has(*l, "type_id"));
    CHECK(has(*l, "sc_get"));     // inherited, static
    CHECK(has(*l, "sc_bscount")); // inherited, static
    CHECK_FALSE(has(*l, "sc_dpub"));
    CHECK_FALSE(has(*l, "sc_dm"));
    CHECK_FALSE(has(*l, "sc_bprot"));
}

TEST_CASE("Scope completion: a class-scoped typedef is followed (C::type_id::)",
          "[completion][scope_completion]")
{
    Fixture f;
    f.ctrl.compile("/sc.sv", kSrc);
    auto l = labelsAfter(f, "/sc.sv", kSrc, "@m", "    x = sc_p::ScDer::type_id::");
    REQUIRE(l);
    CHECK(has(*l, "create"));
    CHECK_FALSE(has(*l, "sc_dpub"));
}

TEST_CASE("Scope completion: C#(...):: skips the parameters, across spaces and a line break",
          "[completion][scope_completion]")
{
    Fixture f;
    f.ctrl.compile("/sc.sv", kSrc);
    auto l = labelsAfter(f, "/sc.sv", kSrc, "@m", "    x = ScParam #(.T(byte)) ::\n      ");
    REQUIRE(l);
    CHECK(has(*l, "sc_ppv"));
    CHECK(has(*l, "T"));
}

TEST_CASE("Scope completion: $unit:: offers compilation-unit declarations, not design units "
          "or packages",
          "[completion][scope_completion]")
{
    Fixture f;
    f.ctrl.compile("/sc.sv", kSrc);
    auto l = labelsAfter(f, "/sc.sv", kSrc, "@m", "    x = $unit::");
    REQUIRE(l);
    CHECK(has(*l, "ScTop"));
    CHECK(has(*l, "sc_unitf"));
    CHECK_FALSE(has(*l, "sc_m"));
    CHECK_FALSE(has(*l, "sc_p"));
    CHECK_FALSE(has(*l, "sc_pf"));

    l = labelsAfter(f, "/sc.sv", kSrc, "@m", "    x = $unit::ScTop::");
    REQUIRE(l);
    CHECK(has(*l, "sc_tcount"));
}

TEST_CASE("Scope completion: std:: offers the built-in package", "[completion][scope_completion]")
{
    Fixture f;
    f.ctrl.compile("/sc.sv", kSrc);
    auto l = labelsAfter(f, "/sc.sv", kSrc, "@m", "    void'(std::");
    REQUIRE(l);
    CHECK(has(*l, "randomize"));
    CHECK(has(*l, "process"));
    CHECK(has(*l, "semaphore"));
    CHECK(has(*l, "mailbox"));
}

TEST_CASE("Scope completion: an unknown qualifier or member gives nothing, not the bare list",
          "[completion][scope_completion]")
{
    Fixture f;
    f.ctrl.compile("/sc.sv", kSrc);
    CHECK_FALSE(labelsAfter(f, "/sc.sv", kSrc, "@m", "    x = no_such_pkg::"));
    CHECK_FALSE(labelsAfter(f, "/sc.sv", kSrc, "@m", "    x = sc_p::NoClass::"));
    CHECK_FALSE(labelsAfter(f, "/sc.sv", kSrc, "@m", "    x = sc_p::sc_pv::"));
    // Inside a comment: prose.
    CHECK_FALSE(labelsAfter(f, "/sc.sv", kSrc, "@m", "    // sc_p::"));
}

TEST_CASE("Scope completion: a single colon still gets bare-name completion",
          "[completion][scope_completion]")
{
    Fixture f;
    f.ctrl.compile("/sc.sv", kSrc);
    auto l = labelsAfter(f, "/sc.sv", kSrc, "@m", "    x = x ? x : s");
    REQUIRE(l);
    CHECK(has(*l, "sc_pf")); // imported into sc_m: a bare name here
}

TEST_CASE("Scope completion: a trigger character opens :: and member completion only "
          "(plan.md §6.44 S3)",
          "[completion][scope_completion][trigger]")
{
    Fixture f;
    f.ctrl.compile("/sc.sv", kSrc);
    // The second `:` of `::`, and a `.` after a receiver: the lists.
    auto l = labelsAfter(f, "/sc.sv", kSrc, "@m", "    x = sc_p::", ":");
    REQUIRE(l);
    CHECK(has(*l, "sc_pf"));
    l = labelsAfter(f, "/sc.sv", kSrc, "@in_der", "      sc_get().", ".");
    REQUIRE(l);
    CHECK(has(*l, "sc_bpub"));
    // Anywhere else: nothing, not the bare-name list.
    CHECK_FALSE(labelsAfter(f, "/sc.sv", kSrc, "@m", "    x = sc_p:", ":"));
    CHECK_FALSE(labelsAfter(f, "/sc.sv", kSrc, "@m", "    x = x ? x :", ":"));
    CHECK_FALSE(labelsAfter(f, "/sc.sv", kSrc, "@m", "    x = x[3:", ":"));
    CHECK_FALSE(labelsAfter(f, "/sc.sv", kSrc, "@m", "    begin :", ":"));
    CHECK_FALSE(labelsAfter(f, "/sc.sv", kSrc, "@m", "    x = 1.", "."));
    CHECK_FALSE(labelsAfter(f, "/sc.sv", kSrc, "@m", "    sc_m u(.", "."));
    CHECK_FALSE(labelsAfter(f, "/sc.sv", kSrc, "@m", "    // a.", "."));
    // Typed or invoked by hand, a single `:` still gets bare-name completion.
    l = labelsAfter(f, "/sc.sv", kSrc, "@m", "    x = x ? x :");
    REQUIRE(l);
    CHECK(has(*l, "sc_pf"));
}

// ---------------------------------------------------------------------------
// A `::`-qualified head in a dot chain (plan.md §6.44 S4)
// ---------------------------------------------------------------------------

TEST_CASE("Dot completion: a ::-qualified call or variable heads the chain",
          "[completion][scope_completion][qualified_head]")
{
    Fixture f;
    f.ctrl.compile("/sc.sv", kSrc);
    for (const std::string typed :
         {"    x = ScBase::sc_get().", "    x = sc_p::ScBase::sc_get().", "    x = ScBase::sc_binst.",
          "    x = sc_p::ScDer::sc_get().", "    x = sc_p::ScBase::sc_get().sc_get().",
          "    x = ScBase :: sc_get()."}) {
        INFO(typed);
        auto l = labelsAfter(f, "/sc.sv", kSrc, "@m", typed);
        REQUIRE(l);
        CHECK(has(*l, "sc_bpub")); // an instance member, through an instance
        CHECK(has(*l, "randomize"));
        CHECK_FALSE(has(*l, "sc_bprot"));
        CHECK_FALSE(has(*l, "sc_pf")); // not the bare-name list
    }

    auto l = labelsAfter(f, "/sc.sv", kSrc, "@m", "    x = sc_p::sc_pobj.");
    REQUIRE(l);
    CHECK(has(*l, "sc_dpub"));
    CHECK(has(*l, "sc_bpub"));

    // Triggered by the `.`, too.
    l = labelsAfter(f, "/sc.sv", kSrc, "@m", "    x = ScBase::sc_get().", ".");
    REQUIRE(l);
    CHECK(has(*l, "sc_bpub"));
}

TEST_CASE("Dot completion: a qualified head that names nothing gives nothing",
          "[completion][scope_completion][qualified_head]")
{
    Fixture f;
    f.ctrl.compile("/sc.sv", kSrc);
    CHECK_FALSE(labelsAfter(f, "/sc.sv", kSrc, "@m", "    x = ScBase::no_such().", "."));
    CHECK_FALSE(labelsAfter(f, "/sc.sv", kSrc, "@m", "    x = no_pkg::sc_get().", "."));
    // sc_pf is a bare name in sc_m, but ScBase has no sc_pf: not the bare one.
    CHECK_FALSE(labelsAfter(f, "/sc.sv", kSrc, "@m", "    x = ScBase::sc_pf().", "."));
    CHECK_FALSE(labelsAfter(f, "/sc.sv", kSrc, "@m", "    x = f(1)::sc_get().", "."));
}

TEST_CASE("Resolution: a member after a ::-qualified head resolves exactly",
          "[completion][scope_completion][qualified_head]")
{
    Fixture f;
    f.ctrl.compile("/sc.sv", kSrc);
    const std::string marker = "                // @m";
    std::string doc = kSrc;
    const std::string typed = "    x = sc_p::ScBase::sc_get().sc_bpub;";
    doc.replace(doc.find(marker), marker.size(), typed);
    const auto line = static_cast<unsigned>(
        std::count(doc.begin(), doc.begin() + doc.find(typed), '\n'));
    auto r = resolveSymbolAt(f.sdb, "/sc.sv", doc, line, static_cast<unsigned>(typed.find("sc_bpub")));
    REQUIRE(r);
    CHECK(r->exact);
    CHECK(r->row.name == "sc_bpub");
    CHECK(r->row.scope == "sc_p::ScBase");
}

namespace {
const std::string kExportSrc =
    "package scx_a;\n"
    "  typedef int scx_t;\n"
    "  class ScxC; endclass\n"
    "  function int scx_f(); return 0; endfunction\n"
    "endpackage\n"
    "package scx_one;\n"            // re-exports scx_t by name only
    "  import scx_a::scx_t;\n"
    "  export scx_a::scx_t;\n"
    "  import scx_a::ScxC;\n"
    "  int scx_own;\n"
    "endpackage\n"
    "package scx_all;\n"            // re-exports all of scx_a
    "  import scx_a::*;\n"
    "  export scx_a::*;\n"
    "endpackage\n"
    "package scx_chain;\n"          // re-exports what scx_one exports
    "  export scx_one::*;\n"
    "endpackage\n"
    "module scx_m;\n"
    "  int x;\n"
    "  initial begin\n"
    "                // @m\n"
    "  end\n"
    "endmodule\n";
} // namespace

TEST_CASE("Scope completion: pkg:: also offers what the package re-exports",
          "[completion][scope_completion][export]")
{
    Fixture f;
    f.ctrl.compile("/scx.sv", kExportSrc);
    auto one = labelsAfter(f, "/scx.sv", kExportSrc, "@m", "    x = scx_one::");
    REQUIRE(one);
    CHECK(has(*one, "scx_own"));
    CHECK(has(*one, "scx_t"));        // export scx_a::scx_t
    CHECK_FALSE(has(*one, "ScxC"));   // imported, not exported
    CHECK_FALSE(has(*one, "scx_f"));
    auto all = labelsAfter(f, "/scx.sv", kExportSrc, "@m", "    x = scx_all::");
    REQUIRE(all);
    CHECK(has(*all, "scx_t"));
    CHECK(has(*all, "ScxC"));
    CHECK(has(*all, "scx_f"));
    auto chain = labelsAfter(f, "/scx.sv", kExportSrc, "@m", "    x = scx_chain::");
    REQUIRE(chain);
    CHECK(has(*chain, "scx_own"));    // scx_one's own member
    CHECK(has(*chain, "scx_t"));      // and what scx_one re-exports
    CHECK_FALSE(has(*chain, "ScxC"));
}

TEST_CASE("Resolution: pkg::name of a re-exported name resolves to its declaration",
          "[completion][scope_completion][export]")
{
    Fixture f;
    f.ctrl.compile("/scx.sv", kExportSrc);
    auto resolveTyped = [&](const std::string& typed, const std::string& word) {
        const std::string marker = "                // @m";
        std::string doc = kExportSrc;
        doc.replace(doc.find(marker), marker.size(), typed);
        const auto line = static_cast<unsigned>(
            std::count(doc.begin(), doc.begin() + doc.find(typed), '\n'));
        return resolveSymbolAt(f.sdb, "/scx.sv", doc, line,
                               static_cast<unsigned>(typed.rfind(word)));
    };
    for (const char* q : {"scx_one", "scx_all", "scx_chain"}) {
        auto r = resolveTyped(std::string("    x = ") + q + "::scx_t'(1);", "scx_t");
        INFO(q);
        REQUIRE(r);
        CHECK(r->row.name == "scx_t");
        CHECK(r->row.scope == "scx_a");
    }
    auto f1 = resolveTyped("    x = scx_all::scx_f();", "scx_f");
    REQUIRE(f1);
    CHECK(f1->row.scope == "scx_a");
}

// ---------------------------------------------------------------------------
// Out-of-block method bodies (plan.md §6.44 S5)
// ---------------------------------------------------------------------------

namespace {
long indexOf(const std::vector<std::string>& labels, const std::string& name)
{
    auto it = std::find(labels.begin(), labels.end(), name);
    return it == labels.end() ? -1 : static_cast<long>(it - labels.begin());
}
} // namespace

TEST_CASE("Out-of-block body: function C:: offers C's own function prototypes, bodiless first",
          "[completion][scope_completion][out_of_block]")
{
    Fixture f;
    f.ctrl.compile("/sc.sv", kSrc);
    for (const std::string typed :
         {"function void ScOob::", "function automatic void ScOob::", "function ScOob::",
          "function logic signed [7:0]\n  ScOob::", "function sc_p::ScBase ScOob::"}) {
        INFO(typed);
        auto l = labelsAfter(f, "/sc.sv", kSrc, "@top", typed);
        REQUIRE(l);
        CHECK(has(*l, "oob_a"));
        CHECK(has(*l, "oob_b"));
        CHECK(has(*l, "new"));
        CHECK(has(*l, "oob_pv")); // can't be told from extern; offered
        CHECK_FALSE(has(*l, "oob_t"));  // a task
        CHECK_FALSE(has(*l, "oob_in")); // defined in the class
        CHECK_FALSE(has(*l, "oob_d"));  // a subclass's
        // oob_b already has a body: after the bodiless ones.
        CHECK(indexOf(*l, "oob_a") < indexOf(*l, "oob_b"));
        CHECK(indexOf(*l, "new") < indexOf(*l, "oob_b"));
    }
}

TEST_CASE("Out-of-block body: task C:: offers tasks; a subclass offers its own only",
          "[completion][scope_completion][out_of_block]")
{
    Fixture f;
    f.ctrl.compile("/sc.sv", kSrc);
    auto l = labelsAfter(f, "/sc.sv", kSrc, "@top", "task ScOob::");
    REQUIRE(l);
    CHECK(*l == std::vector<std::string>{"oob_t"});

    l = labelsAfter(f, "/sc.sv", kSrc, "@top", "function void ScOobD::");
    REQUIRE(l);
    CHECK(*l == std::vector<std::string>{"oob_d"});

    // A packaged class, a static extern prototype with its body written.
    l = labelsAfter(f, "/sc.sv", kSrc, "@top", "function int sc_p::ScBase::", ":");
    REQUIRE(l);
    CHECK(has(*l, "sc_bext"));
    CHECK_FALSE(has(*l, "sc_get"));
}

TEST_CASE("Out-of-block body: a statement's C:: is not a header",
          "[completion][scope_completion][out_of_block]")
{
    Fixture f;
    f.ctrl.compile("/sc.sv", kSrc);
    // In sc_m: ScOob:: from outside its hierarchy, the S2 rule (no statics
    // here, so nothing).
    CHECK_FALSE(labelsAfter(f, "/sc.sv", kSrc, "@m", "    x = ScOob::"));
    auto l = labelsAfter(f, "/sc.sv", kSrc, "@m", "    x = sc_p::ScBase::");
    REQUIRE(l);
    CHECK(has(*l, "sc_get"));
}

// ---------------------------------------------------------------------------
// Built-in methods on real declarations (plan.md §6.70): the §6.13 cases in
// test_completion.cpp hand the DB rows with their container tag; these
// compile the source, as the server does.
// ---------------------------------------------------------------------------

namespace {
const std::string kBuiltinSrc =
    "typedef int q_t[$];\n"
    "typedef int aa_t[string];\n"
    "typedef string str_t;\n"
    "typedef mailbox #(int) mb_t;\n"
    "typedef enum {BI_RED, BI_GREEN} bi_color_e;\n"
    "typedef struct { int sq[$]; string ss; } bi_st_t;\n"
    "class BiItem; rand int r; int v; constraint c1 { r < 4; } endclass\n"
    "class BiHolder; int hq[$]; mailbox #(BiItem) hmb; endclass\n"
    "typedef BiItem item_q_t[$];\n"
    "typedef q_t q2_t;\n"
    "class Bi;\n"
    "  int cq[$];\n"
    "  int caa[string];\n"
    "  BiItem ciq[$];\n"
    "  BiItem caai[int];\n"
    "  int cqq[$][$];\n"
    "  int cdyn[];\n"
    "  bit [7:0] cfix[4];\n"
    "  mailbox #(BiItem) cmb;\n"
    "  mailbox cmb0;\n"
    "  std::mailbox #(int) smb;\n"
    "  semaphore csem;\n"
    "  std::semaphore ssem;\n"
    "  string cs;\n"
    "  event cev;\n"
    "  BiHolder h;\n"
    "  q_t ctq;\n"
    "  aa_t ctaa;\n"
    "  str_t ctstr;\n"
    "  mb_t ctmb;\n"
    "  bi_color_e col;\n"
    "  bi_st_t st;\n"
    "  BiItem ci;\n"
    "  covergroup cg; coverpoint col; endgroup\n"
    "  item_q_t ctiq;\n"
    "  q2_t ctq2;\n"
    "  enum {BI_E1, BI_E2} inl;\n"
    "  cg cgi;\n"
    "  function void run(int aq[$], ref mailbox #(int) amb);\n"
    "    int lq[$];\n"
    "    mailbox #(int) lmb = new();\n"
    "    automatic int laa[int];\n"
    "    process lp = process::self();\n"
    "                // @f\n"
    "  endfunction\n"
    "  task trun(); int tq[$]; string ts;\n"
    "                // @t\n"
    "  endtask\n"
    "endclass\n"
    "module bim;\n"
    "  int mq[$];\n"
    "  mailbox #(int) mmb = new();\n"
    "  initial begin\n"
    "    int iq[$];\n"
    "    string is;\n"
    "                // @m\n"
    "  end\n"
    "endmodule\n";

struct BuiltinCase { const char* marker; const char* typed; std::vector<const char*> want, not_want; };

void checkBuiltinCases(const std::vector<BuiltinCase>& cases)
{
    Fixture f;
    f.ctrl.compile("/bi.sv", kBuiltinSrc);
    for (const auto& c : cases) {
        INFO(c.typed);
        auto l = labelsAfter(f, "/bi.sv", kBuiltinSrc, c.marker, c.typed, ".");
        REQUIRE(l);
        for (const char* w : c.want) CHECK(has(*l, w));
        for (const char* w : c.not_want) CHECK_FALSE(has(*l, w));
    }
}
} // namespace

TEST_CASE("Built-in completion: containers, mailboxes, semaphores, strings, events and "
          "processes declared in classes, subroutines, modules and blocks",
          "[completion][dot][builtin]")
{
    checkBuiltinCases({
        {"@f", "    cq.", {"push_back", "pop_front", "size", "find"}, {"exists", "try_get"}},
        {"@f", "    caa.", {"exists", "num", "first"}, {"push_back"}},
        {"@f", "    ciq.", {"push_back"}, {"v"}},
        {"@f", "    ciq[0].", {"v", "r"}, {"push_back"}},
        {"@f", "    caai[1].", {"v"}, {"exists"}},
        {"@f", "    cqq[0].", {"push_back"}, {}},
        {"@f", "    cdyn.", {"delete", "size"}, {"push_back"}},
        {"@f", "    cfix.", {"sum", "sort"}, {"delete"}},
        {"@f", "    cmb.", {"put", "get", "try_get", "num"}, {"push_back"}},
        {"@f", "    cmb0.", {"try_put"}, {}},
        {"@f", "    smb.", {"put"}, {}},
        {"@f", "    csem.", {"get", "put", "try_get"}, {"num"}},
        {"@f", "    ssem.", {"get"}, {}},
        {"@f", "    cs.", {"len", "toupper", "substr"}, {}},
        {"@f", "    cev.", {"triggered"}, {}},
        {"@f", "    h.hq.", {"push_back"}, {}},
        {"@f", "    h.hmb.", {"put"}, {}},
        {"@f", "    this.cq.", {"push_back"}, {}},
        {"@f", "    ci.", {"randomize", "v"}, {}},
        {"@f", "    aq.", {"push_back"}, {}},
        {"@f", "    amb.", {"put"}, {}},
        {"@f", "    lq.", {"push_back"}, {}},
        {"@f", "    lmb.", {"put"}, {}},
        {"@f", "    laa.", {"exists"}, {}},
        {"@f", "    lp.", {"status", "kill"}, {}},
        {"@f", "    cq.pu", {"push_back"}, {}},
        {"@t", "    tq.", {"push_back"}, {}},
        {"@t", "    ts.", {"len"}, {}},
        {"@m", "    mq.", {"push_back"}, {}},
        {"@m", "    mmb.", {"put"}, {}},
        {"@m", "    iq.", {"push_back"}, {}},
        {"@m", "    is.", {"len"}, {}},
    });
}

TEST_CASE("Built-in completion: a container, mailbox or string declared through a typedef",
          "[completion][dot][builtin]")
{
    checkBuiltinCases({
        {"@f", "    ctq.", {"push_back"}, {"exists"}},
        {"@f", "    ctaa.", {"exists"}, {"push_back"}},
        {"@f", "    ctstr.", {"len"}, {}},
        {"@f", "    ctmb.", {"try_get"}, {}},
        {"@f", "    ctq2.", {"push_back"}, {}},     // a typedef of a typedef
        {"@f", "    ctiq.", {"push_back"}, {"v"}},  // a typedef'd queue of a class
        {"@f", "    ctiq[0].", {"v", "randomize"}, {"push_back"}},
    });
}

TEST_CASE("Built-in completion: enum methods", "[completion][dot][builtin]")
{
    checkBuiltinCases({
        {"@f", "    col.", {"first", "last", "next", "prev", "num", "name"}, {"push_back"}},
        {"@f", "    inl.", {"next", "name"}, {}}, // an inline enum
    });
}

TEST_CASE("Built-in completion: a struct member that is a queue or a string",
          "[completion][dot][builtin]")
{
    checkBuiltinCases({
        {"@f", "    st.", {"sq", "ss"}, {}},
        {"@f", "    st.sq.", {"push_back"}, {}},
        {"@f", "    st.ss.", {"len"}, {}},
    });
}

TEST_CASE("Built-in completion: rand_mode on a rand member, constraint_mode on a constraint",
          "[completion][dot][builtin]")
{
    checkBuiltinCases({
        {"@f", "    ci.r.", {"rand_mode"}, {}},
        {"@f", "    ci.c1.", {"constraint_mode"}, {}},
    });
}

TEST_CASE("Built-in completion: covergroup methods", "[completion][dot][builtin]")
{
    checkBuiltinCases({
        {"@f", "    cg.", {"sample", "get_coverage", "start", "stop"}, {}}, // embedded: its instance
        {"@f", "    cgi.", {"sample", "get_inst_coverage"}, {}},
        {"@f", "    this.cg.", {"sample"}, {}},
    });
}
