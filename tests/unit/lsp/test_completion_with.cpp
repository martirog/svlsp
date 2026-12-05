// Completion inside `with` blocks, constraint blocks and assertions
// (plan.md §6.49): inline constraints (S1), macros that randomize with a
// constraint argument (S2), array-method and covergroup-bin iterators (S3),
// sequence/property/let formals and locals (S4), `$` system tasks and the
// constraint keywords (S5). Also the block scanner and the macro trace
// on their own.
//
// As test_completion_scope.cpp: the source is compiled clean; each case
// types `<text>` on the line marked `// @name` and asks for completion at
// its end (or at `|` when the typed text has one).

#include <catch2/catch_test_macros.hpp>
#include "lsp/block_context.h"
#include "lsp/completion.h"
#include "db/database.h"
#include "db/symbol_database.h"
#include "db/compilation_controller.h"
#include <algorithm>
#include <map>
#include <string>
#include <vector>

namespace {

struct Fixture {
    Database              db{":memory:"};
    SymbolDatabase        sdb{db};
    CompilationController ctrl{sdb};
    Fixture() { db.initSchema(); }
};

struct Item {
    std::string label;
    std::string detail;
};

std::optional<std::vector<Item>> itemsAfter(Fixture& f, const std::string& path,
                                            const std::string& text, const std::string& marker,
                                            std::string typed)
{
    const size_t at = text.find(marker);
    REQUIRE(at != std::string::npos);
    const size_t lineStart = text.rfind('\n', at) + 1;
    const size_t lineEnd   = text.find('\n', at);
    size_t cursor = typed.find('|');
    if (cursor == std::string::npos) cursor = typed.size();
    else typed.erase(cursor, 1);
    const std::string doc = text.substr(0, lineStart) + typed + text.substr(lineEnd);
    const auto line = static_cast<unsigned>(std::count(text.begin(), text.begin() + at, '\n'));
    const std::string before = typed.substr(0, cursor);
    const auto lastNl = before.rfind('\n');
    const auto col = static_cast<unsigned>(
        lastNl == std::string::npos ? before.size() : before.size() - lastNl - 1);
    const auto rows = static_cast<unsigned>(std::count(before.begin(), before.end(), '\n'));

    lsp::CompletionParams p;
    p.textDocument.uri   = lsp::DocumentUri::fromPath(path);
    p.position.line      = line + rows;
    p.position.character = col;
    auto result = CompletionProvider::getCompletion(p, f.sdb, doc);
    if (result.isNull()) return std::nullopt;
    std::vector<Item> items;
    for (auto& item : result.get<lsp::Array<lsp::CompletionItem>>())
        items.push_back({item.label, item.detail.value_or("")});
    return items;
}

std::vector<std::string> labelsAfter(Fixture& f, const std::string& path, const std::string& text,
                                     const std::string& marker, const std::string& typed)
{
    std::vector<std::string> labels;
    if (auto items = itemsAfter(f, path, text, marker, typed))
        for (auto& i : *items) labels.push_back(i.label);
    return labels;
}

bool has(const std::vector<std::string>& labels, const std::string& name)
{
    return std::find(labels.begin(), labels.end(), name) != labels.end();
}

const std::string kSrc =
    "`define w_rand_send(OBJ, PRI=-1, CONS={}) \\\n"
    "  if (!OBJ.randomize() with CONS) $error(\"rand\");\n"
    "`define w_do(OBJ, SEQR=null, PRI=-1, CONS={}) \\\n"
    "  begin `w_rand_send(OBJ, PRI, CONS) end\n"
    "`define w_do_with(OBJ, CONS) `w_do(OBJ, null, -1, CONS)\n"
    "`define w_info(MSG) $display(MSG);\n"
    "class WItem;\n"
    "  rand bit [7:0] w_addr;\n"
    "  rand int       w_len;\n"
    "  local int      w_secret;\n"
    "  WItem          w_next;\n"
    "  constraint c_len {\n"
    "    w_len < 10;\n"
    "                // @con\n"
    "  }\n"
    "endclass\n"
    "class WSeq;\n"
    "  WItem w_req;\n"
    "  WItem w_q[$];\n"
    "  int   w_ints[];\n"
    "  int   w_local;\n"
    "  task body();\n"
    "    WItem found[$];\n"
    "                // @body\n"
    "  endtask\n"
    "endclass\n"
    "module w_m(input logic clk, input logic w_req_sig);\n"
    "  int w_cnt;\n"
    "  covergroup w_cg @(posedge clk);\n"
    "    cp: coverpoint w_cnt {\n"
    "                // @bins\n"
    "    }\n"
    "  endgroup\n"
    "  sequence w_s(logic w_aa, int w_nn = 2);\n"
    "    @(posedge clk) w_aa ##[1:w_nn] w_req_sig;\n"
    "                // @seq\n"
    "  endsequence\n"
    "  property w_p(w_sig, local input int w_lim);\n"
    "    int w_vv;\n"
    "    @(posedge clk) (w_sig, w_vv = w_cnt) |-> ##1 w_vv < w_lim;\n"
    "                // @prop\n"
    "  endproperty\n"
    "  let w_max(w_x, w_y) = (w_x > w_y) ? w_x : w_y;\n"
    "  initial begin\n"
    "                // @init\n"
    "  end\n"
    "endmodule\n";

Fixture& compiled()
{
    static Fixture f;
    static bool done = false;
    if (!done) {
        f.ctrl.compile("/w.sv", kSrc);
        done = true;
    }
    return f;
}

} // namespace

