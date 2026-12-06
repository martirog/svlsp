// Call hierarchy (plan.md §6.54): prepare, incoming and outgoing calls,
// through a real compile.

#include <catch2/catch_test_macros.hpp>
#include "lsp/call_hierarchy.h"
#include "db/compilation_controller.h"
#include "db/database.h"
#include "db/symbol_database.h"
#include <algorithm>
#include <map>
#include <string>
#include <vector>

namespace {

struct ChFixture {
    Database              db{":memory:"};
    SymbolDatabase        sdb{db};
    CompilationController ctrl{sdb};
    std::map<std::string, std::string> files;
    ChFixture() { db.initSchema(); }
    void add(const std::string& path, const std::string& text)
    {
        files[path] = text;
        ctrl.compile(path, text);
    }
    CallHierarchyProvider::TextFor textFor()
    {
        return [this](const std::string& p) -> std::optional<std::string> {
            auto it = files.find(p);
            if (it == files.end()) return std::nullopt;
            return it->second;
        };
    }
};

std::pair<unsigned, unsigned> at(const std::string& text, const std::string& needle, int nth = 0)
{
    size_t off = text.find(needle);
    for (int i = 0; i < nth; ++i) off = text.find(needle, off + 1);
    REQUIRE(off != std::string::npos);
    unsigned line = 0;
    size_t lineStart = 0;
    for (size_t i = 0; i < off; ++i)
        if (text[i] == '\n') { ++line; lineStart = i + 1; }
    return {line, static_cast<unsigned>(off - lineStart)};
}

lsp::CallHierarchyItem prepare(ChFixture& f, const std::string& path,
                               std::pair<unsigned, unsigned> pos)
{
    lsp::CallHierarchyPrepareParams p;
    p.textDocument.uri   = lsp::DocumentUri::fromPath(path);
    p.position.line      = pos.first;
    p.position.character = pos.second;
    auto r = CallHierarchyProvider::prepare(p, f.sdb, f.files[path]);
    REQUIRE_FALSE(r.isNull());
    REQUIRE(r.value().size() == 1);
    return r.value()[0];
}

std::string fmtRanges(const lsp::Array<lsp::Range>& ranges)
{
    std::string out;
    for (const auto& r : ranges)
        out += ' ' + std::to_string(r.start.line) + ':' + std::to_string(r.start.character);
    return out;
}

// "caller: line:col ..." per incoming call, sorted.
std::vector<std::string> incoming(ChFixture& f, const lsp::CallHierarchyItem& item)
{
    lsp::CallHierarchyIncomingCallsParams p;
    p.item = item;
    auto r = CallHierarchyProvider::incoming(p, f.sdb, f.textFor());
    std::vector<std::string> out;
    if (r.isNull()) return out;
    for (const auto& c : r.value()) out.push_back(c.from.name + ':' + fmtRanges(c.fromRanges));
    std::sort(out.begin(), out.end());
    return out;
}

std::vector<std::string> outgoing(ChFixture& f, const lsp::CallHierarchyItem& item)
{
    lsp::CallHierarchyOutgoingCallsParams p;
    p.item = item;
    auto r = CallHierarchyProvider::outgoing(p, f.sdb, f.textFor());
    std::vector<std::string> out;
    if (r.isNull()) return out;
    for (const auto& c : r.value()) out.push_back(c.to.name + ':' + fmtRanges(c.fromRanges));
    std::sort(out.begin(), out.end());
    return out;
}

const std::string kPath = "/ch.sv";
const std::string kText =
    "class ch_base;\n"                                         // 0
    "  virtual function void step(); endfunction\n"            // 1
    "  task tick; endtask\n"                                   // 2
    "endclass\n"                                               // 3
    "class ch_der extends ch_base;\n"                          // 4
    "  function void step(); endfunction\n"                    // 5
    "  function void run();\n"                                 // 6
    "    step();\n"                                            // 7
    "    tick;\n"                                              // 8
    "    this.step();\n"                                       // 9
    "  endfunction\n"                                          // 10
    "endclass\n"                                               // 11
    "module ch_top;\n"                                         // 12
    "  ch_base b;\n"                                           // 13
    "  function int ch_helper(int x); return x; endfunction\n" // 14
    "  function void ch_all();\n"                              // 15
    "    b.step();\n"                                          // 16
    "    b.tick;\n"                                            // 17
    "    void'(ch_helper(ch_helper(1)));\n"                    // 18
    "    b = new();\n"                                         // 19
    "  endfunction\n"                                          // 20
    "  initial b.step();\n"                                    // 21
    "endmodule\n";

} // namespace

