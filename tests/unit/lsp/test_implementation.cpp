// textDocument/implementation (plan.md §6.52): subclasses of a class, and
// the bodies a method call can run, through a real compile.

#include <catch2/catch_test_macros.hpp>
#include "lsp/implementation.h"
#include "lsp/symbol_resolution.h"
#include "db/compilation_controller.h"
#include "db/database.h"
#include "db/symbol_database.h"
#include <algorithm>
#include <filesystem>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

struct ImplFixture {
    Database              db{":memory:"};
    SymbolDatabase        sdb{db};
    CompilationController ctrl{sdb};
    std::map<std::string, std::string> files;

    ImplFixture() { db.initSchema(); }
    void add(const std::string& path, const std::string& text)
    {
        files[path] = text;
        ctrl.compile(path, text);
    }
};

// 0-based {line, character} of the `nth` (0-based) occurrence of `needle`.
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

// "path:line:col" (0-based) of each location, sorted.
std::vector<std::string> implementations(SymbolDatabase& sdb, const std::string& path,
                                         const std::string& text, std::pair<unsigned, unsigned> pos)
{
    lsp::ImplementationParams p;
    p.textDocument.uri   = lsp::DocumentUri::fromPath(path);
    p.position.line      = pos.first;
    p.position.character = pos.second;
    auto r = ImplementationProvider::getImplementation(p, sdb, text);
    std::vector<std::string> out;
    if (r.isNull()) return out;
    const auto& def = r.get<lsp::Definition>();
    for (const auto& loc : std::get<lsp::Array<lsp::Location>>(def))
        out.push_back(std::string{loc.uri.path()} + ':' + std::to_string(loc.range.start.line) +
                      ':' + std::to_string(loc.range.start.character));
    std::sort(out.begin(), out.end());
    return out;
}

std::string loc(const std::string& path, std::pair<unsigned, unsigned> p)
{
    return path + ':' + std::to_string(p.first) + ':' + std::to_string(p.second);
}

} // namespace

TEST_CASE("Implementation: an extern method's out-of-class body", "[implementation]")
{
    ImplFixture f;
    const std::string text =
        "class im_ext;\n"
        "  extern function void run();\n"
        "endclass\n"
        "function void im_ext::run();\n"
        "endfunction\n"
        "module im_ext_m;\n"
        "  im_ext e;\n"
        "  initial e.run();\n"
        "endmodule\n";
    f.add("/im1.sv", text);
    const auto body = loc("/im1.sv", at(text, "run", 1));
    CHECK(implementations(f.sdb, "/im1.sv", text, at(text, "run", 0)) ==
          std::vector<std::string>{body});
    CHECK(implementations(f.sdb, "/im1.sv", text, at(text, "run", 2)) ==
          std::vector<std::string>{body});
}

TEST_CASE("Implementation: overrides two levels down, and subclasses", "[implementation]")
{
    ImplFixture f;
    const std::string text =
        "class im_a;\n"
        "  virtual function void go(); endfunction\n"
        "endclass\n"
        "class im_b extends im_a;\n"
        "  function void go(); endfunction\n"
        "endclass\n"
        "class im_c extends im_b;\n"
        "  function void go(); endfunction\n"
        "endclass\n"
        "class im_d extends im_b;\n"
        "endclass\n";
    f.add("/im2.sv", text);
    const auto a = loc("/im2.sv", at(text, "go", 0));
    const auto b = loc("/im2.sv", at(text, "go", 1));
    const auto c = loc("/im2.sv", at(text, "go", 2));
    std::vector<std::string> all{a, b, c};
    std::sort(all.begin(), all.end());
    CHECK(implementations(f.sdb, "/im2.sv", text, at(text, "go", 0)) == all);
    std::vector<std::string> fromB{b, c};
    std::sort(fromB.begin(), fromB.end());
    CHECK(implementations(f.sdb, "/im2.sv", text, at(text, "go", 1)) == fromB);

    std::vector<std::string> subs{loc("/im2.sv", at(text, "im_b", 0)),
                                  loc("/im2.sv", at(text, "im_c", 0)),
                                  loc("/im2.sv", at(text, "im_d", 0))};
    std::sort(subs.begin(), subs.end());
    CHECK(implementations(f.sdb, "/im2.sv", text, at(text, "im_a", 0)) == subs);
    // Used as a base: the name in `extends im_b` resolves to im_b.
    std::vector<std::string> subsB{loc("/im2.sv", at(text, "im_c", 0)),
                                   loc("/im2.sv", at(text, "im_d", 0))};
    std::sort(subsB.begin(), subsB.end());
    CHECK(implementations(f.sdb, "/im2.sv", text, at(text, "im_b", 1)) == subsB);
}

TEST_CASE("Implementation: a pure virtual method has only the overrides", "[implementation]")
{
    ImplFixture f;
    const std::string text =
        "virtual class im_pv;\n"
        "  pure virtual function int area();\n"
        "endclass\n"
        "class im_sq extends im_pv;\n"
        "  function int area(); return 1; endfunction\n"
        "endclass\n";
    f.add("/im3.sv", text);
    CHECK(implementations(f.sdb, "/im3.sv", text, at(text, "area", 0)) ==
          std::vector<std::string>{loc("/im3.sv", at(text, "area", 1))});
}