// ---- The scanner ----

TEST_CASE("blockContextAt: which with/constraint/macro block the cursor is in",
          "[completion][with][s49]")
{
    auto at = [](const std::string& text) {
        const size_t c = text.find('|');
        return blockContextAt(text.substr(0, c) + text.substr(c + 1), c);
    };
    using K = BlockContext::Kind;

    auto b = at("task t(); void'(req.randomize() with { addr < 3; | }); endtask");
    REQUIRE(b);
    CHECK(b->kind == K::InlineConstraint);
    REQUIRE(b->object.size() == 1);
    CHECK(b->object[0].name == "req");
    CHECK_FALSE(b->localOnly);

    b = at("begin void'(p.cfg.randomize(null) with {\n  x inside {[0:3], |} ; }); end");
    REQUIRE(b);
    CHECK(b->kind == K::InlineConstraint);
    REQUIRE(b->object.size() == 2);
    CHECK(b->object[1].name == "cfg");

    b = at("begin void'(req.randomize() with (a, b) { | }); end");
    REQUIRE(b);
    CHECK(b->restricted == std::vector<std::string>{"a", "b"});

    b = at("begin void'(std::randomize(v) with { v < | }); end");
    REQUIRE(b);
    CHECK(b->localOnly);
    CHECK(b->object.empty());

    // Comments and strings don't count; a `with` inside a nested `if`.
    b = at("begin void'(req.randomize() with { /* } */ if (x) { \"}\" | } }); end");
    REQUIRE(b);
    CHECK(b->kind == K::InlineConstraint);

    b = at("class C; constraint c_a { foreach (q[i]) { q[i] < | } } endclass");
    REQUIRE(b);
    CHECK(b->kind == K::Constraint);

    b = at("begin r = q.find(x) with (x.addr > | ); end");
    REQUIRE(b);
    CHECK(b->kind == K::ArrayMethod);
    CHECK(b->iterator == "x");
    REQUIRE(b->array.size() == 1);
    CHECK(b->array[0].name == "q");

    b = at("begin r = m.q.sum with (item * | ); end");
    REQUIRE(b);
    CHECK(b->kind == K::ArrayMethod);
    CHECK(b->iterator == "item");
    CHECK(b->array.size() == 2);

    b = at("coverpoint x { bins b[] = {[0:7]} with (item % 2 == | ); }");
    REQUIRE(b);
    CHECK(b->kind == K::CoverBins);

    b = at("begin `uvm_do_with(req, { addr == | ; }) end");
    REQUIRE(b);
    CHECK(b->kind == K::MacroArg);
    CHECK(b->macro == "uvm_do_with");
    CHECK(b->argIndex == 1);
    CHECK(b->args == std::vector<std::string>{"req", "{ addr ==  ; }"});

    // Not a block: a plain statement, a call's argument, past a `begin`.
    CHECK_FALSE(at("begin x = f(a, | ); end"));
    CHECK_FALSE(at("void'(req.randomize() with { a; }); begin x = | end"));
    CHECK_FALSE(at("begin r = q.foo with ( | ); end")); // not an array method
}

