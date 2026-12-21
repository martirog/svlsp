// The declared-type check (plan.md §6.21 step 3): a type name written at a
// declaration that no visible declaration covers is a 'reference' Warning.
// Driven through a real CompilationController::compile under a project
// config, with checkTypeRefs as its TypeChecker, as the server sets it up.

#include <catch2/catch_test_macros.hpp>
#include "lsp/symbol_resolution.h"
#include "lsp/library_db_builder.h"
#include "db/database.h"
#include "db/symbol_database.h"
#include "db/compilation_controller.h"
#include "compiler/project_config.h"
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <string>
#include <unordered_map>
#include <vector>

namespace fs = std::filesystem;

namespace {

struct F {
    Database              db{":memory:"};
    SymbolDatabase        sdb{db};
    CompilationController ctrl{sdb};
    ProjectConfig         config;

    F()
    {
        db.initSchema();
        ctrl.setTypeChecker(checkTypeRefs);
    }

    // compile()'s Warnings (the primary file's 'reference' diagnostics; not
    // the import check's, plan.md §6.37).
    std::vector<svfront::ParseError> compile(const std::string& path, const std::string& text,
                                    std::vector<std::string>* refreshed = nullptr)
    {
        std::vector<svfront::ParseError> warnings;
        for (auto& e : ctrl.compile(path, text, &config, nullptr, false, refreshed))
            if (e.severity == 2 && e.message.rfind("unknown package '", 0) != 0 &&
                e.message.find("is not declared in package") == std::string::npos)
                warnings.push_back(e);
        return warnings;
    }

    std::vector<SubjectDiagnosticRow> rows() { return sdb.diagnosticsFromSource("reference"); }
};

void writeFile(const std::string& path, const std::string& content)
{
    fs::create_directories(fs::path(path).parent_path());
    std::ofstream(path) << content;
}

} // namespace

TEST_CASE("type refs: an imported class is visible; a missing one is a Warning at its name",
          "[typecheck][phase6.21]")
{
    F f;
    const std::string pkg =
        "package tr1_p;\n"
        "  class RealClass; endclass\n"
        "endpackage\n";
    const std::string use =
        "module tr1_m;\n"
        "  import tr1_p::RealClass;\n"
        "  RealClass obj;\n"
        "endmodule\n";
    f.compile("/tr1/pkg.sv", pkg);
    CHECK(f.compile("/tr1/use.sv", use).empty());
    CHECK(f.rows().empty());

    // RealClass removed from the package; use.sv recompiles.
    f.compile("/tr1/pkg.sv", "package tr1_p;\nendpackage\n");
    const auto warnings = f.compile("/tr1/use.sv", use + "\n");
    REQUIRE(warnings.size() == 1);
    CHECK(warnings[0].line == 3);
    CHECK(warnings[0].column == 2);
    CHECK(warnings[0].message == "unknown type 'RealClass'");
    const auto rows = f.rows();
    REQUIRE(rows.size() == 1);
    CHECK(rows[0].filePath == "/tr1/use.sv");
    CHECK(rows[0].subject == "RealClass");
}

TEST_CASE("type refs: a class that exists but isn't imported is not visible",
          "[typecheck][phase6.21]")
{
    F f;
    f.compile("/tr3/pkg.sv", "package tr3_pb;\n  class OnlyB; endclass\nendpackage\n");
    const auto warnings = f.compile("/tr3/m.sv", "module tr3_m;\n  OnlyB o;\nendmodule\n");
    REQUIRE(warnings.size() == 1);
    CHECK(warnings[0].message ==
          "type 'OnlyB' is not visible here (declared in tr3_pb; missing import?)");
    CHECK(f.compile("/tr3/m.sv", "module tr3_m;\n  import tr3_pb::*;\n  OnlyB o;\nendmodule\n")
              .empty());
    CHECK(f.rows().empty());
}

