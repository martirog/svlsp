#include <catch2/catch_test_macros.hpp>
#include "lsp/symbol_utils.h"
#include "db/symbol_database.h"
#include <filesystem>
#include <fstream>
#include <vector>

// ---------------------------------------------------------------------------
// wordAtPosition
// ---------------------------------------------------------------------------

TEST_CASE("wordAtPosition: extracts word at cursor", "[symbol_utils]")
{
    // 0-based line 0, "module adder"
    //                   0123456789...
    CHECK(wordAtPosition("module adder", 0, 0) == "module");
    CHECK(wordAtPosition("module adder", 0, 2) == "module"); // mid-word
    CHECK(wordAtPosition("module adder", 0, 7) == "adder");
    CHECK(wordAtPosition("module adder", 0, 11) == "adder");  // last char
}

TEST_CASE("wordAtPosition: works on multi-line text", "[symbol_utils]")
{
    const std::string src = "module adder (\n  input clk\n);\nendmodule";
    // line 0: "module adder ("
    CHECK(wordAtPosition(src, 0, 7)  == "adder");
    // line 1: "  input clk"
    CHECK(wordAtPosition(src, 1, 8)  == "clk");
    // line 2: ");"
    CHECK(wordAtPosition(src, 2, 0)  == "");
    // line 3: "endmodule"
    CHECK(wordAtPosition(src, 3, 0)  == "endmodule");
}

TEST_CASE("wordAtPosition: returns empty on out-of-range positions", "[symbol_utils]")
{
    CHECK(wordAtPosition("module", 1, 0) == ""); // line 1 doesn't exist
    CHECK(wordAtPosition("module", 0, 99) == ""); // character past EOL
}

TEST_CASE("wordAtPosition: handles identifiers with $ and _", "[symbol_utils]")
{
    const std::string src = "$display _my_var end";
    CHECK(wordAtPosition(src, 0, 0)  == "$display");
    CHECK(wordAtPosition(src, 0, 9)  == "_my_var");
}

TEST_CASE("wordAtPosition: cursor on whitespace finds word to the left", "[symbol_utils]")
{
    // Space between 'a' and 'b': cursor is directly after 'a', so 'a' is returned.
    // This is intentional — completion needs to find the partial word to the left
    // of the insertion point.
    CHECK(wordAtPosition("a b", 0, 1) == "a");
    // But a leading space has nothing to the left.
    CHECK(wordAtPosition(" b", 0, 0) == "");
}

TEST_CASE("wordBeforePosition: only the part of the word left of the cursor", "[symbol_utils]")
{
    CHECK(wordBeforePosition("m_children", 0, 0)  == "");
    CHECK(wordBeforePosition("m_children", 0, 3)  == "m_c");
    CHECK(wordBeforePosition("m_children", 0, 10) == "m_children");
    CHECK(wordBeforePosition("a.get_name", 0, 2)  == "");
    CHECK(wordBeforePosition("a.get_name", 0, 5)  == "get");
    CHECK(wordBeforePosition("x\n  $dis", 1, 6)   == "$dis");
    CHECK(wordBeforePosition("module", 1, 0)      == "");
    CHECK(wordBeforePosition("module", 0, 99)     == "");
}

// ---------------------------------------------------------------------------
// symbolKindFor
// ---------------------------------------------------------------------------

TEST_CASE("symbolKindFor: maps all known kinds", "[symbol_utils]")
{
    CHECK(symbolKindFor("Module")    == lsp::SymbolKind::Module);
    CHECK(symbolKindFor("Interface") == lsp::SymbolKind::Interface);
    CHECK(symbolKindFor("Package")   == lsp::SymbolKind::Package);
    CHECK(symbolKindFor("Class")     == lsp::SymbolKind::Class);
    CHECK(symbolKindFor("Function")  == lsp::SymbolKind::Function);
    CHECK(symbolKindFor("Task")      == lsp::SymbolKind::Method);
    CHECK(symbolKindFor("Port")      == lsp::SymbolKind::Field);
    CHECK(symbolKindFor("Signal")    == lsp::SymbolKind::Variable);
    CHECK(symbolKindFor("Parameter") == lsp::SymbolKind::Constant);
    CHECK(symbolKindFor("Macro")     == lsp::SymbolKind::Constant);
    CHECK(symbolKindFor("Typedef")     == lsp::SymbolKind::TypeParameter);
    CHECK(symbolKindFor("EnumLiteral") == lsp::SymbolKind::EnumMember);
    CHECK(symbolKindFor("Member")      == lsp::SymbolKind::Field);
    CHECK(symbolKindFor("Genvar")      == lsp::SymbolKind::Variable);
    CHECK(symbolKindFor("Instance")    == lsp::SymbolKind::Object);
}

