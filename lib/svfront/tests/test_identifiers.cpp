#include <catch2/catch_test_macros.hpp>
#include <antlr4-runtime.h>
#include "SvLexer.h"
#include "SvParser.h"
#include <string>
#include <vector>

// Which names may be identifiers (IEEE 1800-2017 §5.6, Annex B).
//
// Only the reserved keywords of Annex B are off limits. Everything else the
// LRM gives a meaning to -- built-in method names, built-in classes, the
// `std` package, covergroup `option`, time units, the letters of number and
// edge literals -- is an ordinary identifier and may name a variable, port,
// argument or member. An escaped identifier (§5.6.1) may hold any printable
// characters, and an escaped keyword (§5.6.2, `\logic `) is not a keyword:
// that is how a design uses a reserved word as a name, and every simulator
// accepts it.
//
// Cases tagged [!shouldfail] are known gaps: the plan is in plan.md §6.77.
// When one starts passing, Catch reports it as a failure -- drop the tag.

namespace {

int parseErrors(const std::string& src, bool sll) {
    antlr4::ANTLRInputStream input(src);
    SvLexer lexer(&input);
    antlr4::CommonTokenStream tokens(&lexer);
    SvParser parser(&tokens);
    lexer.removeErrorListeners();
    parser.removeErrorListeners();
    parser.getInterpreter<antlr4::atn::ParserATNSimulator>()->setPredictionMode(
        sll ? antlr4::atn::PredictionMode::SLL : antlr4::atn::PredictionMode::LL);
    parser.source_text();
    return static_cast<int>(parser.getNumberOfSyntaxErrors() + lexer.getNumberOfSyntaxErrors());
}

// `name` as a module variable (declared and assigned), a port, a function
// argument and a class member: the places a user picks a name.
std::vector<std::string> usesOf(const std::string& name) {
    return {
        "module m;\n  int " + name + ";\n  assign " + name + " = 1;\nendmodule\n",
        "module m (input logic " + name + ");\nendmodule\n",
        "module m;\n  function void f(int " + name + "); endfunction\nendmodule\n",
        "class c;\n  int " + name + ";\n  function int g(); return " + name + "; endfunction\nendclass\n",
    };
}

void checkIdentifier(const std::string& name) {
    for (const auto& src : usesOf(name)) {
        for (bool sll : {false, true}) {
            INFO((sll ? "SLL: " : "LL: ") << src);
            CHECK(parseErrors(src, sll) == 0);
        }
    }
}

} // namespace

TEST_CASE("names the LRM defines without reserving them are identifiers",
          "[compiler][parser][identifiers]") {
    // Built-in methods (§7.5, §7.10, §7.12, §18.6-§18.8, §19.8), built-in
    // classes (§15, §9.7), covergroup members (§19.7), time units (§5.8) and
    // the letters of based numbers, edges and UDP tables (§5.7, §29.3): all
    // already identifiers, kept so by this case.
    for (const char* name : {
             "b", "B", "e", "E", "f", "F", "n", "N", "p", "P", "r", "R", "s", "x", "X",
             "fs", "ps", "ns", "us", "ms",
             "sample", "option", "type_option",
             "randomize", "pre_randomize", "post_randomize", "srandom", "rand_mode",
             "constraint_mode",
             "size", "delete", "insert", "push_back", "push_front", "pop_back", "pop_front",
             "exists", "num", "first", "last", "next", "prev",
             "find", "find_index", "find_first", "unique_index",
             "sum", "product", "min", "max", "sort", "rsort", "reverse", "shuffle",
             "index", "item", "name",
             "process", "semaphore", "mailbox", "self", "kill", "await", "status", "suspend",
             "resume", "get", "put", "try_get", "try_put", "peek", "triggered",
             "incdir"}) {
        INFO(name);
        checkIdentifier(name);
    }
}

TEST_CASE("std is an identifier outside std::", "[compiler][parser][identifiers][!shouldfail]") {
    // `std` names the built-in package (§26.7); it is not a keyword. The
    // grammar's three ('std' '::')? randomize_call alternatives make it one.
    checkIdentifier("std");
}