TEST_CASE("type refs: a class from an attached library DB is visible", "[typecheck][phase6.21]")
{
    const std::string root = (fs::temp_directory_path() / "svlsp_test_type_ref_check").string();
    writeFile(root + "/lib/libp.sv", "package tr4_libp;\n  class LibC; endclass\nendpackage\n");
    writeFile(root + "/lib/lib.f", "libp.sv\n");
    const std::string libDb = root + "/lib/lib.db";
    fs::remove(libDb);
    REQUIRE(LibraryDbBuilder::build(root + "/lib/lib.f", libDb).ok);

    F f;
    f.config.libraryDbs = {libDb};
    f.sdb.attachLibraryDbs(f.config.libraryDbs);
    CHECK(f.compile(root + "/top.sv",
                    "module tr4_top;\n  import tr4_libp::*;\n  LibC c;\n  tr4_libp::LibC d;\n"
                    "endmodule\n")
              .empty());
}

TEST_CASE("type refs: qualified names", "[typecheck][phase6.21]")
{
    F f;
    const auto warnings = f.compile("/tr5/q.sv",
        "package tr5_p;\n"
        "  class C; typedef int inner_t; endclass\n"
        "endpackage\n"
        "class Tr5Box #(type T = int);\n"
        "  T::type_id tid;\n"                 // 5: a type parameter's member: unknown here
        "endclass\n"
        "module tr5_m;\n"
        "  tr5_p::C a;\n"                     // 8
        "  tr5_p::C::inner_t b;\n"            // 9
        "  tr5_p::Missing c;\n"               // 10
        "  tr5_nopkg::C d;\n"                 // 11
        "  std::process e;\n"                 // 12
        "endmodule\n");
    REQUIRE(warnings.size() == 2);
    CHECK(warnings[0].line == 10);
    CHECK(warnings[0].message == "unknown type 'Missing' in 'tr5_p'");
    CHECK(warnings[1].line == 11);
    CHECK(warnings[1].message == "unknown package or class 'tr5_nopkg'");
}

TEST_CASE("type refs: every kind of type declaration counts", "[typecheck][phase6.21]")
{
    F f;
    const auto warnings = f.compile("/tr6/k.sv",
        "interface tr6_if; endinterface\n"
        "package tr6_p;\n"
        "  typedef enum {A, B} e_t;\n"
        "  typedef struct { int x; } s_t;\n"
        "  typedef class Fw;\n"
        "  class Base #(type BT = int); typedef int base_t; endclass\n"
        "  class Der extends Base;\n"
        "    base_t a;\n"           // inherited typedef
        "    BT bt;\n"              // inherited type parameter
        "    Base::base_t b;\n"     // through the class
        "    Fw fw;\n"              // forward typedef
        "  endclass\n"
        "  class Fw; endclass\n"
        "  class Box #(type T = int); T t; e_t e; s_t s; endclass\n"
        "endpackage\n"
        "module tr6_m;\n"
        "  logic clk, v;\n"
        "  covergroup cg_t @(posedge clk); coverpoint v; endgroup\n"
        "  cg_t cg = new;\n"
        "  virtual tr6_if vif;\n"
        "  process p; mailbox mb; semaphore sem;\n"
        "endmodule\n");
    for (const auto& w : warnings) INFO(w.line << ": " << w.message);
    CHECK(warnings.empty());
}

TEST_CASE("type refs: a type a macro expanded to isn't checked", "[typecheck][phase6.21]")
{
    F f;
    CHECK(f.compile("/tr7/m.sv",
                    "`define TR7_DECL(n) Tr7NoSuch n;\n"
                    "module tr7_m;\n"
                    "  `TR7_DECL(x)\n"
                    "endmodule\n")
              .empty());
    // Nor one written as a macro argument: its recorded column is the
    // expansion's, not the argument's (disclosed in plan.md §6.21 step 3).
    CHECK(f.compile("/tr7/a.sv",
                    "`define TR7_VAR(t, n) t n;\n"
                    "module tr7_a;\n"
                    "  `TR7_VAR(Tr7Arg, y)\n"
                    "endmodule\n")
              .empty());
}