TEST_CASE("completionKindFor: maps the kinds recorded since plan.md §6.30 step C",
          "[symbol_utils]")
{
    CHECK(completionKindFor("Typedef")     == lsp::CompletionItemKind::TypeParameter);
    CHECK(completionKindFor("EnumLiteral") == lsp::CompletionItemKind::EnumMember);
    CHECK(completionKindFor("Member")      == lsp::CompletionItemKind::Field);
    CHECK(completionKindFor("Genvar")      == lsp::CompletionItemKind::Variable);
    CHECK(completionKindFor("Instance")    == lsp::CompletionItemKind::Module);
}

TEST_CASE("symbolKindFor: unknown kind falls back to Variable", "[symbol_utils]")
{
    CHECK(symbolKindFor("Unknown") == lsp::SymbolKind::Variable);
}

// ---------------------------------------------------------------------------
// makeRange
// ---------------------------------------------------------------------------

TEST_CASE("makeRange: converts 1-based line to 0-based LSP range", "[symbol_utils]")
{
    auto r = makeRange(4, 7, 5); // line 4 (1-based) col 7, name len 5
    CHECK(r.start.line      == 3u);
    CHECK(r.start.character == 7u);
    CHECK(r.end.line        == 3u);
    CHECK(r.end.character   == 12u);
}

// ---------------------------------------------------------------------------
// pickBestSymbol
// ---------------------------------------------------------------------------

namespace {
SymbolRow makeRow(std::string kind, std::string filePath)
{
    return {0, std::move(kind), "Foo", 1, 0, "", "", std::move(filePath), 0, ""};
}
} // namespace

TEST_CASE("pickBestSymbol: prefers a same-file match over anything else", "[symbol_utils]")
{
    std::vector<SymbolRow> rows{
        makeRow("Class",  "/a.sv"),
        makeRow("Signal", "/b.sv"),
    };
    const auto* best = pickBestSymbol(rows, "/b.sv");
    CHECK(best->filePath == "/b.sv");
    CHECK(best->kind == "Signal");
}

TEST_CASE("pickBestSymbol: no same-file match — prefers a declaration-like kind", "[symbol_utils]")
{
    // Simulates the real UVM bug: a corrupted Signal named "Foo" sorts before
    // the real Class "Foo" by path, but the Class should still win.
    std::vector<SymbolRow> rows{
        makeRow("Signal", "/aaa_corrupted.sv"),
        makeRow("Class",  "/zzz_real.sv"),
    };
    const auto* best = pickBestSymbol(rows, "/current.sv");
    CHECK(best->kind == "Class");
    CHECK(best->filePath == "/zzz_real.sv");
}

TEST_CASE("pickBestSymbol: no declaration-like kind present — falls back to first row", "[symbol_utils]")
{
    std::vector<SymbolRow> rows{
        makeRow("Signal", "/a.sv"),
        makeRow("Port",   "/b.sv"),
    };
    const auto* best = pickBestSymbol(rows, "/current.sv");
    CHECK(best == &rows.front());
}

TEST_CASE("pickBestSymbol: single row — returned regardless of kind", "[symbol_utils]")
{
    std::vector<SymbolRow> rows{makeRow("Signal", "/a.sv")};
    const auto* best = pickBestSymbol(rows, "/current.sv");
    CHECK(best == &rows.front());
}

// ---------------------------------------------------------------------------
// dotCompletionContext
// ---------------------------------------------------------------------------

TEST_CASE("dotCompletionContext: foo.b| yields a single segment 'foo', prefix=b", "[symbol_utils]")
{
    auto ctx = dotCompletionContext("foo.b", 0, 5);
    REQUIRE(ctx.has_value());
    REQUIRE(ctx->segments.size() == 1);
    CHECK(ctx->segments[0].name == "foo");
    CHECK_FALSE(ctx->segments[0].isCall);
    CHECK(ctx->prefix == "b");
}

