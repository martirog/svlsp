// textDocument/semanticTokens/range (plan.md §6.63).

#include <catch2/catch_test_macros.hpp>
#include "lsp/semantic_tokens.h"
#include "db/compilation_controller.h"
#include "db/database.h"
#include "db/symbol_database.h"
#include <string>
#include <vector>

namespace {

struct StFixture {
    Database              db{":memory:"};
    SymbolDatabase        sdb{db};
    CompilationController ctrl{sdb};
    StFixture() { db.initSchema(); }
};

// "line:col:text:type" per token, decoded.
std::vector<std::string> decode(const std::string& text, const lsp::SemanticTokens& t)
{
    std::vector<size_t> starts{0};
    for (size_t i = 0; i < text.size(); ++i)
        if (text[i] == '\n') starts.push_back(i + 1);
    std::vector<std::string> out;
    unsigned line = 0, col = 0;
    REQUIRE(t.data.size() % 5 == 0);
    for (size_t i = 0; i < t.data.size(); i += 5) {
        if (t.data[i] != 0) col = 0;
        line += t.data[i];
        col += t.data[i + 1];
        out.push_back(std::to_string(line) + ":" + std::to_string(col) + ":" +
                      text.substr(starts[line] + col, t.data[i + 2]) + ":" +
                      SemanticTokensProvider::tokenTypes()[t.data[i + 3]]);
        CHECK(t.data[i + 4] == 0u);
    }
    return out;
}

} // namespace

TEST_CASE("SemanticTokens: names by what they are", "[semantic_tokens]")
{
    StFixture f;
    const std::string text =
        "`define ST_W 8\n"                                    // 0
        "package st_pkg;\n"                                   // 1
        "  typedef enum {ST_A, ST_B} st_e;\n"                 // 2
        "  class st_c;\n"                                     // 3
        "    int cnt;\n"                                      // 4
        "    function void bump(); cnt++; endfunction\n"      // 5
        "  endclass\n"                                        // 6
        "endpackage\n"                                        // 7
        "module st_m #(parameter int P = `ST_W);\n"           // 8
        "  import st_pkg::*;\n"                               // 9
        "  st_e e = ST_B;\n"                                  // 10
        "  logic [P-1:0] sig;\n"                              // 11
        "  initial $display(\"%d\", 8'hff, sig);\n"           // 12
        "endmodule\n";
    f.ctrl.compile("/st.sv", text);
    const auto all = decode(text, SemanticTokensProvider::getTokens("/st.sv", text, f.sdb, 0, 100));
    auto has = [&](const std::string& s) {
        return std::find(all.begin(), all.end(), s) != all.end();
    };
    INFO([&] { std::string s; for (auto& t : all) s += t + "\n"; return s; }());
    // Declarations; macro uses.
    for (const char* t : {"0:8:ST_W:macro", "1:8:st_pkg:namespace", "2:16:ST_A:enumMember",
                          "2:28:st_e:enum", "3:8:st_c:class", "4:8:cnt:property",
                          "5:18:bump:method", "8:7:st_m:module", "8:28:P:parameter",
                          "8:32:`ST_W:macro", "10:7:e:variable", "11:16:sig:variable"})
        CHECK(has(t));
    // Uses aren't resolved (S0): no token.
    for (const char* t : {"5:26:cnt:property", "9:9:st_pkg:namespace", "10:2:st_e:enum",
                          "11:9:P:parameter", "12:32:sig:variable"})
        CHECK_FALSE(has(t));
    // A range: only its lines.
    const auto part = decode(text, SemanticTokensProvider::getTokens("/st.sv", text, f.sdb, 10, 11));
    CHECK(part == std::vector<std::string>{"10:7:e:variable"});
}