TEST_CASE("type refs: no check without a project config", "[typecheck][phase6.21]")
{
    F f;
    f.ctrl.compile("/tr8/m.sv", "module tr8_m;\n  Tr8Missing x;\nendmodule\n");
    CHECK(f.rows().empty());
}

TEST_CASE("type refs: a warning clears once another file declares the type",
          "[typecheck][phase6.21]")
{
    F f;
    std::vector<std::string> refreshed;
    REQUIRE(f.compile("/tr9/b.sv",
                      "module tr9_b;\n  import tr9_p::*;\n  Tr9X x;\nendmodule\n", &refreshed)
                .size() == 1);
    CHECK(refreshed.empty());
    f.compile("/tr9/a.sv", "package tr9_p;\n  class Tr9X; endclass\nendpackage\n", &refreshed);
    CHECK(f.rows().empty());
    CHECK(refreshed == std::vector<std::string>{"/tr9/b.sv"});
}

TEST_CASE("type refs: a class used before its declaration needs a forward typedef",
          "[typecheck][phase6.21]")
{
    F f;
    const auto late = f.compile("/tr10/a.sv",
        "package tr10_p;\n"
        "  class A; B b; endclass\n"
        "  class B; endclass\n"
        "endpackage\n");
    REQUIRE(late.size() == 1);
    CHECK(late[0].message.find("is not visible here") != std::string::npos);
    CHECK(f.compile("/tr10/a.sv",
                    "package tr10_p;\n"
                    "  typedef class B;\n"
                    "  class A; B b; endclass\n"
                    "  class B; endclass\n"
                    "endpackage\n")
              .empty());
    CHECK(f.rows().empty());
}

TEST_CASE("type refs: recompiling with the type fixed clears its warning",
          "[typecheck][phase6.21]")
{
    F f;
    f.compile("/tr11/pkg.sv", "package tr11_p;\n  class Tr11Item; endclass\nendpackage\n");
    REQUIRE(f.compile("/tr11/use.sv",
                      "module tr11_m;\n  import tr11_p::*;\n  Tr11Missing x;\nendmodule\n")
                .size() == 1);
    CHECK(f.compile("/tr11/use.sv",
                    "module tr11_m;\n  import tr11_p::*;\n  Tr11Item x;\nendmodule\n")
              .empty());
    CHECK(f.rows().empty());
    CHECK(f.sdb.diagnosticsForFile("/tr11/use.sv").empty());
}

// plan.md §6.40 D9: a commit used to re-check every 'reference' warning in
// the project, so a load cost units x warnings lookups (a user's project:
// 12 h at 100% CPU). Now only the warnings naming what it declares.
TEST_CASE("type refs: a commit re-checks only the warnings naming what it declares",
          "[typecheck][d9]")
{
    F f;
    size_t checked = 0;
    f.ctrl.setTypeChecker([&](SymbolDatabase& db, const std::string& path,
                              const std::unordered_map<std::string, std::string>& texts,
                              const std::vector<TypeRefRecord>& refs) {
        checked += refs.size();
        return checkTypeRefs(db, path, texts, refs);
    });
    REQUIRE(f.compile("/tr12/b.sv",
                      "module tr12_b;\n  import tr12_p::*;\n  Tr12X x;\n  Tr12Y y;\nendmodule\n")
                .size() == 2);
    REQUIRE(f.compile("/tr12/c.sv", "module tr12_c;\n  Tr12Z z;\nendmodule\n")
                .size() == 1);
    checked = 0;
    std::vector<std::string> refreshed;
    f.compile("/tr12/a.sv", "package tr12_p;\n  class Tr12X; endclass\nendpackage\n", &refreshed);
    CHECK(checked == 1); // b's Tr12X; not Tr12Y, not c's Tr12Z
    CHECK(refreshed == std::vector<std::string>{"/tr12/b.sv"});
    std::vector<std::string> left;
    for (const auto& r : f.rows()) left.push_back(r.subject);
    CHECK(left == std::vector<std::string>{"Tr12Y", "Tr12Z"});
}