TEST_CASE("dotCompletionContext: foo.| yields a single segment 'foo', empty prefix", "[symbol_utils]")
{
    auto ctx = dotCompletionContext("foo.", 0, 4);
    REQUIRE(ctx.has_value());
    REQUIRE(ctx->segments.size() == 1);
    CHECK(ctx->segments[0].name == "foo");
    CHECK(ctx->prefix.empty());
}

TEST_CASE("dotCompletionContext: foo| with no dot is not a dot-completion context", "[symbol_utils]")
{
    CHECK_FALSE(dotCompletionContext("foo", 0, 3).has_value());
}

TEST_CASE("dotCompletionContext: bare '.' with no preceding identifier is not a dot-completion context", "[symbol_utils]")
{
    CHECK_FALSE(dotCompletionContext(".", 0, 1).has_value());
}

TEST_CASE("dotCompletionContext: multi-line text resolves the dot on the requested line", "[symbol_utils]")
{
    const std::string src = "module m;\n  foo.ba\nendmodule";
    auto ctx = dotCompletionContext(src, 1, 7); // "  foo.ba" -> cursor after "ba"
    REQUIRE(ctx.has_value());
    REQUIRE(ctx->segments.size() == 1);
    CHECK(ctx->segments[0].name == "foo");
    CHECK(ctx->prefix == "ba");
}

TEST_CASE("dotCompletionContext: out-of-range position returns nullopt", "[symbol_utils]")
{
    CHECK_FALSE(dotCompletionContext("foo.b", 1, 0).has_value()); // no line 1
    CHECK_FALSE(dotCompletionContext("foo.b", 0, 99).has_value()); // char past EOL
}

// ---------------------------------------------------------------------------
// dotCompletionContext -- chained/function-call segments (plan.md §6.14)
// ---------------------------------------------------------------------------

TEST_CASE("dotCompletionContext: foo.bar.b| yields two bare-identifier segments", "[symbol_utils][chain]")
{
    auto ctx = dotCompletionContext("foo.bar.b", 0, 9);
    REQUIRE(ctx.has_value());
    REQUIRE(ctx->segments.size() == 2);
    CHECK(ctx->segments[0].name == "foo");
    CHECK_FALSE(ctx->segments[0].isCall);
    CHECK(ctx->segments[1].name == "bar");
    CHECK_FALSE(ctx->segments[1].isCall);
    CHECK(ctx->prefix == "b");
}

TEST_CASE("dotCompletionContext: a().b().c| yields two call segments", "[symbol_utils][chain]")
{
    auto ctx = dotCompletionContext("a().b().c", 0, 9);
    REQUIRE(ctx.has_value());
    REQUIRE(ctx->segments.size() == 2);
    CHECK(ctx->segments[0].name == "a");
    CHECK(ctx->segments[0].isCall);
    CHECK(ctx->segments[1].name == "b");
    CHECK(ctx->segments[1].isCall);
    CHECK(ctx->prefix == "c");
}

TEST_CASE("dotCompletionContext: a call argument containing '.' doesn't confuse the chain",
          "[symbol_utils][chain]")
{
    // foo("a.b").c| -- the '.' inside the string must not be read as a
    // chain separator, and the ')' inside it must not end the call early.
    const std::string src = "foo(\"a.b\").c";
    auto ctx = dotCompletionContext(src, 0, static_cast<unsigned>(src.size()));
    REQUIRE(ctx.has_value());
    REQUIRE(ctx->segments.size() == 1);
    CHECK(ctx->segments[0].name == "foo");
    CHECK(ctx->segments[0].isCall);
    CHECK(ctx->prefix == "c");
}

TEST_CASE("dotCompletionContext: nested calls resolve the outer paren, not the inner one",
          "[symbol_utils][chain]")
{
    // a(b(c)).d| -- the outer call is "a", not "b" or "c".
    const std::string src = "a(b(c)).d";
    auto ctx = dotCompletionContext(src, 0, static_cast<unsigned>(src.size()));
    REQUIRE(ctx.has_value());
    REQUIRE(ctx->segments.size() == 1);
    CHECK(ctx->segments[0].name == "a");
    CHECK(ctx->segments[0].isCall);
    CHECK(ctx->prefix == "d");
}