TEST_CASE("randomizedArgument follows macro bodies to the randomized object",
          "[completion][with][s49]")
{
    const std::map<std::string, MacroText> macros{
        {"rs", {{"OBJ", "PRI", "CONS"}, "if (!OBJ.randomize() with CONS) $error(\"x\");"}},
        {"do", {{"OBJ", "SEQR", "PRI", "CONS"}, "begin `create(OBJ) `rs(OBJ, PRI, CONS) end"}},
        {"do_with", {{"OBJ", "CONS"}, "`do(OBJ, null, -1, CONS)"}},
        {"plain", {{"OBJ", "C"}, "OBJ.print(C);"}},
        {"loop", {{"A", "B"}, "`loop(A, B)"}},
    };
    const MacroLookup lookup = [&](const std::string& n) -> std::optional<MacroText> {
        auto it = macros.find(n);
        if (it == macros.end()) return std::nullopt;
        return it->second;
    };
    CHECK(randomizedArgument(lookup, "rs", 2) == 0u);
    CHECK(randomizedArgument(lookup, "do", 3) == 0u);
    CHECK(randomizedArgument(lookup, "do_with", 1) == 0u);
    CHECK_FALSE(randomizedArgument(lookup, "do_with", 0));
    CHECK_FALSE(randomizedArgument(lookup, "plain", 1));
    CHECK_FALSE(randomizedArgument(lookup, "loop", 1)); // recursion stops
    CHECK_FALSE(randomizedArgument(lookup, "nope", 0));
}

// ---- S1: inline constraints ----

TEST_CASE("Inline constraint: the object's members come first, then local names",
          "[completion][with][s49]")
{
    auto& f = compiled();
    auto items = itemsAfter(f, "/w.sv", kSrc, "// @body", "void'(w_req.randomize() with { ");
    REQUIRE(items);
    REQUIRE(items->size() > 3);
    CHECK((*items)[0].label.rfind("w_", 0) == 0);
    std::vector<std::string> first;
    for (size_t i = 0; i < 3; ++i) first.push_back((*items)[i].label);
    CHECK(has(first, "w_addr"));
    CHECK(has(first, "w_len"));
    std::vector<std::string> all;
    for (auto& i : *items) all.push_back(i.label);
    CHECK(has(all, "w_local"));     // the call's scope too
    CHECK(has(all, "dist"));        // constraint keywords
    CHECK(has(all, "inside"));
    CHECK_FALSE(has(all, "w_secret")); // local to WItem
    CHECK_FALSE(has(all, "chandle"));

    auto labels = labelsAfter(f, "/w.sv", kSrc, "// @body", "void'(w_req.randomize() with { w_ad");
    CHECK(has(labels, "w_addr"));
}

TEST_CASE("Inline constraint: a dot, `this.`, `local::` and the restricted form",
          "[completion][with][s49]")
{
    auto& f = compiled();
    auto labels =
        labelsAfter(f, "/w.sv", kSrc, "// @body", "void'(w_req.randomize() with { w_next.");
    CHECK(has(labels, "w_addr"));
    labels = labelsAfter(f, "/w.sv", kSrc, "// @body", "void'(w_req.randomize() with { this.");
    CHECK(has(labels, "w_len")); // D1: the object
    labels = labelsAfter(f, "/w.sv", kSrc, "// @body", "void'(w_req.randomize() with { local::w_");
    CHECK(has(labels, "w_local"));
    CHECK_FALSE(has(labels, "w_addr"));
    labels = labelsAfter(f, "/w.sv", kSrc, "// @body",
                         "void'(w_req.randomize() with (w_len) { w_");
    CHECK(has(labels, "w_len"));
    CHECK_FALSE(has(labels, "w_addr"));
    // std::randomize: the names are local.
    labels = labelsAfter(f, "/w.sv", kSrc, "// @body", "void'(std::randomize(w_local) with { w_");
    CHECK(has(labels, "w_local"));
    CHECK_FALSE(has(labels, "w_addr"));
}

// ---- S2: macros ----