TEST_CASE("type refs: a unit with an export re-checks every warning", "[typecheck][d9]")
{
    F f;
    f.compile("/tr13/q.sv", "package tr13_q;\n  class Tr13T; endclass\nendpackage\n");
    f.compile("/tr13/p.sv", "package tr13_p;\nendpackage\n");
    REQUIRE(f.compile("/tr13/u.sv", "module tr13_u;\n  import tr13_p::*;\n  Tr13T t;\nendmodule\n")
                .size() == 1);
    // p declares no Tr13T, but now exports it.
    std::vector<std::string> refreshed;
    f.compile("/tr13/p.sv",
              "package tr13_p;\n  import tr13_q::*;\n  export tr13_q::*;\nendpackage\n",
              &refreshed);
    CHECK(f.rows().empty());
    CHECK(refreshed == std::vector<std::string>{"/tr13/u.sv"});
}

TEST_CASE("type refs: a specific import of a re-exported name is visible", "[typecheck][export]")
{
    F f;
    f.compile("/tr15/pa.sv", "package tr15_pa;\n  typedef int a_t;\n  class C; endclass\nendpackage\n");
    f.compile("/tr15/pb.sv",
              "package tr15_pb;\n  import tr15_pa::a_t;\n  export tr15_pa::a_t;\n"
              "  import tr15_pa::C;\n  export tr15_pa::C;\nendpackage\n");
    const std::string top = "module tr15_top;\n  import tr15_pb::a_t;\n  import tr15_pb::C;\n"
                            "  a_t x;\n  C obj;\nendmodule\n";
    CHECK(f.compile("/tr15/top.sv", top).empty());
    // A name tr15_pb imports but no longer exports is not visible.
    f.compile("/tr15/pb.sv",
              "package tr15_pb;\n  import tr15_pa::a_t;\n  export tr15_pa::a_t;\n"
              "  import tr15_pa::C;\nendpackage\n");
    const auto w = f.compile("/tr15/top.sv", top + "\n");
    REQUIRE(w.size() == 1);
    CHECK(w[0].line == 5);
}

TEST_CASE("type refs: pkg::name of a re-exported name is known", "[typecheck][export]")
{
    F f;
    f.compile("/tr16/pa.sv", "package tr16_pa;\n  typedef int a_t;\n  class C; endclass\nendpackage\n");
    f.compile("/tr16/pb.sv",
              "package tr16_pb;\n  import tr16_pa::a_t;\n  export tr16_pa::a_t;\n"
              "  import tr16_pa::C;\nendpackage\n");
    f.compile("/tr16/pw.sv",
              "package tr16_pw;\n  import tr16_pa::*;\n  export tr16_pa::*;\nendpackage\n");
    const auto w = f.compile("/tr16/top.sv",
                             "module tr16_top;\n"
                             "  tr16_pb::a_t x;\n"
                             "  tr16_pw::a_t y;\n"
                             "  tr16_pw::C c1;\n"
                             "  tr16_pb::C c2;\n" // imported, not exported
                             "endmodule\n");
    REQUIRE(w.size() == 1);
    CHECK(w[0].line == 5);
    CHECK(w[0].message == "unknown type 'C' in 'tr16_pb'");
}