TEST_CASE("dotCompletionContext: a three-level chain mixing calls and identifiers",
          "[symbol_utils][chain]")
{
    // make_factory().get_child().gr| -- Factory/Greeter shape from plan.md §6.14.
    const std::string src = "make_factory().get_child().gr";
    auto ctx = dotCompletionContext(src, 0, static_cast<unsigned>(src.size()));
    REQUIRE(ctx.has_value());
    REQUIRE(ctx->segments.size() == 2);
    CHECK(ctx->segments[0].name == "make_factory");
    CHECK(ctx->segments[0].isCall);
    CHECK(ctx->segments[1].name == "get_child");
    CHECK(ctx->segments[1].isCall);
    CHECK(ctx->prefix == "gr");
}

TEST_CASE("dotCompletionContext: whitespace before a call's own paren is tolerated",
          "[symbol_utils][chain]")
{
    const std::string src = "foo ().c";
    auto ctx = dotCompletionContext(src, 0, static_cast<unsigned>(src.size()));
    REQUIRE(ctx.has_value());
    REQUIRE(ctx->segments.size() == 1);
    CHECK(ctx->segments[0].name == "foo");
    CHECK(ctx->segments[0].isCall);
}

TEST_CASE("dotCompletionContext: an unmatched call paren fails closed", "[symbol_utils][chain]")
{
    CHECK_FALSE(dotCompletionContext("foo).c", 0, 6).has_value());
}

// ---------------------------------------------------------------------------
// dotCompletionContext -- indexed access segments (plan.md §6.15)
// ---------------------------------------------------------------------------

TEST_CASE("dotCompletionContext: arr[i].m| yields one segment with indexDepth=1",
          "[symbol_utils][chain][index]")
{
    const std::string src = "arr[i].m";
    auto ctx = dotCompletionContext(src, 0, static_cast<unsigned>(src.size()));
    REQUIRE(ctx.has_value());
    REQUIRE(ctx->segments.size() == 1);
    CHECK(ctx->segments[0].name == "arr");
    CHECK_FALSE(ctx->segments[0].isCall);
    CHECK(ctx->segments[0].indexDepth == 1);
    CHECK(ctx->prefix == "m");
}

TEST_CASE("dotCompletionContext: arr[i][j].m| yields one segment with indexDepth=2 (not two segments)",
          "[symbol_utils][chain][index]")
{
    const std::string src = "arr[i][j].m";
    auto ctx = dotCompletionContext(src, 0, static_cast<unsigned>(src.size()));
    REQUIRE(ctx.has_value());
    REQUIRE(ctx->segments.size() == 1);
    CHECK(ctx->segments[0].name == "arr");
    CHECK(ctx->segments[0].indexDepth == 2);
}

TEST_CASE("dotCompletionContext: a bare identifier segment has indexDepth=0",
          "[symbol_utils][chain][index]")
{
    auto ctx = dotCompletionContext("foo.b", 0, 5);
    REQUIRE(ctx.has_value());
    REQUIRE(ctx->segments.size() == 1);
    CHECK(ctx->segments[0].indexDepth == 0);
}

TEST_CASE("dotCompletionContext: a call segment has indexDepth=0",
          "[symbol_utils][chain][index]")
{
    auto ctx = dotCompletionContext("a().b", 0, 5);
    REQUIRE(ctx.has_value());
    REQUIRE(ctx->segments.size() == 1);
    CHECK(ctx->segments[0].isCall);
    CHECK(ctx->segments[0].indexDepth == 0);
}

TEST_CASE("dotCompletionContext: foo.arr[i].m| mixes a plain segment and an indexed one",
          "[symbol_utils][chain][index]")
{
    const std::string src = "foo.arr[i].m";
    auto ctx = dotCompletionContext(src, 0, static_cast<unsigned>(src.size()));
    REQUIRE(ctx.has_value());
    REQUIRE(ctx->segments.size() == 2);
    CHECK(ctx->segments[0].name == "foo");
    CHECK(ctx->segments[0].indexDepth == 0);
    CHECK(ctx->segments[1].name == "arr");
    CHECK(ctx->segments[1].indexDepth == 1);
}