TEST_CASE("A macro's constraint argument completes the randomized object's members",
          "[completion][with][s49]")
{
    auto& f = compiled();
    auto labels = labelsAfter(f, "/w.sv", kSrc, "// @body", "`w_do_with(w_req, { w_ad|; })");
    CHECK(has(labels, "w_addr"));
    labels = labelsAfter(f, "/w.sv", kSrc, "// @body", "`w_do(w_req,,, { w_le|; })");
    CHECK(has(labels, "w_len"));
    // A macro that doesn't randomize: the ordinary list.
    labels = labelsAfter(f, "/w.sv", kSrc, "// @body", "`w_info(w_|)");
    CHECK(has(labels, "w_local"));
    CHECK_FALSE(has(labels, "w_addr"));
}

// ---- S3: iterators ----

TEST_CASE("Array methods' and covergroup bins' with: the iterator",
          "[completion][with][s49]")
{
    auto& f = compiled();
    auto items = itemsAfter(f, "/w.sv", kSrc, "// @body", "found = w_q.find with (ite");
    REQUIRE(items);
    CHECK((*items)[0].label == "item");
    CHECK((*items)[0].detail == "WItem");

    auto labels = labelsAfter(f, "/w.sv", kSrc, "// @body", "found = w_q.find with (item.");
    CHECK(has(labels, "w_addr"));
    CHECK(has(labels, "index"));
    labels = labelsAfter(f, "/w.sv", kSrc, "// @body", "found = w_q.find(x) with (x.w_next.");
    CHECK(has(labels, "w_len"));
    CHECK_FALSE(has(labels, "index"));
    labels = labelsAfter(f, "/w.sv", kSrc, "// @body", "w_q.sort(e) with (e.");
    CHECK(has(labels, "w_addr"));
    // An int array's iterator: `index` only.
    labels = labelsAfter(f, "/w.sv", kSrc, "// @body", "void'(w_ints.sum() with (item.");
    CHECK(labels == std::vector<std::string>{"index"});

    labels = labelsAfter(f, "/w.sv", kSrc, "// @bins", "bins b[] = {[0:7]} with (ite");
    CHECK(has(labels, "item"));
}

// ---- S4: assertions ----

TEST_CASE("Sequence, property and let formals and locals are offered inside them",
          "[completion][with][s49]")
{
    auto& f = compiled();
    auto labels = labelsAfter(f, "/w.sv", kSrc, "// @seq", "w_");
    CHECK(has(labels, "w_aa"));
    CHECK(has(labels, "w_nn"));
    CHECK(has(labels, "w_req_sig")); // the module's too
    labels = labelsAfter(f, "/w.sv", kSrc, "// @prop", "w_");
    CHECK(has(labels, "w_sig"));
    CHECK(has(labels, "w_lim"));
    CHECK(has(labels, "w_vv"));
    CHECK_FALSE(has(labels, "w_aa")); // the sequence's
    labels = labelsAfter(f, "/w.sv", kSrc, "// @init", "w_");
    CHECK_FALSE(has(labels, "w_aa"));
    CHECK_FALSE(has(labels, "w_vv"));
    CHECK(has(labels, "w_s"));

    // The rows: Ports with the type as written, a Signal for the local.
    auto rows = f.sdb.findSymbolsInScope("w_m::w_p");
    std::map<std::string, std::pair<std::string, std::string>> byName;
    for (auto& r : rows) byName[r.name] = {r.kind, r.detail};
    CHECK(byName["w_sig"] == std::pair<std::string, std::string>{"Port", "untyped"});
    CHECK(byName["w_lim"] == std::pair<std::string, std::string>{"Port", "local input int"});
    CHECK(byName["w_vv"] == std::pair<std::string, std::string>{"Signal", "int"});
    rows = f.sdb.findSymbolsInScope("w_m::w_max");
    CHECK(rows.size() == 2);
}

// ---- S5: `$` and constraint keywords ----

