#include <catch2/catch_test_macros.hpp>
#include "lsp/completion.h"
#include "lsp/document_symbols.h"
#include "lsp/hover.h"
#include "db/compilation_controller.h"
#include "db/database.h"
#include "db/symbol_database.h"

// Function and task signatures in hover, completion and document symbols
// (plan.md §6.46). Each case compiles real source.

namespace {

struct Fixture {
    Database              db{":memory:"};
    SymbolDatabase        sdb{db};
    CompilationController cc{sdb};
    Fixture() { db.initSchema(); }
};

const std::string kPath = "/sig/sig.sv";

const std::string kSrc =
    "class sig_c;\n"                                                   // 0
    "  // Adds two numbers.\n"                                         // 1
    "  function int sig_add(int a, int b = 8);\n"                      // 2
    "    return a + b;\n"                                              // 3
    "  endfunction\n"                                                  // 4
    "  task sig_run(output bit go);\n"                                 // 5
    "  endtask\n"                                                      // 6
    "  function new(string name);\n"                                   // 7
    "  endfunction\n"                                                  // 8
    "  extern function void sig_ext(int x, ref int q[$]);\n"           // 9
    "  function void sig_long(int first_argument, string second_argument, bit third_argument_xyz);\n" // 10
    "  endfunction\n"                                                  // 11
    "  function void sig_none();\n"                                    // 12
    "  endfunction\n"                                                  // 13
    "  sig_c sig_var;\n"                                               // 14
    "  function void body();\n"                                        // 15
    "    sig_add(1, 2);\n"                                             // 16
    "    sig_\n"                                                       // 17
    "  endfunction\n"                                                  // 18
    "endclass\n"                                                       // 19
    "function void sig_c::sig_ext(int x, ref int q[$]);\n"             // 20
    "endfunction\n";                                                   // 21

template <class P>
P at(unsigned line, unsigned col) {
    P p;
    p.textDocument.uri   = lsp::DocumentUri::fromPath(kPath);
    p.position.line      = line;
    p.position.character = col;
    return p;
}

std::string hoverText(Fixture& f, unsigned line, unsigned col) {
    auto h = HoverProvider::getHover(at<lsp::HoverParams>(line, col), f.sdb, kSrc);
    REQUIRE_FALSE(h.isNull());
    return std::string(std::get<lsp::MarkupContent>(h->contents).value);
}

const lsp::CompletionItem* findItem(const lsp::Array<lsp::CompletionItem>& items,
                                    const std::string& label) {
    for (const auto& it : items)
        if (it.label == label) return &it;
    return nullptr;
}

lsp::Array<lsp::CompletionItem> completeAt(Fixture& f, unsigned line, unsigned col,
                                           bool labelDetails = true) {
    auto r = CompletionProvider::getCompletion(at<lsp::CompletionParams>(line, col), f.sdb, kSrc,
                                               /*fuzzyEnabled=*/true, labelDetails);
    REQUIRE_FALSE(r.isNull());
    return r.get<lsp::Array<lsp::CompletionItem>>();
}

} // namespace

// ---------------------------------------------------------------------------
// S2 -- hover
// ---------------------------------------------------------------------------

TEST_CASE("hover on a function shows its signature, doc and scope", "[lsp][hover][phase6.46]") {
    Fixture f;
    f.cc.compile(kPath, kSrc);
    const std::string h = hoverText(f, 2, 17);
    CHECK(h == "**Function** `int sig_add(int a, int b = 8)`\n\nAdds two numbers.\n\nin *sig_c*");
}

TEST_CASE("hover on a call gives the declaration's text", "[lsp][hover][phase6.46]") {
    Fixture f;
    f.cc.compile(kPath, kSrc);
    CHECK(hoverText(f, 16, 5) == hoverText(f, 2, 17));
}

TEST_CASE("hover on a task, a constructor and a no-argument function", "[lsp][hover][phase6.46]") {
    Fixture f;
    f.cc.compile(kPath, kSrc);
    CHECK(hoverText(f, 5, 8).find("**Task** `sig_run(output bit go)`") == 0);
    CHECK(hoverText(f, 7, 12).find("**Function** `new(string name)`") == 0);
    CHECK(hoverText(f, 12, 18).find("**Function** `void sig_none()`") == 0);
}