TEST_CASE("type refs: a load's commits defer the re-check to refreshDeferred", "[typecheck][d9]")
{
    F f;
    REQUIRE(f.compile("/tr14/b.sv", "module tr14_b;\n  import tr14_p::*;\n  Tr14X x;\nendmodule\n")
                .size() == 1);
    auto job = f.ctrl.prepare("/tr14/a.sv", "package tr14_p;\n  class Tr14X; endclass\nendpackage\n",
                              &f.config);
    REQUIRE(!job.cached);
    std::vector<std::string> refreshed;
    f.ctrl.commit(f.ctrl.parse(std::move(job)), nullptr, &refreshed, /*deferRefresh=*/true);
    CHECK(refreshed.empty());
    CHECK(f.rows().size() == 1); // not yet
    f.ctrl.refreshDeferred(&refreshed);
    CHECK(f.rows().empty());
    CHECK(refreshed == std::vector<std::string>{"/tr14/b.sv"});
    f.ctrl.refreshDeferred(&refreshed); // nothing left
    CHECK(refreshed.empty());
}

// ---------------------------------------------------------------------------
// plan.md §6.48
// ---------------------------------------------------------------------------

TEST_CASE("type refs: a warning's range covers the type's name (plan.md §6.48 S1)",
          "[typecheck][s48]")
{
    F f;
    const auto warnings = f.compile("/tr48a/m.sv",
                                    "module tr48a_m;\n  Tr48Missing x;\n  q48::Gone y;\nendmodule\n");
    REQUIRE(warnings.size() == 2);
    CHECK(warnings[0].column == 2);
    CHECK(warnings[0].endColumn == 2 + 11); // Tr48Missing
    CHECK(warnings[1].column == 7);
    CHECK(warnings[1].endColumn == 7 + 4);  // Gone
    // Stored with it, and a refresh re-made row keeps it.
    const auto stored = f.sdb.diagnosticsForFile("/tr48a/m.sv");
    REQUIRE(stored.size() == 2);
    CHECK(stored[0].endCol == 13);
}

TEST_CASE("type refs: names in #(...) and casts may be values (plan.md §6.48 S2)",
          "[typecheck][s48]")
{
    F f;
    f.compile("/tr48b/p.sv",
              "package tr48b_p;\n"
              "  localparam int W = 8;\n"
              "  typedef enum {A48, B48} e48_t;\n"
              "  class Box48 #(type T = int, int N = 1); endclass\n"
              "endpackage\n");
    const auto warnings = f.compile("/tr48b/m.sv",
        "module tr48b_sub #(parameter int P = 1); endmodule\n"        // 1
        "module tr48b_m #(parameter int N = 4);\n"                    // 2
        "  import tr48b_p::*;\n"                                      // 3
        "  localparam int K = N'(3);\n"                               // 4: value cast
        "  Box48 #(int, N) a;\n"                                      // 5
        "  Box48 #(e48_t, W) b;\n"                                    // 6
        "  Box48 #(A48) c;\n"                                         // 7: an enum literal
        "  Box48 #(Tr48Missing) d;\n"                                 // 8
        "  Box48 #(Box48 #(Tr48Gone)) e;\n"                           // 9
        "  Box48 #(Tr48Strict #(int)) g;\n"                           // 10
        "  Box48 #(tr48b_p::Nope) h;\n"                               // 11
        "  tr48b_sub #(.P(N)) u1();\n"                                // 12
        "  tr48b_sub #(.P(Tr48Undef)) u2();\n"                        // 13
        "  logic [7:0] x, y;\n"                                       // 14
        "  initial begin y = W'(x); y = e48_t'(x); y = Tr48Bad'(x); end\n" // 15
        "endmodule\n");
    std::vector<std::pair<int, std::string>> got;
    for (const auto& w : warnings) got.push_back({w.line, w.message});
    for (const auto& [l, m] : got) UNSCOPED_INFO(l << ": " << m);
    CHECK(got == std::vector<std::pair<int, std::string>>{
                     {8, "unknown type or parameter 'Tr48Missing'"},
                     {9, "unknown type or parameter 'Tr48Gone'"},
                     {10, "unknown type 'Tr48Strict'"},
                     {11, "unknown type or parameter 'Nope' in 'tr48b_p'"},
                     {13, "unknown type or parameter 'Tr48Undef'"},
                     {15, "unknown type or parameter 'Tr48Bad'"}});
    // A value cache doesn't make a type visible: `W` is a value, so as a
    // declared type it is still flagged.
    const auto strict = f.compile("/tr48b/s.sv",
        "module tr48b_s;\n  import tr48b_p::*;\n  Box48 #(W) a;\n  W b;\nendmodule\n");
    REQUIRE(strict.size() == 1);
    CHECK(strict[0].line == 4);
    CHECK(strict[0].message == "unknown type 'W'");
}