TEST_CASE("dotCompletionContext: an index expression containing '.' doesn't confuse the chain",
          "[symbol_utils][chain][index]")
{
    // aa["a.b"].m| -- the '.' inside the string literal key must not be
    // read as a chain separator.
    const std::string src = "aa[\"a.b\"].m";
    auto ctx = dotCompletionContext(src, 0, static_cast<unsigned>(src.size()));
    REQUIRE(ctx.has_value());
    REQUIRE(ctx->segments.size() == 1);
    CHECK(ctx->segments[0].name == "aa");
    CHECK(ctx->segments[0].indexDepth == 1);
    CHECK(ctx->prefix == "m");
}

TEST_CASE("dotCompletionContext: an unmatched index bracket fails closed",
          "[symbol_utils][chain][index]")
{
    CHECK_FALSE(dotCompletionContext("arr].c", 0, 6).has_value());
}

TEST_CASE("dotCompletionContext: '[...]' with no identifier before it fails closed",
          "[symbol_utils][chain][index]")
{
    CHECK_FALSE(dotCompletionContext("[i].c", 0, 5).has_value());
}

// ---------------------------------------------------------------------------
// Layered type details with `::`-qualified names (plan.md §6.30 step A)
// ---------------------------------------------------------------------------

TEST_CASE("firstTypeLayer: a qualified class name is one layer, not split at '::'",
          "[symbol_utils][layers]")
{
    CHECK(firstTypeLayer("pkg_b::Item") == "pkg_b::Item");
    CHECK(firstTypeLayer("$unit::Top") == "$unit::Top");
    CHECK(firstTypeLayer("$queue:pkg_b::Item") == "$queue");
    CHECK(firstTypeLayer("Item") == "Item");
    CHECK(firstTypeLayer("") == "");
}

TEST_CASE("peelDimensionLayers: keeps a qualified element type intact",
          "[symbol_utils][layers]")
{
    CHECK(peelDimensionLayers("$queue:pkg_b::Item", 1) == "pkg_b::Item");
    CHECK(peelDimensionLayers("$fixed_array:$queue:p::Outer::Inner", 1) == "$queue:p::Outer::Inner");
    CHECK(peelDimensionLayers("$fixed_array:$queue:p::Outer::Inner", 2) == "p::Outer::Inner");
    // A qualified name is an element layer, never an indexable dimension.
    CHECK(peelDimensionLayers("pkg_b::Item", 1) == "");
}

TEST_CASE("insideCommentOrString: the cursor (between offset-1 and offset) in a comment or string",
          "[symbol_utils][comment]")
{
    const std::string t =
        "int a; // put here\n"       // 0..18
        "/* blk */ b = \"s t\";\n"
        "c";
    auto at = [&](const std::string& marker, size_t delta) { return t.find(marker) + delta; };
    CHECK_FALSE(insideCommentOrString(t, at("a;", 1)));      // after `a`
    CHECK(insideCommentOrString(t, at("put", 3)));           // end of `put`
    CHECK(insideCommentOrString(t, at("here", 4)));          // end of the line comment
    CHECK(insideCommentOrString(t, at("put", 0)));           // after the space in the comment
    CHECK_FALSE(insideCommentOrString(t, at("/* blk", 0)));  // line start, before the block
    CHECK(insideCommentOrString(t, at("blk", 2)));
    CHECK_FALSE(insideCommentOrString(t, at("*/", 2)));      // just after `*/`
    CHECK(insideCommentOrString(t, at("\"s", 1)));           // just after the opening quote
    CHECK(insideCommentOrString(t, at("s t", 2)));
    CHECK_FALSE(insideCommentOrString(t, at("t\";", 2)));    // just after the closing quote
    CHECK_FALSE(insideCommentOrString(t, t.size()));         // after `c`
    CHECK_FALSE(insideCommentOrString(t, 0));
}

// ---------------------------------------------------------------------------
// Function/task arguments as dot receivers (plan.md §6.30)
// ---------------------------------------------------------------------------