TEST_CASE("hover on an extern method shows its arguments once", "[lsp][hover][phase6.46]") {
    Fixture f;
    f.cc.compile(kPath, kSrc);
    const std::string proto = hoverText(f, 9, 24);
    CHECK(proto.find("**Function** `void sig_ext(int x, ref int q[$])`") == 0);
    CHECK(hoverText(f, 20, 22).find("**Function** `void sig_ext(int x, ref int q[$])`") == 0);
}

TEST_CASE("hover on a long signature lays it out one argument per line",
          "[lsp][hover][phase6.46]") {
    Fixture f;
    f.cc.compile(kPath, kSrc);
    const std::string h = hoverText(f, 10, 18);
    CHECK(h ==
          "**Function** `sig_long`\n\n```systemverilog\nvoid sig_long(\n"
          "    int first_argument,\n    string second_argument,\n    bit third_argument_xyz)\n```"
          "\n\nin *sig_c*");
}

TEST_CASE("hover on other kinds is unchanged", "[lsp][hover][phase6.46]") {
    Fixture f;
    f.cc.compile(kPath, kSrc);
    CHECK(hoverText(f, 14, 9) == "**Signal** `sig_var` → `sig_c`\n\nin *sig_c*");
}

// ---------------------------------------------------------------------------
// S3 -- completion
// ---------------------------------------------------------------------------

TEST_CASE("completion items of functions and tasks carry their arguments in labelDetails",
          "[lsp][completion][phase6.46]") {
    Fixture f;
    f.cc.compile(kPath, kSrc);
    const auto items = completeAt(f, 17, 8);

    const auto* add = findItem(items, "sig_add");
    REQUIRE(add != nullptr);
    REQUIRE(add->labelDetails.has_value());
    CHECK(add->labelDetails->detail == "(int a, int b = 8)");
    CHECK(add->detail == "int");

    const auto* run = findItem(items, "sig_run");
    REQUIRE(run != nullptr);
    REQUIRE(run->labelDetails.has_value());
    CHECK(run->labelDetails->detail == "(output bit go)");

    const auto* none = findItem(items, "sig_none");
    REQUIRE(none != nullptr);
    REQUIRE(none->labelDetails.has_value());
    CHECK(none->labelDetails->detail == "()");

    // The extern method: its arguments once.
    const auto* ext = findItem(items, "sig_ext");
    REQUIRE(ext != nullptr);
    REQUIRE(ext->labelDetails.has_value());
    CHECK(ext->labelDetails->detail == "(int x, ref int q[$])");

    const auto* var = findItem(items, "sig_var");
    REQUIRE(var != nullptr);
    CHECK_FALSE(var->labelDetails.has_value());
    CHECK(var->detail == "sig_c");
}

TEST_CASE("a long argument list is cut in labelDetails", "[lsp][completion][phase6.46]") {
    Fixture f;
    f.cc.compile(kPath, kSrc);
    const auto items = completeAt(f, 17, 8);
    const auto* lng = findItem(items, "sig_long");
    REQUIRE(lng != nullptr);
    REQUIRE(lng->labelDetails.has_value());
    const std::string d = *lng->labelDetails->detail;
    CHECK(d.rfind("(int first_argument, ", 0) == 0);
    CHECK(d.size() <= 64);
    CHECK(d.ends_with("…)"));
}

TEST_CASE("without labelDetailsSupport the signature goes in detail", "[lsp][completion][phase6.46]") {
    Fixture f;
    f.cc.compile(kPath, kSrc);
    const auto items = completeAt(f, 17, 8, /*labelDetails=*/false);
    const auto* add = findItem(items, "sig_add");
    REQUIRE(add != nullptr);
    CHECK_FALSE(add->labelDetails.has_value());
    CHECK(add->detail == "int sig_add(int a, int b = 8)");
    const auto* var = findItem(items, "sig_var");
    REQUIRE(var != nullptr);
    CHECK(var->detail == "sig_c");
}

