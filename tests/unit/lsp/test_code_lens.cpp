// textDocument/codeLens (plan.md §6.64): subclass and override counts.

#include <catch2/catch_test_macros.hpp>
#include "lsp/code_lens.h"
#include "db/compilation_controller.h"
#include "db/database.h"
#include "db/symbol_database.h"
#include <string>
#include <vector>

namespace {

struct ClFixture {
    Database              db{":memory:"};
    SymbolDatabase        sdb{db};
    CompilationController ctrl{sdb};
    ClFixture() { db.initSchema(); }
};

// "line:col:title:#locations" per lens.
std::vector<std::string> lenses(ClFixture& f, const std::string& path)
{
    std::vector<std::string> out;
    auto r = CodeLensProvider::getLenses(path, f.sdb);
    if (r.isNull()) return out;
    for (const auto& l : r.value()) {
        REQUIRE(l.command);
        CHECK(l.command->command == CodeLensProvider::kShowImplementations);
        REQUIRE(l.command->arguments);
        REQUIRE(l.command->arguments->size() == 3);
        out.push_back(std::to_string(l.range.start.line) + ":" +
                      std::to_string(l.range.start.character) + ":" + l.command->title + ":" +
                      std::to_string((*l.command->arguments)[2].array().size()));
    }
    return out;
}

} // namespace

TEST_CASE("CodeLens: subclasses and overrides", "[code_lens]")
{
    ClFixture f;
    const std::string base =
        "class cl_base;\n"                                        // 0
        "  virtual function void run(); endfunction\n"            // 1
        "  virtual function void stop(); endfunction\n"           // 2
        "  extern virtual function void report();\n"              // 3
        "  function new(); endfunction\n"                         // 4
        "endclass\n"                                              // 5
        "function void cl_base::report(); endfunction\n"          // 6
        "class cl_leaf;\n"                                        // 7
        "endclass\n";
    f.ctrl.compile("/cl_base.sv", base);
    f.ctrl.compile("/cl_sub.sv",
                   "class cl_mid extends cl_base;\n"
                   "  function void run(); endfunction\n"
                   "  function void report(); endfunction\n"
                   "  function new(); endfunction\n"
                   "endclass\n"
                   "class cl_low extends cl_mid;\n"
                   "  function void run(); endfunction\n"
                   "endclass\n");
    CHECK(lenses(f, "/cl_base.sv") ==
          std::vector<std::string>{"0:6:2 subclasses:2", "1:24:overridden in 2:2",
                                   "3:31:overridden in 1:1"});
    CHECK(lenses(f, "/cl_sub.sv") ==
          std::vector<std::string>{"0:6:1 subclass:1", "1:16:overridden in 1:1"});
}