TEST_CASE("portValueType: a Port's detail in layered form", "[symbol_utils][layers][port]")
{
    const std::string sep(1, PARAM_DEFAULT_VALUE_SEP);
    CHECK(portValueType("C") == "C");
    CHECK(portValueType("ref C") == "C");
    CHECK(portValueType("const ref p::C") == "p::C");
    CHECK(portValueType("constref C") == "C");
    CHECK(portValueType("output C #(int, 4)") == "C");
    CHECK(portValueType("C#(T)") == "C");
    CHECK(portValueType("string") == "$string");
    CHECK(portValueType("inout event") == "$event");
    CHECK(portValueType("bit [7:0]") == "bit");
    CHECK(portValueType("C" + sep + " = null") == "C");
    CHECK(portValueType("ref C" + sep + "[$]") == "$queue:C");
    CHECK(portValueType("C" + sep + "[$:7]") == "$queue:C");
    CHECK(portValueType("C" + sep + "[]") == "$dynamic_array:C");
    CHECK(portValueType("C" + sep + "[*]") == "$assoc_array:C");
    CHECK(portValueType("C" + sep + "[string]") == "$assoc_array:C");
    CHECK(portValueType("C" + sep + "[int unsigned]") == "$assoc_array:C");
    CHECK(portValueType("C" + sep + "[4][$]") == "$fixed_array:$queue:C");
    CHECK(portValueType("C" + sep + "[N-1:0] = '{}") == "$fixed_array:C");
    CHECK(portValueType("C" + sep + "[a[0]]") == "$fixed_array:C");
    CHECK(portValueType("input") == "");
}

TEST_CASE("displayDetail drops a Port's separator, leaves other rows alone",
          "[symbol_utils][port]")
{
    const std::string sep(1, PARAM_DEFAULT_VALUE_SEP);
    SymbolRow port{};
    port.kind   = "Port";
    port.detail = "ref C" + sep + "[$]";
    CHECK(displayDetail(port) == "ref C[$]");
    port.detail = "int" + sep + " = 8";
    CHECK(displayDetail(port) == "int = 8");
    SymbolRow sig{};
    sig.kind   = "Signal";
    sig.detail = "$queue:C";
    CHECK(displayDetail(sig) == "$queue:C");
}

TEST_CASE("pathToUri keeps the path as given: absolute, symlinks not resolved",
          "[symbol_utils][symlink]")
{
    namespace fs = std::filesystem;
    const fs::path real = "/tmp/svlsp_test_p2u_real";
    const fs::path link = "/tmp/svlsp_test_p2u_link";
    fs::remove_all(real);
    fs::remove(link);
    fs::create_directories(real);
    fs::create_directory_symlink(real, link);
    { std::ofstream ofs(real / "a.sv"); ofs << "module a; endmodule\n"; }

    const std::string viaLink = (link / "a.sv").string();
    CHECK(pathToUri(viaLink).path() == viaLink);
    CHECK(pathToUri(viaLink) == lsp::DocumentUri{lsp::Uri::parse("file://" + viaLink)});
    // A relative path is still made absolute (against the cwd).
    CHECK(pathToUri("rel.sv").path() == (fs::current_path() / "rel.sv").string());

    fs::remove(link);
    fs::remove_all(real);
}

// ---------------------------------------------------------------------------
// scopeCompletionContext (plan.md §6.44 S1)
// ---------------------------------------------------------------------------

TEST_CASE("scopeCompletionContext: pkg::he| and pkg::| give the qualifier and prefix",
          "[symbol_utils][scope_completion]")
{
    auto ctx = scopeCompletionContext("x = pkg::he", 0, 11);
    REQUIRE(ctx.has_value());
    CHECK(ctx->qualifier == std::vector<std::string>{"pkg"});
    CHECK(ctx->prefix == "he");

    ctx = scopeCompletionContext("x = pkg::", 0, 9);
    REQUIRE(ctx.has_value());
    CHECK(ctx->qualifier == std::vector<std::string>{"pkg"});
    CHECK(ctx->prefix.empty());
}