TEST_CASE("resolve gives the full signature line and the doc", "[lsp][completion][phase6.46]") {
    Fixture f;
    f.cc.compile(kPath, kSrc);
    const auto items = completeAt(f, 17, 8);
    const auto* add = findItem(items, "sig_add");
    REQUIRE(add != nullptr);
    const auto r = CompletionProvider::resolve(*add, f.sdb);
    CHECK(r.detail == "int sig_add(int a, int b = 8)");
    REQUIRE(r.documentation.has_value());
    CHECK(std::get<lsp::MarkupContent>(*r.documentation).value == "Adds two numbers.");

    const auto* run = findItem(items, "sig_run");
    REQUIRE(run != nullptr);
    CHECK(CompletionProvider::resolve(*run, f.sdb).detail == "task sig_run(output bit go)");

    const auto* var = findItem(items, "sig_var");
    REQUIRE(var != nullptr);
    CHECK(CompletionProvider::resolve(*var, f.sdb).detail == "sig_c");
}

TEST_CASE("a method reached by dot completion carries its arguments", "[lsp][completion][phase6.46]") {
    Fixture f;
    const std::string src =
        "class dot_c;\n"
        "  function int dot_add(int a, int b);\n"
        "  endfunction\n"
        "endclass\n"
        "module m;\n"
        "  dot_c c;\n"
        "  initial c.\n"
        "endmodule\n";
    f.cc.compile(kPath, src);
    auto r = CompletionProvider::getCompletion(at<lsp::CompletionParams>(6, 12), f.sdb, src);
    REQUIRE_FALSE(r.isNull());
    const auto& items = r.get<lsp::Array<lsp::CompletionItem>>();
    const auto* add = findItem(items, "dot_add");
    REQUIRE(add != nullptr);
    REQUIRE(add->labelDetails.has_value());
    CHECK(add->labelDetails->detail == "(int a, int b)");
}

// ---------------------------------------------------------------------------
// S4 -- document symbols
// ---------------------------------------------------------------------------

TEST_CASE("document symbols show a function's or task's arguments in detail",
          "[lsp][document-symbols][phase6.46]") {
    Fixture f;
    f.cc.compile(kPath, kSrc);
    lsp::DocumentSymbolParams p;
    p.textDocument.uri = lsp::DocumentUri::fromPath(kPath);
    auto r = DocumentSymbolsProvider::getDocumentSymbols(p, f.sdb);
    REQUIRE_FALSE(r.isNull());
    const auto& syms = r.get<lsp::Array<lsp::DocumentSymbol>>();
    auto detailOf = [&](const std::string& name, unsigned line) -> std::string {
        for (const auto& s : syms)
            if (s.name == name && s.selectionRange.start.line == line) return s.detail.value_or("");
        FAIL("no symbol " << name << " on line " << line);
        return "";
    };
    CHECK(detailOf("sig_add", 2) == "int (int a, int b = 8)");
    CHECK(detailOf("sig_run", 5) == "(output bit go)");
    CHECK(detailOf("new", 7) == "(string name)");
    CHECK(detailOf("sig_none", 12) == "void ()");
    CHECK(detailOf("sig_ext", 9) == "void (int x, ref int q[$])");
    CHECK(detailOf("sig_ext", 20) == "void (int x, ref int q[$])");
    CHECK(detailOf("sig_var", 14) == "sig_c");
    CHECK(detailOf("sig_c", 0).empty());
}

TEST_CASE("document symbols take an out-of-block body's arguments from another file",
          "[lsp][document-symbols][phase6.46]") {
    Fixture f;
    // The body file alone: its ports are recorded with it. A class whose
    // prototype is elsewhere and a body with no arguments of its own still
    // read the prototype's.
    const std::string cls =
        "class ob_c;\n"
        "  extern function void ob_f(int x);\n"
        "endclass\n";
    const std::string body = "function void ob_c::ob_f(int x);\nendfunction\n";
    f.cc.compile("/sig/ob_c.sv", cls);
    f.cc.compile("/sig/ob_body.sv", body);
    lsp::DocumentSymbolParams p;
    p.textDocument.uri = lsp::DocumentUri::fromPath("/sig/ob_body.sv");
    auto r = DocumentSymbolsProvider::getDocumentSymbols(p, f.sdb);
    REQUIRE_FALSE(r.isNull());
    const auto& syms = r.get<lsp::Array<lsp::DocumentSymbol>>();
    bool found = false;
    for (const auto& s : syms)
        if (s.name == "ob_f") {
            found = true;
            CHECK(s.detail.value_or("") == "void (int x)");
        }
    CHECK(found);
}