TEST_CASE("`$` completes system tasks and functions; constraint blocks get their keywords",
          "[completion][with][s49]")
{
    auto& f = compiled();
    auto items = itemsAfter(f, "/w.sv", kSrc, "// @prop", "$ro");
    REQUIRE(items);
    std::vector<std::string> labels;
    for (auto& i : *items) labels.push_back(i.label);
    CHECK(has(labels, "$rose"));
    CHECK(std::all_of(labels.begin(), labels.end(), [](auto& l) { return l[0] == '$'; }));
    labels = labelsAfter(f, "/w.sv", kSrc, "// @init", "$dis");
    CHECK(labels.front() == "$display");

    labels = labelsAfter(f, "/w.sv", kSrc, "// @con", "");
    CHECK(has(labels, "w_addr"));
    CHECK(has(labels, "solve"));
    CHECK(has(labels, "soft"));
    CHECK_FALSE(has(labels, "chandle"));
    CHECK_FALSE(has(labels, "function"));
}

// ---- S4, D3/D4: the formals as symbols ----

#include "lsp/definition.h"
#include "lsp/hover.h"
#include "lsp/references.h"
#include "lsp/signature_help.h"

namespace {
// 0-based (line, character) of the `nth` occurrence of `word` in kSrc.
std::pair<unsigned, unsigned> posOf(const std::string& word, int nth = 1)
{
    size_t at = std::string::npos;
    for (int i = 0; i < nth; ++i) {
        at = kSrc.find(word, at == std::string::npos ? 0 : at + 1);
        REQUIRE(at != std::string::npos);
    }
    const size_t ls = kSrc.rfind('\n', at) + 1;
    return {static_cast<unsigned>(std::count(kSrc.begin(), kSrc.begin() + at, '\n')),
            static_cast<unsigned>(at - ls)};
}
} // namespace

TEST_CASE("A sequence formal: hover, definition and references",
          "[completion][with][s49]")
{
    auto& f = compiled();
    const auto use = posOf("w_aa ##"); // in the body
    lsp::HoverParams hp;
    hp.textDocument.uri = lsp::DocumentUri::fromPath("/w.sv");
    hp.position = {use.first, use.second};
    auto hover = HoverProvider::getHover(hp, f.sdb, kSrc);
    REQUIRE_FALSE(hover.isNull());
    const auto& md = std::get<lsp::MarkupContent>(hover->contents);
    CHECK(md.value.find("w_aa") != std::string::npos);
    CHECK(md.value.find("logic") != std::string::npos);

    lsp::DefinitionParams dp;
    dp.textDocument.uri = hp.textDocument.uri;
    dp.position = hp.position;
    auto def = DefinitionProvider::getDefinition(dp, f.sdb, kSrc);
    REQUIRE_FALSE(def.isNull());
    const auto decl = posOf("w_aa,");
    const auto& loc = std::get<lsp::Location>(def.get<lsp::Definition>());
    CHECK(loc.range.start.line == decl.first);
    CHECK(loc.range.start.character == decl.second);

    std::string name;
    auto occ = ReferencesProvider::findOccurrences(
        f.sdb, "/w.sv", use.first, use.second, kSrc,
        [](const std::string&) { return std::optional<std::string>{kSrc}; }, &name, false);
    REQUIRE(occ);
    CHECK(occ->size() == 2); // the declaration and the one use
}

TEST_CASE("Signature help for a sequence call lists its formals",
          "[completion][with][s49]")
{
    auto& f = compiled();
    const std::string typed = "  assert property (w_s(w_req_sig, ";
    const size_t at = kSrc.find("// @init");
    const size_t ls = kSrc.rfind('\n', at) + 1;
    const size_t le = kSrc.find('\n', at);
    const std::string doc = kSrc.substr(0, ls) + typed + kSrc.substr(le);
    lsp::SignatureHelpParams p;
    p.textDocument.uri = lsp::DocumentUri::fromPath("/w.sv");
    p.position = {static_cast<unsigned>(std::count(kSrc.begin(), kSrc.begin() + at, '\n')),
                  static_cast<unsigned>(typed.size())};
    auto sh = SignatureHelpProvider::getSignatureHelp(p, f.sdb, doc);
    REQUIRE_FALSE(sh.isNull());
    const auto& help = sh.value();
    REQUIRE(help.signatures.size() == 1);
    CHECK(help.signatures[0].label.find("w_aa") != std::string::npos);
    CHECK(help.signatures[0].label.find("w_nn") != std::string::npos);
    CHECK(help.signatures[0].activeParameter.value_or(0) == 1);
}