TEST_CASE("scopeCompletionContext: a multi-segment qualifier, spaces, a line break and #(...)",
          "[symbol_utils][scope_completion]")
{
    auto ctx = scopeCompletionContext("p::C::type_id::cr", 0, 17);
    REQUIRE(ctx.has_value());
    CHECK(ctx->qualifier == std::vector<std::string>{"p", "C", "type_id"});
    CHECK(ctx->prefix == "cr");

    const std::string text = "y = p :: C #(.T(int), .N(f(2))) ::\n    g";
    ctx = scopeCompletionContext(text, 1, 5);
    REQUIRE(ctx.has_value());
    // The #(...) is kept, whitespace collapsed (plan.md §6.45 S2).
    CHECK(ctx->qualifier == std::vector<std::string>{"p", "C #(.T(int), .N(f(2)))"});
    CHECK(ctx->prefix == "g");

    ctx = scopeCompletionContext("A #( B #(int) ,\n  x )::", 1, 7);
    REQUIRE(ctx.has_value());
    CHECK(ctx->qualifier == std::vector<std::string>{"A #(B #(int), x)"});

    ctx = scopeCompletionContext("$unit::", 0, 7);
    REQUIRE(ctx.has_value());
    CHECK(ctx->qualifier == std::vector<std::string>{"$unit"});
}

TEST_CASE("scopeCompletionContext: a single colon or a bare :: is not a scope context",
          "[symbol_utils][scope_completion]")
{
    CHECK_FALSE(scopeCompletionContext("a = c ? b : ", 0, 12).has_value());
    CHECK_FALSE(scopeCompletionContext("begin : lb", 0, 10).has_value());
    CHECK_FALSE(scopeCompletionContext("logic [3:0", 0, 10).has_value());
    CHECK_FALSE(scopeCompletionContext("::x", 0, 3).has_value());
    CHECK_FALSE(scopeCompletionContext("a :::x", 0, 6).has_value());
    CHECK_FALSE(scopeCompletionContext("3::x", 0, 4).has_value());
    CHECK_FALSE(scopeCompletionContext("foo.ba", 0, 6).has_value());
    CHECK_FALSE(scopeCompletionContext("f(1)::x", 0, 7).has_value()); // a call, not C#(...)
}

TEST_CASE("dotCompletionContext: a ::-qualified segment 0 records its qualifier (plan.md §6.44 S4)",
          "[symbol_utils][qualified_head]")
{
    auto ctx = dotCompletionContext("x = uvm_factory::get().cr", 0, 25);
    REQUIRE(ctx.has_value());
    REQUIRE(ctx->segments.size() == 1);
    CHECK(ctx->segments[0].name == "get");
    CHECK(ctx->segments[0].isCall);
    CHECK(ctx->segments[0].qualifier == std::vector<std::string>{"uvm_factory"});
    CHECK(ctx->prefix == "cr");

    ctx = dotCompletionContext("p::C#(int)::s.f().", 0, 18);
    REQUIRE(ctx.has_value());
    REQUIRE(ctx->segments.size() == 2);
    CHECK(ctx->segments[0].qualifier == std::vector<std::string>{"p", "C#(int)"});
    CHECK(ctx->segments[1].qualifier.empty());

    ctx = dotCompletionContext("a.b", 0, 3);
    REQUIRE(ctx.has_value());
    CHECK(ctx->segments[0].qualifier.empty());

    // A `::` before segment 0 that isn't a qualifier fails closed.
    CHECK_FALSE(dotCompletionContext("f(1)::g().", 0, 10).has_value());
}

TEST_CASE("scopeCompletionContext: an out-of-block method header (plan.md §6.44 S5)",
          "[symbol_utils][out_of_block]")
{
    auto header = [](const std::string& text) {
        auto ctx = scopeCompletionContext(text, 0, static_cast<unsigned>(text.size()));
        REQUIRE(ctx.has_value());
        return ctx->outOfBlock;
    };
    CHECK(header("function void C::") == "function");
    CHECK(header("function C::n") == "function");
    CHECK(header("static function automatic logic signed [7:0] C::") == "function");
    CHECK(header("function pkg::T#(int, 2) C::") == "function");
    CHECK(header("function C::D::") == "function");
    CHECK(header("task C::") == "task");
    CHECK(header("task automatic C::") == "task");
    CHECK(header("x = C::").empty());
    CHECK(header("function int f(); return C::").empty());
    CHECK(header("function void f(); C::").empty());
    CHECK(header("foo(C::").empty());
}

// ---------------------------------------------------------------------------
// portLabel / callableSignature (plan.md §6.46 S1)
// ---------------------------------------------------------------------------