TEST_CASE("type refs: a value warning clears when a parameter of its name is declared",
          "[typecheck][s48]")
{
    F f;
    REQUIRE(f.compile("/tr48c/m.sv",
                      "module tr48c_m;\n  import tr48c_p::*;\n  logic [7:0] y;\n"
                      "  initial y = Tr48W'(y);\nendmodule\n")
                .size() == 1);
    REQUIRE(f.rows().size() == 1);
    CHECK(f.rows()[0].subject == "Tr48W?");
    // Declaring a value parameter of that name clears it (a type-only
    // re-check would keep it).
    f.compile("/tr48c/p.sv", "package tr48c_p;\n  localparam int Tr48W = 4;\nendpackage\n");
    CHECK(f.rows().empty());
}

TEST_CASE("type refs: a stored reference from before §6.48 S2 still parses",
          "[typecheck][s48]")
{
    // Five fields: the old format. Read through a recheck of a unit whose
    // stored row has no sixth field.
    const std::string root = (fs::temp_directory_path() / "svlsp_test_tr48d").string();
    writeFile(root + "/m.sv", "module tr48d_m;\n  Tr48dT x;\nendmodule\n");
    F f;
    f.compile(root + "/m.sv", "module tr48d_m;\n  Tr48dT x;\nendmodule\n");
    const int64_t fid = f.sdb.fileIdFor(root + "/m.sv");
    f.sdb.replaceUnitChecks(fid, "types", "Tr48dT\x1f\x1f" "2\x1f" "2\x1f\n");
    f.ctrl.recheckUnits({root + "/m.sv"}, {{}, {"Tr48dT"}});
    const auto rows = f.rows();
    REQUIRE(rows.size() == 1);
    CHECK(rows[0].subject == "Tr48dT");
}

TEST_CASE("type refs: a declaration that goes re-flags the other files at once "
          "(plan.md §6.48 S3)",
          "[typecheck][s48]")
{
    const std::string root = (fs::temp_directory_path() / "svlsp_test_tr48e").string();
    const std::string pkgWith =
        "package tr48e_p;\n"
        "  class Tr48eC; endclass\n"
        "  function automatic int tr48e_f(int a); return a; endfunction\n"
        "endpackage\n";
    const std::string use =
        "module tr48e_m;\n"
        "  import tr48e_p::*;\n"
        "  import tr48e_p::Tr48eC;\n"
        "  Tr48eC c;\n"
        "  int r;\n"
        "  initial r = tr48e_f();\n"
        "endmodule\n";
    writeFile(root + "/p.sv", pkgWith);
    writeFile(root + "/use.sv", use);
    F f;
    f.ctrl.setCalleeResolver(resolveCallees);
    f.compile(root + "/p.sv", pkgWith);
    f.compile(root + "/use.sv", use);
    // The call misses `a`: one 'call' row; no type or import rows.
    CHECK(f.rows().empty());
    REQUIRE(f.sdb.diagnosticsFromSource("call").size() == 1);
    const auto call = f.sdb.diagnosticsForFile(root + "/use.sv");
    REQUIRE(call.size() == 1);
    CHECK(call[0].col == 14);           // over the callee's name (S1)
    CHECK(call[0].endCol == 14 + 7);

    // The class goes and the function loses its argument: use.sv is
    // re-checked in the same commit, without being recompiled.
    const std::string pkgWithout =
        "package tr48e_p;\n"
        "  function automatic int tr48e_f(); return 0; endfunction\n"
        "endpackage\n";
    std::vector<std::string> refreshed;
    f.compile(root + "/p.sv", pkgWithout, &refreshed);
    CHECK(std::find(refreshed.begin(), refreshed.end(), root + "/use.sv") != refreshed.end());
    const auto rows = f.rows();
    REQUIRE(rows.size() == 1);
    CHECK(rows[0].subject == "Tr48eC");
    CHECK(rows[0].line == 4);
    CHECK(f.sdb.diagnosticsFromSource("call").empty()); // nothing missing now
    CHECK(f.sdb.diagnosticsFromSource("import").size() == 1);

    // Putting it back clears them.
    refreshed.clear();
    f.compile(root + "/p.sv", pkgWith, &refreshed);
    CHECK(f.rows().empty());
    CHECK(f.sdb.diagnosticsFromSource("import").empty());
    CHECK(f.sdb.diagnosticsFromSource("call").size() == 1);
}