TEST_CASE("std::randomize still parses", "[compiler][parser][identifiers]") {
    // The guard for the `std` fix: the scoped call must keep parsing.
    const std::string src =
        "module m;\n  int a;\n  initial begin\n"
        "    void'(std::randomize(a));\n"
        "    if (!std::randomize(a) with { a > 0; }) $error(\"x\");\n"
        "  end\nendmodule\n";
    for (bool sll : {false, true}) {
        INFO((sll ? "SLL" : "LL"));
        CHECK(parseErrors(src, sll) == 0);
    }
}

TEST_CASE("an escaped simple identifier is an identifier",
          "[compiler][parser][identifiers][escaped][!shouldfail]") {
    // §5.6.1: `\cpu3 ` is the identifier cpu3. The lexer's
    // ESCAPED_IDENTIFIER is '\\' [^ \t\n\r] -- in ANTLR not a negated set
    // but the set {^, space, tab, CR, LF} -- so no real escaped name lexes.
    checkIdentifier("\\cpu3 ");
}

TEST_CASE("an escaped identifier may hold any printable characters",
          "[compiler][parser][identifiers][escaped][!shouldfail]") {
    // §5.6.1's own examples; the name ends at the first white space.
    for (const char* name : {"\\busa+index ", "\\-clock ", "\\***error-condition*** ",
                             "\\net1/\\net2 ", "\\{a,b} ", "\\a*(b+c) ", "\\bus[0] "}) {
        INFO(name);
        checkIdentifier(name);
    }
}

TEST_CASE("an escaped keyword is an identifier",
          "[compiler][parser][identifiers][escaped][!shouldfail]") {
    // §5.6.2: "A keyword preceded by an escape character is not interpreted
    // as a keyword." The standard way to use a reserved word as a name.
    for (const char* name : {"\\logic ", "\\module ", "\\soft ", "\\checker ", "\\config ",
                             "\\std "}) {
        INFO(name);
        checkIdentifier(name);
    }
}

TEST_CASE("an escaped identifier ends at white space, before what follows",
          "[compiler][parser][identifiers][escaped][!shouldfail]") {
    // The terminating white space may be a newline or tab, and the next
    // token may follow it directly.
    const std::string src =
        "module m;\n"
        "  logic \\a+b\t;\n"
        "  logic \\c-d\n"
        "    ;\n"
        "  assign \\a+b = \\c-d ;\n"
        "endmodule\n";
    for (bool sll : {false, true}) {
        INFO((sll ? "SLL" : "LL"));
        CHECK(parseErrors(src, sll) == 0);
    }
}

TEST_CASE("reserved keywords are not identifiers", "[compiler][parser][identifiers]") {
    // Annex B: without an escape (or a `begin_keywords that predates them),
    // reserved words stay reserved -- the guard for the fixes above.
    for (const char* name : {"logic", "module", "soft", "checker", "let", "until", "endmodule",
                             "virtual"}) {
        INFO(name);
        CHECK(parseErrors("module m;\n  int " + std::string(name) + ";\nendmodule\n", false) > 0);
    }
}

TEST_CASE("the config and library-map words are names outside a config block",
          "[compiler][parser][identifiers][config-words][!shouldfail]") {
    // Annex B reserves them (Verilog-2001's configurations, §33), but they
    // mean something only in a `config` block or a library map file, and
    // simulators accept them as names elsewhere -- `instance` was found as a
    // variable name in a real design. Plan: §6.77 S6 (D2). `incdir` is not a
    // token in the grammar and already passes.
    for (const char* name : {"instance", "cell", "design", "liblist", "library", "use", "include",
                             "config"}) {
        INFO(name);
        checkIdentifier(name);
    }
}

TEST_CASE("a config block still parses", "[compiler][parser][identifiers][config-words]") {
    // The guard for the leniency above: the words keep their meaning there.
    const std::string src =
        "module top; endmodule\n"
        "config cfg;\n"
        "  design work.top;\n"
        "  default liblist work;\n"
        "  instance top.u1 use lib1.cell1;\n"
        "  cell c2 liblist lib2;\n"
        "endconfig\n";
    for (bool sll : {false, true}) {
        INFO((sll ? "SLL" : "LL"));
        CHECK(parseErrors(src, sll) == 0);
    }
}