TEST_CASE("CallHierarchy: prepare on a declaration, a call, or nothing callable",
          "[call_hierarchy]")
{
    ChFixture f;
    f.add(kPath, kText);
    auto item = prepare(f, kPath, at(kText, "step", 0));
    CHECK(item.name == "step");
    CHECK(item.kind == lsp::SymbolKind::Method);
    CHECK(item.detail == std::optional<std::string>{"ch_base"});
    CHECK(prepare(f, kPath, at(kText, "ch_helper", 1)).kind == lsp::SymbolKind::Function);

    lsp::CallHierarchyPrepareParams p;
    p.textDocument.uri = lsp::DocumentUri::fromPath(kPath);
    p.position.line = 13;
    p.position.character = 10; // b
    CHECK(CallHierarchyProvider::prepare(p, f.sdb, kText).isNull());
}

TEST_CASE("CallHierarchy: incoming calls -- bare, dotted, through a base handle, "
          "no parentheses, in initial", "[call_hierarchy]")
{
    ChFixture f;
    f.add(kPath, kText);
    // The base's step: the override family's calls (D1), the declarations
    // and the override's own declaration left out; a call in `initial` is
    // grouped under the module (D2).
    CHECK(incoming(f, prepare(f, kPath, at(kText, "step", 0))) ==
          std::vector<std::string>{"ch_all: 16:6", "ch_top: 21:12", "run: 7:4 9:9"});
    // A task without parentheses.
    CHECK(incoming(f, prepare(f, kPath, at(kText, "tick", 0))) ==
          std::vector<std::string>{"ch_all: 17:6", "run: 8:4"});
    // Nested calls in one caller.
    CHECK(incoming(f, prepare(f, kPath, at(kText, "ch_helper", 0))) ==
          std::vector<std::string>{"ch_all: 18:10 18:20"});
}

TEST_CASE("CallHierarchy: outgoing calls of a function calling several others",
          "[call_hierarchy]")
{
    ChFixture f;
    f.add(kPath, kText);
    CHECK(outgoing(f, prepare(f, kPath, at(kText, "ch_all", 0))) ==
          std::vector<std::string>{"ch_helper: 18:10 18:20", "step: 16:6", "tick: 17:6"});
    CHECK(outgoing(f, prepare(f, kPath, at(kText, "run", 0))) ==
          std::vector<std::string>{"step: 7:4 9:9", "tick: 8:4"});
    // A leaf calls nothing.
    CHECK(outgoing(f, prepare(f, kPath, at(kText, "ch_helper", 0))).empty());
}

TEST_CASE("CallHierarchy: an extern prototype's outgoing calls come from its body",
          "[call_hierarchy]")
{
    ChFixture f;
    const std::string text =
        "class ch_ext;\n"
        "  function void leaf(); endfunction\n"
        "  extern function void go();\n"
        "endclass\n"
        "function void ch_ext::go();\n"
        "  leaf();\n"
        "endfunction\n";
    f.add("/ch2.sv", text);
    CHECK(outgoing(f, prepare(f, "/ch2.sv", at(text, "go", 0))) ==
          std::vector<std::string>{"leaf: 5:2"});
    CHECK(incoming(f, prepare(f, "/ch2.sv", at(text, "leaf", 0))) ==
          std::vector<std::string>{"go: 5:2"});
}