namespace {
SymbolRow sigRow(const std::string& kind, const std::string& name, const std::string& detail)
{
    SymbolRow r{};
    r.kind   = kind;
    r.name   = name;
    r.detail = detail;
    return r;
}
std::string sep() { return std::string(1, PARAM_DEFAULT_VALUE_SEP); }
} // namespace

TEST_CASE("portLabel renders direction, type, unpacked dims and default", "[symbol_utils][phase6.46]")
{
    CHECK(portLabel(sigRow("Port", "a", "int")) == "int a");
    CHECK(portLabel(sigRow("Port", "width", "int" + sep() + " = 8")) == "int width = 8");
    CHECK(portLabel(sigRow("Port", "q", "ref C" + sep() + "[$]")) == "ref C q[$]");
    CHECK(portLabel(sigRow("Port", "clk", "input")) == "input clk");
    CHECK(portLabel(sigRow("Port", "x", "")) == "x");
}

TEST_CASE("callableSignature formats functions, tasks and constructors", "[symbol_utils][phase6.46]")
{
    const std::vector<SymbolRow> ab{sigRow("Port", "a", "int"), sigRow("Port", "b", "int" + sep() + " = 8")};

    const auto f = callableSignature(sigRow("Function", "add", "int"), ab);
    CHECK(f.ret == "int");
    CHECK(f.params == std::vector<std::string>{"int a", "int b = 8"});
    CHECK(paramList(f) == "(int a, int b = 8)");
    CHECK(signatureLine(f) == "int add(int a, int b = 8)");

    const auto v = callableSignature(sigRow("Function", "go", "void"), {});
    CHECK(signatureLine(v) == "void go()");
    CHECK(paramList(v) == "()");

    const auto t = callableSignature(sigRow("Task", "run", ""), {sigRow("Port", "phase", "uvm_phase")});
    CHECK(t.ret.empty());
    CHECK(signatureLine(t) == "task run(uvm_phase phase)");
    CHECK(signatureLine(t, /*taskKeyword=*/false) == "run(uvm_phase phase)");

    const auto c = callableSignature(sigRow("Function", "new", ""),
                                     {sigRow("Port", "name", "string"), sigRow("Port", "parent", "uvm_component")});
    CHECK(signatureLine(c) == "new(string name, uvm_component parent)");

    const auto q = callableSignature(sigRow("Function", "f", "void"), {sigRow("Port", "q", "ref C" + sep() + "[$]")});
    CHECK(signatureLine(q) == "void f(ref C q[$])");
}

TEST_CASE("signatureBlock puts one argument per line", "[symbol_utils][phase6.46]")
{
    const auto f = callableSignature(sigRow("Function", "add", "int"),
                                     {sigRow("Port", "a", "int"), sigRow("Port", "b", "int")});
    CHECK(signatureBlock(f) == "int add(\n    int a,\n    int b)");
    CHECK(signatureBlock(callableSignature(sigRow("Function", "g", "void"), {})) == "void g()");
}

TEST_CASE("displayDetail: an implicit return type is logic (LRM 13.4, plan.md §6.73 S1)",
          "[symbol_utils][return_type]")
{
    SymbolRow fn{};
    fn.kind = "Function";
    fn.name = "f";
    auto shown = [&](const std::string& detail) {
        fn.detail = detail;
        return displayDetail(fn);
    };
    CHECK(shown("") == "logic");
    CHECK(shown("[7:0]") == "logic [7:0]");
    CHECK(shown("[3:0][7:0]") == "logic [3:0][7:0]");
    CHECK(shown("signed[3:0]") == "logic signed [3:0]");
    CHECK(shown("unsigned") == "logic unsigned");
    // Written types stay as written, a type named like a keyword too.
    CHECK(shown("void") == "void");
    CHECK(shown("int") == "int");
    CHECK(shown("logic[7:0]") == "logic[7:0]");
    CHECK(shown("signed_t") == "signed_t");
    CHECK(shown("intf.mp") == "intf.mp");
    fn.detail = "";
    CHECK(isImplicitReturnType(fn));
    fn.name = "new"; // a constructor has no return type at all
    CHECK_FALSE(isImplicitReturnType(fn));
    CHECK(displayDetail(fn) == "");
    SymbolRow task{};
    task.kind = "Task";
    CHECK_FALSE(isImplicitReturnType(task));
}