TEST_CASE("Implementation: two same-named classes in two packages", "[implementation]")
{
    ImplFixture f;
    const std::string text =
        "package im_p1; class im_same; endclass endpackage\n"
        "package im_p2; class im_same; endclass endpackage\n"
        "package im_p3;\n"
        "  class im_sub1 extends im_p1::im_same; endclass\n"
        "  import im_p2::*;\n"
        "  class im_sub2 extends im_same; endclass\n"
        "endpackage\n";
    f.add("/im4.sv", text);
    CHECK(implementations(f.sdb, "/im4.sv", text, at(text, "im_same", 0)) ==
          std::vector<std::string>{loc("/im4.sv", at(text, "im_sub1", 0))});
    CHECK(implementations(f.sdb, "/im4.sv", text, at(text, "im_same", 1)) ==
          std::vector<std::string>{loc("/im4.sv", at(text, "im_sub2", 0))});
}

TEST_CASE("Implementation: an interface class's implementers and their bodies",
          "[implementation]")
{
    ImplFixture f;
    const std::string text =
        "interface class im_if;\n"
        "  pure virtual function void put(int x);\n"
        "endclass\n"
        "interface class im_if2 extends im_if;\n"
        "endclass\n"
        "class im_base; endclass\n"
        "class im_impl extends im_base implements im_if;\n"
        "  virtual function void put(int x); endfunction\n"
        "endclass\n"
        "class im_impl2 implements im_if2;\n"
        "  virtual function void put(int x); endfunction\n"
        "endclass\n";
    f.add("/im5.sv", text);
    std::vector<std::string> classes{loc("/im5.sv", at(text, "im_if2", 0)),
                                     loc("/im5.sv", at(text, "im_impl", 0)),
                                     loc("/im5.sv", at(text, "im_impl2", 0))};
    std::sort(classes.begin(), classes.end());
    CHECK(implementations(f.sdb, "/im5.sv", text, at(text, "im_if", 0)) == classes);
    std::vector<std::string> bodies{loc("/im5.sv", at(text, "put", 1)),
                                    loc("/im5.sv", at(text, "put", 2))};
    std::sort(bodies.begin(), bodies.end());
    CHECK(implementations(f.sdb, "/im5.sv", text, at(text, "put", 0)) == bodies);

    // Supertypes: the base, then the interface classes.
    auto impl = f.sdb.findSymbolsByName("im_impl");
    REQUIRE(impl.size() == 1);
    const auto supers = classSupertypes(f.sdb, impl[0]);
    REQUIRE(supers.size() == 2);
    CHECK(supers[0].name == "im_base");
    CHECK(supers[1].name == "im_if");
}

TEST_CASE("Implementation: a library class's project subclasses", "[implementation]")
{
    const std::string libDb =
        (fs::temp_directory_path() / "svlsp_test_impl_library/lib.db").string();
    fs::create_directories(fs::path(libDb).parent_path());
    fs::remove(libDb);
    const std::string libText =
        "package im_lib;\n"
        "  class im_component;\n"
        "    virtual function void build(); endfunction\n"
        "  endclass\n"
        "endpackage\n";
    {
        Database lib(libDb);
        lib.initSchema();
        SymbolDatabase libSdb(lib);
        CompilationController c(libSdb);
        c.compile("/lib/im_lib.sv", libText);
    }
    Database db{":memory:"};
    db.initSchema();
    SymbolDatabase sdb{db};
    sdb.attachLibraryDbs({libDb});
    const std::string text =
        "package im_proj;\n"
        "  import im_lib::*;\n"
        "  class im_drv extends im_component;\n"
        "    function void build(); endfunction\n"
        "  endclass\n"
        "  function void im_run(im_component comp); comp.build(); endfunction\n"
        "endpackage\n";
    CompilationController c(sdb);
    c.compile("/proj/im_proj.sv", text);

    CHECK(implementations(sdb, "/proj/im_proj.sv", text, at(text, "im_component")) ==
          std::vector<std::string>{loc("/proj/im_proj.sv", at(text, "im_drv"))});
    // A call through the library base handle can run either body; the
    // override itself has only its own.
    std::vector<std::string> bodies{"/lib/im_lib.sv:2:26", loc("/proj/im_proj.sv", at(text, "build"))};
    std::sort(bodies.begin(), bodies.end());
    CHECK(implementations(sdb, "/proj/im_proj.sv", text, at(text, "build", 1)) == bodies);
    CHECK(implementations(sdb, "/proj/im_proj.sv", text, at(text, "build", 0)) ==
          std::vector<std::string>{loc("/proj/im_proj.sv", at(text, "build"))});
}

TEST_CASE("Implementation: a signal gets null", "[implementation]")
{
    ImplFixture f;
    const std::string text =
        "module im_sig;\n"
        "  logic im_wire;\n"
        "  assign im_wire = 1;\n"
        "endmodule\n";
    f.add("/im7.sv", text);
    CHECK(implementations(f.sdb, "/im7.sv", text, at(text, "im_wire", 1)).empty());
}