TEST_CASE("type refs: editing a body or a module's signals re-checks nothing (plan.md §6.48 S3)",
          "[typecheck][s48]")
{
    const std::string root = (fs::temp_directory_path() / "svlsp_test_tr48f").string();
    writeFile(root + "/use.sv", "module tr48f_u;\n  Tr48fMissing x;\nendmodule\n");
    F f;
    f.compile(root + "/use.sv", "module tr48f_u;\n  Tr48fMissing x;\nendmodule\n");
    size_t checks = 0;
    f.ctrl.setTypeChecker([&](SymbolDatabase& db, const std::string& path,
                              const std::unordered_map<std::string, std::string>& texts,
                              const std::vector<TypeRefRecord>& refs) {
        if (path != "/tr48f/m.sv") checks += refs.size();
        return checkTypeRefs(db, path, texts, refs);
    });
    f.compile("/tr48f/m.sv",
              "module tr48f_m;\n  logic aa;\n  function void f(); int loc1; endfunction\nendmodule\n");
    f.compile("/tr48f/m.sv",
              "module tr48f_m;\n  logic ab;\n  function void f(); int loc2; endfunction\nendmodule\n");
    CHECK(checks == 0);
    CHECK(f.rows().size() == 1);
}

TEST_CASE("liveChangedNames: what others can use, and a port's function (plan.md §6.48 S3)",
          "[typecheck][s48]")
{
    using D = SymbolDatabase::Declaration;
    std::vector<D> before{{"", "gone_c", "Class", ""}, {"m", "sig", "Signal", ""},
                          {"p", "x", "Signal", ""},    {"p", "y", "Signal", ""},
                          {"p", "p", "Package", ""},   {"p::f", "a", "Port", "int a"},
                          {"p::f", "loc", "Signal", ""},
                          {"p", "C", "Class", ""},     {"p::C", "body", "Task", ""},
                          {"p::C", "T", "TypeParameter", ""},
                          {"p::C::body", "phase", "Port", "uvm_phase phase"}};
    std::vector<D> after{{"p", "p", "Package", ""}, {"p", "x", "Signal", ""}};
    std::sort(before.begin(), before.end());
    std::sort(after.begin(), after.end());
    const auto names = CompilationController::liveChangedNames(before, after);
    CHECK(names.changed.count("gone_c"));
    CHECK(names.changed.count("y"));         // a package's: an import's item
    CHECK(names.changed.count("f"));         // lost a port
    CHECK_FALSE(names.changed.count("sig")); // a module's signal
    CHECK_FALSE(names.changed.count("loc")); // a body's local
    CHECK_FALSE(names.changed.count("a"));
    // A class that goes: its own name; not its members, its type
    // parameters or its methods' ports (every class has a `body`, `T`).
    CHECK(names.changed.count("C"));
    CHECK_FALSE(names.changed.count("body"));
    CHECK_FALSE(names.changed.count("T"));
    CHECK_FALSE(names.changed.count("phase"));
    CHECK(names.added.empty());
}
