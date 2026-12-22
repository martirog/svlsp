#include <catch2/catch_test_macros.hpp>
#include "compiler/parse_record.h"
#include "compiler/sv_tree_walker.h"
#include <algorithm>
#include <fstream>
#include <sstream>

static WalkResult walkSource(const std::string& src) {
    return SvTreeWalker::walk(src);
}

static WalkResult walkFile(const std::string& path) {
    std::ifstream f(path);
    REQUIRE(f.is_open());
    std::ostringstream ss;
    ss << f.rdbuf();
    return SvTreeWalker::walk(ss.str());
}

static const ParseRecord* findRecord(const std::vector<ParseRecord>& recs,
                                      ParseRecordKind kind, const std::string& name = "") {
    for (const auto& r : recs)
        if (r.kind == kind && (name.empty() || r.name == name)) return &r;
    return nullptr;
}

static int countKind(const std::vector<ParseRecord>& recs, ParseRecordKind kind) {
    return static_cast<int>(
        std::count_if(recs.begin(), recs.end(),
                      [kind](const ParseRecord& r) { return r.kind == kind; }));
}

// ---------------------------------------------------------------------------
// Module
// ---------------------------------------------------------------------------

TEST_CASE("module record emitted for inline source", "[compiler][listener]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource("module top; endmodule\n");
    REQUIRE(errs.empty());
    auto* r = findRecord(recs, ParseRecordKind::Module, "top");
    REQUIRE(r != nullptr);
    CHECK(r->line == 1);
}

TEST_CASE("module record from module_basic.sv", "[compiler][listener]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkFile(SV_EXAMPLES_DIR "/module_basic.sv");
    REQUIRE(errs.empty());
    REQUIRE(findRecord(recs, ParseRecordKind::Module, "adder") != nullptr);
}

TEST_CASE("multiple modules produce multiple records", "[compiler][listener]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "module a; endmodule\n"
        "module b; endmodule\n");
    REQUIRE(errs.empty());
    CHECK(countKind(recs, ParseRecordKind::Module) == 2);
    REQUIRE(findRecord(recs, ParseRecordKind::Module, "a") != nullptr);
    REQUIRE(findRecord(recs, ParseRecordKind::Module, "b") != nullptr);
}

TEST_CASE("module line number is correct", "[compiler][listener]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "\n"
        "\n"
        "module positioned; endmodule\n");
    REQUIRE(errs.empty());
    auto* r = findRecord(recs, ParseRecordKind::Module, "positioned");
    REQUIRE(r != nullptr);
    CHECK(r->line == 3);
}

// ---------------------------------------------------------------------------
// Interface
// ---------------------------------------------------------------------------

TEST_CASE("interface record from interfaces.sv", "[compiler][listener]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkFile(SV_EXAMPLES_DIR "/interfaces.sv");
    REQUIRE(errs.empty());
    REQUIRE(findRecord(recs, ParseRecordKind::Interface, "bus_if") != nullptr);
}

TEST_CASE("interface record emitted for inline source", "[compiler][listener]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource("interface my_if; endinterface\n");
    REQUIRE(errs.empty());
    REQUIRE(findRecord(recs, ParseRecordKind::Interface, "my_if") != nullptr);
}

// ---------------------------------------------------------------------------
// Package
// ---------------------------------------------------------------------------

TEST_CASE("package record from packages.sv", "[compiler][listener]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkFile(SV_EXAMPLES_DIR "/packages.sv");
    REQUIRE(errs.empty());
    REQUIRE(findRecord(recs, ParseRecordKind::Package, "math_pkg") != nullptr);
    REQUIRE(findRecord(recs, ParseRecordKind::Package, "bus_pkg") != nullptr);
}

TEST_CASE("package record emitted for inline source", "[compiler][listener]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource("package my_pkg; endpackage\n");
    REQUIRE(errs.empty());
    REQUIRE(findRecord(recs, ParseRecordKind::Package, "my_pkg") != nullptr);
}

// ---------------------------------------------------------------------------
// Class
// ---------------------------------------------------------------------------

TEST_CASE("class records from classes.sv", "[compiler][listener]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkFile(SV_EXAMPLES_DIR "/classes.sv");
    REQUIRE(errs.empty());
    REQUIRE(findRecord(recs, ParseRecordKind::Class, "Packet") != nullptr);
    REQUIRE(findRecord(recs, ParseRecordKind::Class, "ErrPacket") != nullptr);
    REQUIRE(findRecord(recs, ParseRecordKind::Class, "BurstPacket") != nullptr);
}

TEST_CASE("class record emitted for inline source", "[compiler][listener]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource("class Foo; endclass\n");
    REQUIRE(errs.empty());
    REQUIRE(findRecord(recs, ParseRecordKind::Class, "Foo") != nullptr);
}

// ---------------------------------------------------------------------------
// Function and Task
// ---------------------------------------------------------------------------

TEST_CASE("function and task records from functions_tasks.sv", "[compiler][listener]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkFile(SV_EXAMPLES_DIR "/functions_tasks.sv");
    REQUIRE(errs.empty());
    REQUIRE(findRecord(recs, ParseRecordKind::Function, "byte_reverse") != nullptr);
    REQUIRE(findRecord(recs, ParseRecordKind::Function, "clog2") != nullptr);
    REQUIRE(findRecord(recs, ParseRecordKind::Task, "drive_bus") != nullptr);
    REQUIRE(findRecord(recs, ParseRecordKind::Task, "wait_cycles") != nullptr);
}

TEST_CASE("task record emitted for inline source", "[compiler][listener]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "module m;\n"
        "  task automatic delay(input int n); repeat(n) @(posedge clk); endtask\n"
        "endmodule\n");
    REQUIRE(errs.empty());
    REQUIRE(findRecord(recs, ParseRecordKind::Task, "delay") != nullptr);
}

// ---------------------------------------------------------------------------
// Ports
// ---------------------------------------------------------------------------

TEST_CASE("ANSI port records emitted", "[compiler][listener]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "module m (input logic clk, input logic rst, output logic q);\n"
        "endmodule\n");
    REQUIRE(errs.empty());
    CHECK(countKind(recs, ParseRecordKind::Port) == 3);
    REQUIRE(findRecord(recs, ParseRecordKind::Port, "clk") != nullptr);
    REQUIRE(findRecord(recs, ParseRecordKind::Port, "rst") != nullptr);
    REQUIRE(findRecord(recs, ParseRecordKind::Port, "q") != nullptr);
}

TEST_CASE("port records from module_basic.sv", "[compiler][listener]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkFile(SV_EXAMPLES_DIR "/module_basic.sv");
    REQUIRE(errs.empty());
    CHECK(countKind(recs, ParseRecordKind::Port) == 3);
    for (const char* name : {"a", "b", "sum"}) {
        const auto* r = findRecord(recs, ParseRecordKind::Port, name);
        REQUIRE(r != nullptr);
        CHECK(r->parent == "adder");
    }
}

// ---------------------------------------------------------------------------
// Signal declarations — data_declaration
// ---------------------------------------------------------------------------

TEST_CASE("multiple signals from comma-separated data_declaration", "[compiler][listener][phase44]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "module m;\n"
        "  logic a, b, c;\n"
        "endmodule\n");
    REQUIRE(errs.empty());
    REQUIRE(findRecord(recs, ParseRecordKind::Signal, "a") != nullptr);
    REQUIRE(findRecord(recs, ParseRecordKind::Signal, "b") != nullptr);
    REQUIRE(findRecord(recs, ParseRecordKind::Signal, "c") != nullptr);
}

TEST_CASE("signal record from net_declaration inside module", "[compiler][listener][phase44]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "module m;\n"
        "  wire w;\n"
        "endmodule\n");
    REQUIRE(errs.empty());
    REQUIRE(findRecord(recs, ParseRecordKind::Signal, "w") != nullptr);
}

TEST_CASE("signals from functions_tasks.sv captured", "[compiler][listener][phase44]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkFile(SV_EXAMPLES_DIR "/functions_tasks.sv");
    REQUIRE(errs.empty());
    REQUIRE(findRecord(recs, ParseRecordKind::Signal, "data") != nullptr);
    REQUIRE(findRecord(recs, ParseRecordKind::Signal, "clk")  != nullptr);
}

// ---------------------------------------------------------------------------
// Signal detail (declared type, for dot-completion's object-type resolution
// — plan.md §6.10)
// ---------------------------------------------------------------------------

TEST_CASE("class-typed signal records its declared type in detail", "[compiler][listener][phase6.10]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "module m;\n"
        "  MyClass foo;\n"
        "endmodule\n");
    REQUIRE(errs.empty());
    auto* r = findRecord(recs, ParseRecordKind::Signal, "foo");
    REQUIRE(r != nullptr);
    CHECK(r->detail == "MyClass");
}

TEST_CASE("built-in-typed signal leaves detail empty", "[compiler][listener][phase6.10]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "module m;\n"
        "  logic [7:0] data;\n"
        "endmodule\n");
    REQUIRE(errs.empty());
    auto* r = findRecord(recs, ParseRecordKind::Signal, "data");
    REQUIRE(r != nullptr);
    CHECK(r->detail.empty());
}

// ---------------------------------------------------------------------------
// Built-in container/type detail tags (plan.md §6.13 -- built-in method
// completion). Each tag/literal type name below is looked up by
// src/lsp/sv_builtin_methods.h's builtinMethodsFor() at the completion
// call site.
// ---------------------------------------------------------------------------

TEST_CASE("queue-typed signal is tagged $queue", "[compiler][listener][phase6.13]") {
    // Also the §6.15 regression: a built-in scalar element type has no tag,
    // so the detail stays exactly the single container tag, with no element
    // layer after it.
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "module m;\n"
        "  int q[$];\n"
        "endmodule\n");
    REQUIRE(errs.empty());
    auto* r = findRecord(recs, ParseRecordKind::Signal, "q");
    REQUIRE(r != nullptr);
    CHECK(r->detail == CONTAINER_QUEUE);
}

TEST_CASE("associative-array-typed signal is tagged $assoc_array", "[compiler][listener][phase6.13]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "module m;\n"
        "  int aa[string];\n"
        "endmodule\n");
    REQUIRE(errs.empty());
    auto* r = findRecord(recs, ParseRecordKind::Signal, "aa");
    REQUIRE(r != nullptr);
    CHECK(r->detail == CONTAINER_ASSOC);
}

TEST_CASE("dynamic-array-typed signal is tagged $dynamic_array", "[compiler][listener][phase6.13]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "module m;\n"
        "  int arr[];\n"
        "endmodule\n");
    REQUIRE(errs.empty());
    auto* r = findRecord(recs, ParseRecordKind::Signal, "arr");
    REQUIRE(r != nullptr);
    CHECK(r->detail == CONTAINER_DYNAMIC_ARRAY);
}

TEST_CASE("fixed-size-array-typed signal is tagged $fixed_array", "[compiler][listener][phase6.13]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "module m;\n"
        "  int arr[8];\n"
        "endmodule\n");
    REQUIRE(errs.empty());
    auto* r = findRecord(recs, ParseRecordKind::Signal, "arr");
    REQUIRE(r != nullptr);
    CHECK(r->detail == CONTAINER_FIXED_ARRAY);
}

TEST_CASE("string-typed signal is tagged $string", "[compiler][listener][phase6.13]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "module m;\n"
        "  string s;\n"
        "endmodule\n");
    REQUIRE(errs.empty());
    auto* r = findRecord(recs, ParseRecordKind::Signal, "s");
    REQUIRE(r != nullptr);
    CHECK(r->detail == CONTAINER_STRING);
}

TEST_CASE("event-typed signal is tagged $event", "[compiler][listener][phase6.13]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "module m;\n"
        "  event e;\n"
        "endmodule\n");
    REQUIRE(errs.empty());
    auto* r = findRecord(recs, ParseRecordKind::Signal, "e");
    REQUIRE(r != nullptr);
    CHECK(r->detail == CONTAINER_EVENT);
}

TEST_CASE("mailbox-typed signal records its declared type in detail (regression, no tree-walker change needed)",
          "[compiler][listener][phase6.13]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "module m;\n"
        "  mailbox #(int) mbx;\n"
        "endmodule\n");
    REQUIRE(errs.empty());
    auto* r = findRecord(recs, ParseRecordKind::Signal, "mbx");
    REQUIRE(r != nullptr);
    CHECK(r->detail == "mailbox");
}

TEST_CASE("process-typed signal records its declared type in detail (regression, no tree-walker change needed)",
          "[compiler][listener][phase6.13]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "module m;\n"
        "  process p;\n"
        "endmodule\n");
    REQUIRE(errs.empty());
    auto* r = findRecord(recs, ParseRecordKind::Signal, "p");
    REQUIRE(r != nullptr);
    CHECK(r->detail == "process");
}

TEST_CASE("semaphore-typed signal records its declared type in detail (regression, no tree-walker change needed)",
          "[compiler][listener][phase6.13]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "module m;\n"
        "  semaphore sem;\n"
        "endmodule\n");
    REQUIRE(errs.empty());
    auto* r = findRecord(recs, ParseRecordKind::Signal, "sem");
    REQUIRE(r != nullptr);
    CHECK(r->detail == "semaphore");
}

TEST_CASE("queue-typed and plain declarators sharing one data_type are tagged independently",
          "[compiler][listener][phase6.13]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "module m;\n"
        "  int a[$], b;\n"
        "endmodule\n");
    REQUIRE(errs.empty());
    auto* ra = findRecord(recs, ParseRecordKind::Signal, "a");
    auto* rb = findRecord(recs, ParseRecordKind::Signal, "b");
    REQUIRE(ra != nullptr);
    REQUIRE(rb != nullptr);
    CHECK(ra->detail == CONTAINER_QUEUE);
    CHECK(rb->detail.empty());
}

// ---------------------------------------------------------------------------
// Layered container/element detail (plan.md §6.15 -- queue/associative-array
// element access completion). A container-typed declarator's detail now
// encodes the *whole* dimension shape, outermost first, ending in the
// element's own type/tag -- not just the outermost container's tag alone.
// ---------------------------------------------------------------------------

TEST_CASE("class-typed queue is tagged $queue:ClassName (element type appended)",
          "[compiler][listener][phase6.15]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "class MyClass; endclass\n"
        "module m;\n"
        "  MyClass q[$];\n"
        "endmodule\n");
    REQUIRE(errs.empty());
    auto* r = findRecord(recs, ParseRecordKind::Signal, "q");
    REQUIRE(r != nullptr);
    CHECK(r->detail == std::string(CONTAINER_QUEUE) + ":MyClass");
}

TEST_CASE("string-element queue is tagged $queue:$string (container wins, element still recorded)",
          "[compiler][listener][phase6.15]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "module m;\n"
        "  string s[$];\n"
        "endmodule\n");
    REQUIRE(errs.empty());
    auto* r = findRecord(recs, ParseRecordKind::Signal, "s");
    REQUIRE(r != nullptr);
    CHECK(r->detail == std::string(CONTAINER_QUEUE) + ":" + CONTAINER_STRING);
}

TEST_CASE("a fixed array of queues of a class records all three layers, outermost first",
          "[compiler][listener][phase6.15]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "class MyClass; endclass\n"
        "module m;\n"
        "  MyClass arr[4][$];\n"
        "endmodule\n");
    REQUIRE(errs.empty());
    auto* r = findRecord(recs, ParseRecordKind::Signal, "arr");
    REQUIRE(r != nullptr);
    CHECK(r->detail == std::string(CONTAINER_FIXED_ARRAY) + ":" + CONTAINER_QUEUE + ":MyClass");
}

TEST_CASE("a fixed array of queues of int has only the two dimension layers, no element layer",
          "[compiler][listener][phase6.15]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "module m;\n"
        "  int arr[4][$];\n"
        "endmodule\n");
    REQUIRE(errs.empty());
    auto* r = findRecord(recs, ParseRecordKind::Signal, "arr");
    REQUIRE(r != nullptr);
    CHECK(r->detail == std::string(CONTAINER_FIXED_ARRAY) + ":" + CONTAINER_QUEUE);
}

TEST_CASE("associative array of a class is tagged $assoc_array:ClassName",
          "[compiler][listener][phase6.15]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "class MyClass; endclass\n"
        "module m;\n"
        "  MyClass aa[string];\n"
        "endmodule\n");
    REQUIRE(errs.empty());
    auto* r = findRecord(recs, ParseRecordKind::Signal, "aa");
    REQUIRE(r != nullptr);
    CHECK(r->detail == std::string(CONTAINER_ASSOC) + ":MyClass");
}

// ---------------------------------------------------------------------------
// Function/task prototypes -- pure virtual, extern, interface-class methods,
// DPI import (plan.md §6.16). None of these have a body (function_prototype/
// task_prototype, not function_body_declaration/task_body_declaration), so
// they need their own listeners -- previously entirely unrecorded.
// ---------------------------------------------------------------------------

TEST_CASE("pure virtual function is recorded as a Function symbol with its return type",
          "[compiler][listener][phase6.16]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "virtual class Base;\n"
        "  pure virtual function int get_val(int x);\n"
        "endclass\n");
    REQUIRE(errs.empty());
    auto* r = findRecord(recs, ParseRecordKind::Function, "get_val");
    REQUIRE(r != nullptr);
    CHECK(r->detail == "int");
    CHECK(r->endLine == 0);
}

TEST_CASE("pure virtual task is recorded as a Task symbol",
          "[compiler][listener][phase6.16]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "virtual class Base;\n"
        "  pure virtual task do_it(int x);\n"
        "endclass\n");
    REQUIRE(errs.empty());
    auto* r = findRecord(recs, ParseRecordKind::Task, "do_it");
    REQUIRE(r != nullptr);
    CHECK(r->endLine == 0);
}

TEST_CASE("extern function/task prototypes are recorded even with no body anywhere in the source",
          "[compiler][listener][phase6.16]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "class Base;\n"
        "  extern function int get_val(int x);\n"
        "  extern task do_it(int x);\n"
        "endclass\n");
    REQUIRE(errs.empty());
    auto* fn = findRecord(recs, ParseRecordKind::Function, "get_val");
    auto* tk = findRecord(recs, ParseRecordKind::Task, "do_it");
    REQUIRE(fn != nullptr);
    REQUIRE(tk != nullptr);
    CHECK(fn->detail == "int");
}

TEST_CASE("a pure-virtual method does not leak its scope onto declarations that follow it",
          "[compiler][listener][phase6.16]") {
    // Regression guard: pushId() unconditionally pushes a scope frame for
    // Function/Task records, normally popped by the body-form's own exit
    // listener. A prototype has no body -- if its own exit listener didn't
    // pop that frame, "y" below would be wrongly recorded as nested inside
    // get_val's scope instead of directly inside Base.
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "class Base;\n"
        "  pure virtual function int get_val(int x);\n"
        "  int y;\n"
        "endclass\n");
    REQUIRE(errs.empty());
    auto* y = findRecord(recs, ParseRecordKind::Signal, "y");
    REQUIRE(y != nullptr);
    CHECK(y->parent == "Base");
    CHECK(y->scope == "Base");
}

TEST_CASE("interface class parses cleanly and records itself plus its pure-virtual methods",
          "[compiler][listener][phase6.16]") {
    // Regression test for a separate, related bug found while investigating
    // this: interface_class_declaration was defined in the grammar but never
    // referenced from any reachable parent rule, so this construct always
    // produced spurious parse errors before this fix.
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "package p;\n"
        "  interface class Foo;\n"
        "    pure virtual function int get_val(int x);\n"
        "    pure virtual task do_it(int x);\n"
        "  endclass\n"
        "endpackage\n");
    REQUIRE(errs.empty());
    auto* cls = findRecord(recs, ParseRecordKind::Class, "Foo");
    REQUIRE(cls != nullptr);
    auto* fn = findRecord(recs, ParseRecordKind::Function, "get_val");
    auto* tk = findRecord(recs, ParseRecordKind::Task, "do_it");
    REQUIRE(fn != nullptr);
    REQUIRE(tk != nullptr);
    CHECK(fn->parent == "Foo");
    CHECK(tk->parent == "Foo");
}

TEST_CASE("interface class with multiple inheritance records only the first parent in detail",
          "[compiler][listener][phase6.16]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "package p;\n"
        "  interface class A;\n"
        "    pure virtual function int a_fn();\n"
        "  endclass\n"
        "  interface class B;\n"
        "    pure virtual function int b_fn();\n"
        "  endclass\n"
        "  interface class C extends A, B;\n"
        "    pure virtual function int c_fn();\n"
        "  endclass\n"
        "endpackage\n");
    REQUIRE(errs.empty());
    auto* c = findRecord(recs, ParseRecordKind::Class, "C");
    REQUIRE(c != nullptr);
    CHECK(c->detail == "A");
}

TEST_CASE("a pure-virtual method still resolves cleanly when the class extends an unresolved external base",
          "[compiler][listener][phase6.16]") {
    // Models the real-world shape that motivated this fix: a class
    // extending an unresolved base (e.g. UVM's uvm_object, never declared
    // in this same file) with a pure-virtual method of its own.
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "virtual class Base extends uvm_object;\n"
        "  pure virtual function Base get_policy(int par);\n"
        "endclass\n");
    REQUIRE(errs.empty());
    auto* r = findRecord(recs, ParseRecordKind::Function, "get_policy");
    REQUIRE(r != nullptr);
    CHECK(r->detail == "Base");
}

TEST_CASE("a DPI-imported function is recorded as a Function symbol",
          "[compiler][listener][phase6.16]") {
    // Falls out for free: dpi_function_proto/dpi_task_proto reduce to the
    // same function_prototype/task_prototype rules pure-virtual/extern
    // methods use, so no separate handling is needed for DPI imports.
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "import \"DPI-C\" function int foo(int x);\n");
    REQUIRE(errs.empty());
    auto* r = findRecord(recs, ParseRecordKind::Function, "foo");
    REQUIRE(r != nullptr);
}

// ---------------------------------------------------------------------------
// Function/task parameters -- tf_port_item (plan.md §6.22 follow-up).
// Recorded as ParseRecordKind::Port (same shape a module port already is),
// scoped to the enclosing function/task's own scope chain, powering
// SignatureHelpProvider's extension to bare function/task calls.
// ---------------------------------------------------------------------------

TEST_CASE("a function parameter is recorded as a Port scoped to the function",
          "[compiler][listener][phase6.22]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "function int add(input int a);\n"
        "  return a;\n"
        "endfunction\n");
    REQUIRE(errs.empty());
    auto* p = findRecord(recs, ParseRecordKind::Port, "a");
    REQUIRE(p != nullptr);
    CHECK(p->parent == "add");
    CHECK(p->scope == "add");
    // Plain `input` is the default direction -- dropped from detail as
    // noise; only type remains.
    CHECK(p->detail == "int");
}

TEST_CASE("a task parameter is recorded as a Port scoped to the task",
          "[compiler][listener][phase6.22]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "task automatic do_thing(input int x);\n"
        "endtask\n");
    REQUIRE(errs.empty());
    auto* p = findRecord(recs, ParseRecordKind::Port, "x");
    REQUIRE(p != nullptr);
    CHECK(p->scope == "do_thing");
}

TEST_CASE("a non-default parameter direction is kept in detail",
          "[compiler][listener][phase6.22]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "function void foo(output int b);\n"
        "endfunction\n");
    REQUIRE(errs.empty());
    auto* p = findRecord(recs, ParseRecordKind::Port, "b");
    REQUIRE(p != nullptr);
    CHECK(p->detail == "output int");
}

TEST_CASE("a two-token parameter direction keeps its real spacing",
          "[compiler][listener][phase6.22]") {
    // Regression guard for the verbatim-token-stream extraction: ctx->getText()
    // would strip the space and yield "constrefint" instead.
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "function void foo(const ref int x);\n"
        "endfunction\n");
    REQUIRE(errs.empty());
    auto* p = findRecord(recs, ParseRecordKind::Port, "x");
    REQUIRE(p != nullptr);
    CHECK(p->detail == "const ref int");
}

TEST_CASE("a default parameter value is appended after the separator",
          "[compiler][listener][phase6.22]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "function void foo(int width = 8);\n"
        "endfunction\n");
    REQUIRE(errs.empty());
    auto* p = findRecord(recs, ParseRecordKind::Port, "width");
    REQUIRE(p != nullptr);
    CHECK(p->detail == std::string("int") + PARAM_DEFAULT_VALUE_SEP + " = 8");
}

TEST_CASE("a class method's parameters are scoped to Class::method",
          "[compiler][listener][phase6.22]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "class C;\n"
        "  function int get(int i);\n"
        "    return i;\n"
        "  endfunction\n"
        "endclass\n");
    REQUIRE(errs.empty());
    auto* p = findRecord(recs, ParseRecordKind::Port, "i");
    REQUIRE(p != nullptr);
    CHECK(p->scope == "C::get");
}

TEST_CASE("a pure-virtual method's parameters are recorded even with no body",
          "[compiler][listener][phase6.22]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "class C;\n"
        "  pure virtual function int compute(int a, int b);\n"
        "endclass\n");
    REQUIRE(errs.empty());
    auto* pa = findRecord(recs, ParseRecordKind::Port, "a");
    auto* pb = findRecord(recs, ParseRecordKind::Port, "b");
    REQUIRE(pa != nullptr);
    REQUIRE(pb != nullptr);
    CHECK(pa->scope == "C::compute");
    CHECK(pb->scope == "C::compute");
}

// ---------------------------------------------------------------------------
// Comma-shorthand parameters (LRM 13.3): an argument with neither direction
// nor type inherits both from the previous one; a missing direction is
// inherited alone; a missing type is `logic` on the first argument or after
// an explicit direction. A bare trailing `b` parses as an unnamed parameter
// *of type* `b`, which the walker reinterprets as a name.
// ---------------------------------------------------------------------------

TEST_CASE("a comma-shorthand parameter inherits direction and type",
          "[compiler][listener][tf_shorthand]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "function int add(input int a, b);\n"
        "  return a + b;\n"
        "endfunction\n");
    REQUIRE(errs.empty());
    auto* pb = findRecord(recs, ParseRecordKind::Port, "b");
    REQUIRE(pb != nullptr);
    CHECK(pb->detail == "int");
    CHECK(pb->scope == "add");
    CHECK(pb->line == 1);
    CHECK(pb->column == 30);
}

TEST_CASE("a comma-shorthand parameter inherits a non-default direction",
          "[compiler][listener][tf_shorthand]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "task t(ref int a, b, c);\n"
        "endtask\n");
    REQUIRE(errs.empty());
    CHECK(countKind(recs, ParseRecordKind::Port) == 3);
    auto* pc = findRecord(recs, ParseRecordKind::Port, "c");
    REQUIRE(pc != nullptr);
    CHECK(pc->detail == "ref int");
}

TEST_CASE("a comma-shorthand parameter with a default or dimension inherits the type",
          "[compiler][listener][tf_shorthand]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "function void f(input int a = 1, b = 2, c[4]);\n"
        "endfunction\n");
    REQUIRE(errs.empty());
    auto* pb = findRecord(recs, ParseRecordKind::Port, "b");
    auto* pc = findRecord(recs, ParseRecordKind::Port, "c");
    REQUIRE(pb != nullptr);
    REQUIRE(pc != nullptr);
    CHECK(pb->detail == std::string("int") + PARAM_DEFAULT_VALUE_SEP + " = 2");
    // Unpacked dimensions are recorded after the separator (rendered after
    // the name, like a default).
    CHECK(pc->detail == std::string("int") + PARAM_DEFAULT_VALUE_SEP + "[4]");
}

TEST_CASE("a parameter's unpacked dimensions are recorded before its default",
          "[compiler][listener][tf_port]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "function void f(ref MyClass q[$], input int m[string][2] = '{default: 0});\n"
        "endfunction\n");
    REQUIRE(errs.empty());
    auto* pq = findRecord(recs, ParseRecordKind::Port, "q");
    auto* pm = findRecord(recs, ParseRecordKind::Port, "m");
    REQUIRE(pq != nullptr);
    REQUIRE(pm != nullptr);
    CHECK(pq->detail == std::string("ref MyClass") + PARAM_DEFAULT_VALUE_SEP + "[$]");
    CHECK(pm->detail.rfind(std::string("int") + PARAM_DEFAULT_VALUE_SEP + "[string][2] = ", 0) == 0);
    CHECK(portHasDefault(pm->detail));
    CHECK_FALSE(portHasDefault(pq->detail));
}

TEST_CASE("a comma-shorthand parameter inherits a class or packed type",
          "[compiler][listener][tf_shorthand]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "function void f(MyClass a, b);\n"
        "endfunction\n"
        "function void g(input logic [7:0] x, y);\n"
        "endfunction\n"
        "function void h(input [3:0] p, q);\n"
        "endfunction\n");
    REQUIRE(errs.empty());
    auto* pb = findRecord(recs, ParseRecordKind::Port, "b");
    auto* py = findRecord(recs, ParseRecordKind::Port, "y");
    auto* pq = findRecord(recs, ParseRecordKind::Port, "q");
    REQUIRE(pb != nullptr);
    REQUIRE(py != nullptr);
    REQUIRE(pq != nullptr);
    CHECK(pb->detail == "MyClass");
    CHECK(py->detail == "logic [7:0]");
    CHECK(pq->detail == "[3:0]");
}

TEST_CASE("an explicit direction with no type defaults the type to logic",
          "[compiler][listener][tf_shorthand]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "function void f(input int a, output b);\n"
        "endfunction\n");
    REQUIRE(errs.empty());
    auto* pb = findRecord(recs, ParseRecordKind::Port, "b");
    REQUIRE(pb != nullptr);
    CHECK(pb->detail == "output logic");
}

TEST_CASE("an untyped first parameter defaults to logic",
          "[compiler][listener][tf_shorthand]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "function void f(a, b);\n"
        "endfunction\n");
    REQUIRE(errs.empty());
    auto* pa = findRecord(recs, ParseRecordKind::Port, "a");
    auto* pb = findRecord(recs, ParseRecordKind::Port, "b");
    REQUIRE(pa != nullptr);
    REQUIRE(pb != nullptr);
    CHECK(pa->detail == "logic");
    CHECK(pb->detail == "logic");
}

TEST_CASE("a direction carries over to a later explicitly-typed parameter",
          "[compiler][listener][tf_shorthand]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "function void f(output int a, bit b);\n"
        "endfunction\n");
    REQUIRE(errs.empty());
    auto* pb = findRecord(recs, ParseRecordKind::Port, "b");
    REQUIRE(pb != nullptr);
    CHECK(pb->detail == "output bit");
}

TEST_CASE("a comma-shorthand parameter is recorded on a prototype",
          "[compiler][listener][tf_shorthand]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "class C;\n"
        "  pure virtual function void f(input int a, b);\n"
        "  extern task t(output bit x, y);\n"
        "endclass\n");
    REQUIRE(errs.empty());
    auto* pb = findRecord(recs, ParseRecordKind::Port, "b");
    auto* py = findRecord(recs, ParseRecordKind::Port, "y");
    REQUIRE(pb != nullptr);
    REQUIRE(py != nullptr);
    CHECK(pb->scope == "C::f");
    CHECK(pb->detail == "int");
    CHECK(py->scope == "C::t");
    CHECK(py->detail == "output bit");
}

TEST_CASE("a prototype's unnamed type-only parameters record nothing",
          "[compiler][listener][tf_shorthand]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "class C;\n"
        "  extern function void f(int, my_t);\n"
        "  pure virtual function void g(my_t);\n"
        "endclass\n");
    REQUIRE(errs.empty());
    CHECK(countKind(recs, ParseRecordKind::Port) == 0);
}

// ---------------------------------------------------------------------------
// Parent scope tracking
// ---------------------------------------------------------------------------

TEST_CASE("signal parent is the enclosing module name", "[compiler][listener][phase44]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "module my_mod;\n"
        "  logic sig;\n"
        "endmodule\n");
    REQUIRE(errs.empty());
    auto* r = findRecord(recs, ParseRecordKind::Signal, "sig");
    REQUIRE(r != nullptr);
    CHECK(r->parent == "my_mod");
}

TEST_CASE("port parent is the enclosing module name", "[compiler][listener][phase44]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "module top (input logic clk);\n"
        "endmodule\n");
    REQUIRE(errs.empty());
    auto* r = findRecord(recs, ParseRecordKind::Port, "clk");
    REQUIRE(r != nullptr);
    CHECK(r->parent == "top");
}

TEST_CASE("function parent is the enclosing module name", "[compiler][listener][phase44]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "module m;\n"
        "  function automatic int add(input int a, b); return a+b; endfunction\n"
        "endmodule\n");
    REQUIRE(errs.empty());
    auto* r = findRecord(recs, ParseRecordKind::Function, "add");
    REQUIRE(r != nullptr);
    CHECK(r->parent == "m");
}

TEST_CASE("top-level module has empty parent", "[compiler][listener][phase44]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource("module top_level; endmodule\n");
    REQUIRE(errs.empty());
    auto* r = findRecord(recs, ParseRecordKind::Module, "top_level");
    REQUIRE(r != nullptr);
    CHECK(r->parent == "");
}

// ---------------------------------------------------------------------------
// Port direction in detail
// ---------------------------------------------------------------------------

TEST_CASE("input port detail is 'input <type>'", "[compiler][listener][phase44]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "module m (input logic clk);\n"
        "endmodule\n");
    REQUIRE(errs.empty());
    auto* r = findRecord(recs, ParseRecordKind::Port, "clk");
    REQUIRE(r != nullptr);
    CHECK(r->detail == "input logic");
}

TEST_CASE("output port detail is 'output <type>'", "[compiler][listener][phase44]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "module m (output logic q);\n"
        "endmodule\n");
    REQUIRE(errs.empty());
    auto* r = findRecord(recs, ParseRecordKind::Port, "q");
    REQUIRE(r != nullptr);
    CHECK(r->detail == "output logic");
}

TEST_CASE("inout port detail is 'inout <type>'", "[compiler][listener][phase44]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "module m (inout wire bus);\n"
        "endmodule\n");
    REQUIRE(errs.empty());
    auto* r = findRecord(recs, ParseRecordKind::Port, "bus");
    REQUIRE(r != nullptr);
    CHECK(r->detail == "inout wire");
}

// ---------------------------------------------------------------------------
// Module/interface/program port type information (plan.md §6.28).
// ---------------------------------------------------------------------------

TEST_CASE("a module port's declared type is recorded in detail",
          "[compiler][listener][phase6.28]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "module m (input int width);\n"
        "endmodule\n");
    REQUIRE(errs.empty());
    auto* r = findRecord(recs, ParseRecordKind::Port, "width");
    REQUIRE(r != nullptr);
    CHECK(r->detail == "input int");
}

TEST_CASE("a module port with a user-defined type is recorded in detail",
          "[compiler][listener][phase6.28]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "module m (input MyIfcClass h);\n"
        "endmodule\n");
    REQUIRE(errs.empty());
    auto* r = findRecord(recs, ParseRecordKind::Port, "h");
    REQUIRE(r != nullptr);
    CHECK(r->detail == "input MyIfcClass");
}

TEST_CASE("an untyped/implicit module port keeps only its direction",
          "[compiler][listener][phase6.28]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "module m (input wire clk);\n"
        "endmodule\n");
    REQUIRE(errs.empty());
    auto* r = findRecord(recs, ParseRecordKind::Port, "clk");
    REQUIRE(r != nullptr);
    // `wire` alone is a net_type with an implicit data_type -- net_port_type
    // still captures the whole "wire" text, so this isn't truly untyped;
    // included to document that shape rather than assert a blank type.
    CHECK(r->detail == "input wire");
}

TEST_CASE("a module port's default value is appended after the separator",
          "[compiler][listener][phase6.28]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "module m (input int width = 8);\n"
        "endmodule\n");
    REQUIRE(errs.empty());
    auto* r = findRecord(recs, ParseRecordKind::Port, "width");
    REQUIRE(r != nullptr);
    CHECK(r->detail == std::string("input int") + PARAM_DEFAULT_VALUE_SEP + " = 8");
}

TEST_CASE("an interface port's detail is its interface header",
          "[compiler][listener][phase6.28]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "module m (my_if.mp h);\n"
        "endmodule\n");
    REQUIRE(errs.empty());
    auto* r = findRecord(recs, ParseRecordKind::Port, "h");
    REQUIRE(r != nullptr);
    CHECK(r->detail == "my_if.mp");
}

TEST_CASE("a variable-port-header (var) module port records its type",
          "[compiler][listener][phase6.28]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "module m (output var int q);\n"
        "endmodule\n");
    REQUIRE(errs.empty());
    auto* r = findRecord(recs, ParseRecordKind::Port, "q");
    REQUIRE(r != nullptr);
    CHECK(r->detail == "output var int");
}

// ---------------------------------------------------------------------------
// Class hierarchy
// ---------------------------------------------------------------------------

TEST_CASE("class with extends has parent class in detail", "[compiler][listener][phase44]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "class Base; endclass\n"
        "class Child extends Base; endclass\n");
    REQUIRE(errs.empty());
    auto* r = findRecord(recs, ParseRecordKind::Class, "Child");
    REQUIRE(r != nullptr);
    CHECK(r->detail == "Base");
}

TEST_CASE("class without extends has empty detail", "[compiler][listener][phase44]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource("class Standalone; endclass\n");
    REQUIRE(errs.empty());
    auto* r = findRecord(recs, ParseRecordKind::Class, "Standalone");
    REQUIRE(r != nullptr);
    CHECK(r->detail == "");
}

TEST_CASE("class hierarchy from classes.sv detail fields", "[compiler][listener][phase44]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkFile(SV_EXAMPLES_DIR "/classes.sv");
    REQUIRE(errs.empty());
    auto* err_pkt = findRecord(recs, ParseRecordKind::Class, "ErrPacket");
    REQUIRE(err_pkt != nullptr);
    CHECK(err_pkt->detail == "Packet");
    auto* burst = findRecord(recs, ParseRecordKind::Class, "BurstPacket");
    REQUIRE(burst != nullptr);
    CHECK(burst->detail == "Packet");
}

// ---------------------------------------------------------------------------
// Function return type in detail
// ---------------------------------------------------------------------------

TEST_CASE("function detail contains return type text", "[compiler][listener][phase44]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "module m;\n"
        "  function automatic int add(input int a, b); return a+b; endfunction\n"
        "endmodule\n");
    REQUIRE(errs.empty());
    auto* r = findRecord(recs, ParseRecordKind::Function, "add");
    REQUIRE(r != nullptr);
    CHECK(r->detail == "int");
}

// ---------------------------------------------------------------------------
// Parameters
// ---------------------------------------------------------------------------

TEST_CASE("parameter record emitted for module parameter port", "[compiler][listener][phase44]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "module m #(parameter int WIDTH = 8) (input logic clk);\n"
        "endmodule\n");
    REQUIRE(errs.empty());
    REQUIRE(findRecord(recs, ParseRecordKind::Parameter, "WIDTH") != nullptr);
}

TEST_CASE("localparam record emitted inside module body", "[compiler][listener][phase44]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "module m;\n"
        "  localparam int DEPTH = 16;\n"
        "endmodule\n");
    REQUIRE(errs.empty());
    REQUIRE(findRecord(recs, ParseRecordKind::Parameter, "DEPTH") != nullptr);
}

TEST_CASE("parameter parent is the enclosing module", "[compiler][listener][phase44]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "module param_mod #(parameter int N = 4) ();\n"
        "endmodule\n");
    REQUIRE(errs.empty());
    auto* r = findRecord(recs, ParseRecordKind::Parameter, "N");
    REQUIRE(r != nullptr);
    CHECK(r->parent == "param_mod");
}

TEST_CASE("class-typed localparam records its declared type in detail", "[compiler][listener][phase6.10]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "module m;\n"
        "  localparam MyClass DEFAULT_FOO = null;\n"
        "endmodule\n");
    REQUIRE(errs.empty());
    auto* r = findRecord(recs, ParseRecordKind::Parameter, "DEFAULT_FOO");
    REQUIRE(r != nullptr);
    CHECK(r->detail == "MyClass");
}

TEST_CASE("built-in-typed parameter leaves detail empty", "[compiler][listener][phase6.10]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "module m #(parameter int N = 4) ();\n"
        "endmodule\n");
    REQUIRE(errs.empty());
    auto* r = findRecord(recs, ParseRecordKind::Parameter, "N");
    REQUIRE(r != nullptr);
    CHECK(r->detail.empty());
}

// plan.md §6.21 step 1: a type parameter is a TypeParameter row whose detail
// is its default type (a user type's name, `$string`/`$event`, a built-in's
// text, "" for none), scoped to the class/module it parameterizes.
TEST_CASE("a class's type parameters are recorded with their default types",
          "[compiler][listener][phase6.21]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "package p; class Item #(type X = int); endclass endpackage\n"
        "class C #(type T = int, type U = p::Item #(int), type S = string, type N);\n"
        "  T t;\n"
        "endclass\n");
    REQUIRE(errs.empty());
    auto* t = findRecord(recs, ParseRecordKind::TypeParameter, "T");
    REQUIRE(t != nullptr);
    CHECK(t->detail == "int");
    CHECK(t->scope == "C");
    CHECK(t->line == 2);
    CHECK(t->column == 15);
    auto* u = findRecord(recs, ParseRecordKind::TypeParameter, "U");
    REQUIRE(u != nullptr);
    CHECK(u->detail == "p::Item");
    auto* s = findRecord(recs, ParseRecordKind::TypeParameter, "S");
    REQUIRE(s != nullptr);
    CHECK(s->detail == "$string");
    auto* n = findRecord(recs, ParseRecordKind::TypeParameter, "N");
    REQUIRE(n != nullptr);
    CHECK(n->detail.empty());
    auto* x = findRecord(recs, ParseRecordKind::TypeParameter, "X");
    REQUIRE(x != nullptr);
    CHECK(x->scope == "p::Item");
    CHECK(countKind(recs, ParseRecordKind::TypeParameter) == 5);
    // The parameter is not a variable.
    CHECK(findRecord(recs, ParseRecordKind::Signal, "T") == nullptr);
}

TEST_CASE("parameter type and localparam type declarations are type parameters",
          "[compiler][listener][phase6.21]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "package p;\n"
        "  localparam type word_t = logic [7:0];\n"
        "endpackage\n"
        "module m #(parameter type D = bit) ();\n"
        "  parameter type E = int unsigned;\n"
        "endmodule\n");
    REQUIRE(errs.empty());
    auto* w = findRecord(recs, ParseRecordKind::TypeParameter, "word_t");
    REQUIRE(w != nullptr);
    CHECK(w->scope == "p");
    CHECK(w->detail == "logic [7:0]");
    auto* d = findRecord(recs, ParseRecordKind::TypeParameter, "D");
    REQUIRE(d != nullptr);
    CHECK(d->scope == "m");
    CHECK(d->detail == "bit");
    auto* e = findRecord(recs, ParseRecordKind::TypeParameter, "E");
    REQUIRE(e != nullptr);
    CHECK(e->scope == "m");
    CHECK(e->detail == "int unsigned");
}

TEST_CASE("parameter ports without the parameter keyword are recorded",
          "[compiler][listener][phase6.21]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "module m1 #(W = 8, type T = int) ();\n"
        "endmodule\n"
        "class C #(int DEPTH = 4, MyClass OBJ = null);\n"
        "endclass\n");
    REQUIRE(errs.empty());
    auto* w = findRecord(recs, ParseRecordKind::Parameter, "W");
    REQUIRE(w != nullptr);
    CHECK(w->scope == "m1");
    auto* t = findRecord(recs, ParseRecordKind::TypeParameter, "T");
    REQUIRE(t != nullptr);
    CHECK(t->scope == "m1");
    auto* depth = findRecord(recs, ParseRecordKind::Parameter, "DEPTH");
    REQUIRE(depth != nullptr);
    CHECK(depth->scope == "C");
    CHECK(depth->detail.empty());
    auto* obj = findRecord(recs, ParseRecordKind::Parameter, "OBJ");
    REQUIRE(obj != nullptr);
    CHECK(obj->detail == "MyClass");
    // Each declared exactly once.
    CHECK(countKind(recs, ParseRecordKind::Parameter) == 3);
}

// ---------------------------------------------------------------------------
// Source map line translation
// ---------------------------------------------------------------------------

TEST_CASE("walk without source map leaves file field empty",
          "[compiler][listener][sourcemap]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource("module m; endmodule\n");
    REQUIRE(errs.empty());
    auto* r = findRecord(recs, ParseRecordKind::Module, "m");
    REQUIRE(r != nullptr);
    CHECK(r->file == "");
    CHECK(r->line == 1);
}

TEST_CASE("walk with source map translates record line numbers",
          "[compiler][listener][sourcemap]") {
    // Compiled source has the module on line 3; source map says those lines
    // come from "real.sv" at lines 11, 12, 13.
    std::string src =
        "\n"
        "\n"
        "module translated; endmodule\n";

    std::vector<svfront::SourceLine> smap = {
        {"real.sv", 11},
        {"real.sv", 12},
        {"real.sv", 13},
    };

    auto result = SvTreeWalker::walk(src, smap);
    REQUIRE(result.parseErrors.empty());
    auto* r = findRecord(result.records, ParseRecordKind::Module, "translated");
    REQUIRE(r != nullptr);
    CHECK(r->file == "real.sv");
    CHECK(r->line == 13);
}

TEST_CASE("walk with source map translates error line numbers",
          "[compiler][listener][sourcemap]") {
    std::string src = "module bad { endmodule\n";

    std::vector<svfront::SourceLine> smap = {
        {"original.sv", 42},
    };

    auto result = SvTreeWalker::walk(src, smap);
    REQUIRE(!result.parseErrors.empty());
    CHECK(result.parseErrors[0].line == 42);
    CHECK(result.parseErrors[0].file == "original.sv");
}

TEST_CASE("walk with source map translates endLine on scope-defining records",
          "[compiler][listener][sourcemap]") {
    // Module spans compiled lines 1-3; source map says they are orig lines 10-12
    // in "src.sv".
    std::string src =
        "module scoped;\n"
        "  logic sig;\n"
        "endmodule\n";

    std::vector<svfront::SourceLine> smap = {
        {"src.sv", 10},
        {"src.sv", 11},
        {"src.sv", 12},
    };

    auto result = SvTreeWalker::walk(src, smap);
    REQUIRE(result.parseErrors.empty());
    auto* r = findRecord(result.records, ParseRecordKind::Module, "scoped");
    REQUIRE(r != nullptr);
    CHECK(r->line    == 10);
    CHECK(r->endLine == 12);
    CHECK(r->file    == "src.sv");
}

TEST_CASE("walk with source map translates column via colShifts",
          "[compiler][listener][sourcemap]") {
    // "sig" sits at compiled column 8 in "  logic sig;". A colShift says any
    // compiled column >= 8 on this line should have 5 added back, simulating
    // a mid-line macro invocation that shrank text earlier on the line.
    std::string src = "module m;\n  logic sig;\nendmodule\n";

    std::vector<svfront::SourceLine> smap = {
        {"", 1},
        {"", 2, {{8, 5}}},
        {"", 3},
    };

    auto result = SvTreeWalker::walk(src, smap);
    REQUIRE(result.parseErrors.empty());
    auto* r = findRecord(result.records, ParseRecordKind::Signal, "sig");
    REQUIRE(r != nullptr);
    CHECK(r->column == 13);
}

TEST_CASE("walk with source map leaves column unchanged when no colShifts present",
          "[compiler][listener][sourcemap]") {
    std::string src = "module m;\n  logic sig;\nendmodule\n";

    std::vector<svfront::SourceLine> smap = {
        {"", 1},
        {"", 2},
        {"", 3},
    };

    auto result = SvTreeWalker::walk(src, smap);
    REQUIRE(result.parseErrors.empty());
    auto* r = findRecord(result.records, ParseRecordKind::Signal, "sig");
    REQUIRE(r != nullptr);
    CHECK(r->column == 8);
}

// ---------------------------------------------------------------------------
// Package imports
// ---------------------------------------------------------------------------

TEST_CASE("specific import emits ImportRecord with item name",
          "[compiler][listener][import]") {
    auto result = walkSource("import util_pkg::MyClass;\nmodule m; endmodule\n");
    REQUIRE(result.imports.size() == 1);
    CHECK(result.imports[0].pkgName == "util_pkg");
    CHECK(result.imports[0].item   == "MyClass");
}

TEST_CASE("wildcard import emits ImportRecord with item *",
          "[compiler][listener][import]") {
    auto result = walkSource("import util_pkg::*;\nmodule m; endmodule\n");
    REQUIRE(result.imports.size() == 1);
    CHECK(result.imports[0].pkgName == "util_pkg");
    CHECK(result.imports[0].item   == "*");
}

TEST_CASE("multiple imports in one declaration emit one record each",
          "[compiler][listener][import]") {
    auto result = walkSource("import p1::A, p1::*;\nmodule m; endmodule\n");
    REQUIRE(result.imports.size() == 2);
    CHECK(result.imports[0].pkgName == "p1");
    CHECK(result.imports[0].item   == "A");
    CHECK(result.imports[1].pkgName == "p1");
    CHECK(result.imports[1].item   == "*");
}

TEST_CASE("imports from different packages are each recorded",
          "[compiler][listener][import]") {
    auto result = walkSource(
        "import pkg_a::*;\nimport pkg_b::Foo;\nmodule m; endmodule\n");
    REQUIRE(result.imports.size() == 2);
    auto it = std::find_if(result.imports.begin(), result.imports.end(),
                           [](const ImportRecord& r){ return r.pkgName == "pkg_a"; });
    REQUIRE(it != result.imports.end());
    CHECK(it->item == "*");
    auto it2 = std::find_if(result.imports.begin(), result.imports.end(),
                            [](const ImportRecord& r){ return r.pkgName == "pkg_b"; });
    REQUIRE(it2 != result.imports.end());
    CHECK(it2->item == "Foo");
}

TEST_CASE("an import records the scope it is written in",
          "[compiler][listener][import]") {
    auto result = walkSource(
        "import cu_pkg::*;\n"
        "package p; import p_pkg::*; endpackage\n"
        "module m; import m_pkg::X; function void f(); import f_pkg::*; endfunction endmodule\n"
        "program pr; import pr_pkg::*; endprogram\n");
    REQUIRE(result.imports.size() == 5);
    CHECK(result.imports[0].scope == "");
    CHECK(result.imports[1].scope == "p");
    CHECK(result.imports[2].scope == "m");
    CHECK(result.imports[3].scope == "m::f");
    CHECK(result.imports[4].scope == "pr");
}

TEST_CASE("file with no imports produces empty imports vector",
          "[compiler][listener][import]") {
    auto result = walkSource("module m; endmodule\n");
    CHECK(result.imports.empty());
}

// ---------------------------------------------------------------------------
// Package exports
// ---------------------------------------------------------------------------

TEST_CASE("plain import item is not marked isExport",
          "[compiler][listener][import][export]") {
    auto result = walkSource("import util_pkg::*;\nmodule m; endmodule\n");
    REQUIRE(result.imports.size() == 1);
    CHECK_FALSE(result.imports[0].isExport);
}

TEST_CASE("wildcard export emits ImportRecord marked isExport",
          "[compiler][listener][import][export]") {
    auto result = walkSource("package my_pkg; export util_pkg::*; endpackage\n");
    REQUIRE(result.imports.size() == 1);
    CHECK(result.imports[0].pkgName == "util_pkg");
    CHECK(result.imports[0].item   == "*");
    CHECK(result.imports[0].isExport);
}

TEST_CASE("specific export emits ImportRecord marked isExport",
          "[compiler][listener][import][export]") {
    auto result = walkSource("package my_pkg; export util_pkg::Foo; endpackage\n");
    REQUIRE(result.imports.size() == 1);
    CHECK(result.imports[0].pkgName == "util_pkg");
    CHECK(result.imports[0].item   == "Foo");
    CHECK(result.imports[0].isExport);
}

TEST_CASE("import inside a package that also exports is recorded distinctly",
          "[compiler][listener][import][export]") {
    auto result = walkSource(
        "package my_pkg; import base_pkg::*; export base_pkg::*; endpackage\n");
    REQUIRE(result.imports.size() == 2);
    CHECK(result.imports[0].pkgName == "base_pkg");
    CHECK_FALSE(result.imports[0].isExport);
    CHECK(result.imports[1].pkgName == "base_pkg");
    CHECK(result.imports[1].isExport);
}

TEST_CASE("an import records the columns of its package and its item (plan.md §6.37)",
          "[compiler][listener][import][phase6.37]") {
    auto result = walkSource(
        "module m;\n"
        "  import pa::Item, pb::*;\n"
        "endmodule\n");
    REQUIRE(result.imports.size() == 2);
    CHECK(result.imports[0].line == 2);
    CHECK(result.imports[0].pkgColumn == 9);
    CHECK(result.imports[0].column == 13);
    CHECK(result.imports[1].pkgColumn == 19);
    CHECK(result.imports[1].column == 19); // a wildcard's is its package's
}

TEST_CASE("`export *::*` is recorded as an export of package '*' (plan.md §6.37)",
          "[compiler][listener][import][export][phase6.37]") {
    auto result = walkSource("package my_pkg;\n  export *::*;\nendpackage\n");
    REQUIRE(result.parseErrors.empty());
    REQUIRE(result.imports.size() == 1);
    CHECK(result.imports[0].pkgName == "*");
    CHECK(result.imports[0].item == "*");
    CHECK(result.imports[0].isExport);
    CHECK(result.imports[0].scope == "my_pkg");
    CHECK(result.imports[0].line == 2);
}

TEST_CASE("sequences, properties, lets, checkers and nettypes are recorded (plan.md §6.37)",
          "[compiler][listener][phase6.37]") {
    const auto r = walkSource(
        "package sp;\n"
        "  sequence seq1; 1; endsequence\n"
        "  property prop1; 1; endproperty\n"
        "  let my_let(x) = x + 1;\n"
        "  nettype logic nt_t;\n"
        "  nettype nt_t nt_alias;\n"
        "  checker chk; endchecker\n"
        "  int after;\n"
        "endpackage\n");
    REQUIRE(r.parseErrors.empty());
    const std::pair<ParseRecordKind, const char*> expected[] = {
        {ParseRecordKind::Sequence, "seq1"}, {ParseRecordKind::Property, "prop1"},
        {ParseRecordKind::Let, "my_let"},    {ParseRecordKind::Typedef, "nt_t"},
        {ParseRecordKind::Typedef, "nt_alias"}, {ParseRecordKind::Checker, "chk"},
        {ParseRecordKind::Signal, "after"}};
    int line = 2;
    for (const auto& [kind, name] : expected) {
        INFO(name);
        auto* rec = findRecord(r.records, kind, name);
        REQUIRE(rec != nullptr);
        CHECK(rec->scope == "sp");
        CHECK(rec->line == line++);
    }
    CHECK(findRecord(r.records, ParseRecordKind::Typedef, "nt_t")->detail.empty()); // built in, as for a typedef
    CHECK(findRecord(r.records, ParseRecordKind::Typedef, "nt_alias")->detail == "nt_t");
}

// ---------------------------------------------------------------------------
// Programs
// ---------------------------------------------------------------------------

TEST_CASE("program record emitted for inline source", "[compiler][listener][program]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource("program my_prog; endprogram\n");
    REQUIRE(errs.empty());
    auto* r = findRecord(recs, ParseRecordKind::Program, "my_prog");
    REQUIRE(r != nullptr);
    CHECK(r->line == 1);
}

TEST_CASE("program endLine is backpatched", "[compiler][listener][program]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "program my_prog;\n"
        "  initial begin end\n"
        "endprogram\n");
    REQUIRE(errs.empty());
    auto* r = findRecord(recs, ParseRecordKind::Program, "my_prog");
    REQUIRE(r != nullptr);
    CHECK(r->endLine == 3);
}

// ---------------------------------------------------------------------------
// Module/interface/program instantiations
// ---------------------------------------------------------------------------

TEST_CASE("module instantiation emits InstantiationRecord",
          "[compiler][listener][instantiation]") {
    auto result = walkSource("module top; sub u0(); endmodule\n");
    REQUIRE(result.instantiations.size() == 1);
    CHECK(result.instantiations[0].typeName == "sub");
    CHECK(result.instantiations[0].instName == "u0");
    CHECK(result.instantiations[0].line == 1);
}

TEST_CASE("multiple comma-separated instances emit one record each",
          "[compiler][listener][instantiation]") {
    auto result = walkSource("module top; sub u0(), u1(); endmodule\n");
    REQUIRE(result.instantiations.size() == 2);
    CHECK(result.instantiations[0].typeName == "sub");
    CHECK(result.instantiations[0].instName == "u0");
    CHECK(result.instantiations[1].typeName == "sub");
    CHECK(result.instantiations[1].instName == "u1");
}

TEST_CASE("interface instantiation emits InstantiationRecord",
          "[compiler][listener][instantiation]") {
    auto result = walkSource(
        "interface bus_if; endinterface\n"
        "module top; bus_if u_bus(); endmodule\n");
    auto it = std::find_if(result.instantiations.begin(), result.instantiations.end(),
                           [](const InstantiationRecord& r){ return r.typeName == "bus_if"; });
    REQUIRE(it != result.instantiations.end());
    CHECK(it->instName == "u_bus");
}

TEST_CASE("program instantiation emits InstantiationRecord",
          "[compiler][listener][instantiation]") {
    auto result = walkSource(
        "program my_prog; endprogram\n"
        "module top; my_prog u_prog(); endmodule\n");
    auto it = std::find_if(result.instantiations.begin(), result.instantiations.end(),
                           [](const InstantiationRecord& r){ return r.typeName == "my_prog"; });
    REQUIRE(it != result.instantiations.end());
    CHECK(it->instName == "u_prog");
}

TEST_CASE("file with no instantiations produces empty instantiations vector",
          "[compiler][listener][instantiation]") {
    auto result = walkSource("module m; endmodule\n");
    CHECK(result.instantiations.empty());
}

// ---------------------------------------------------------------------------
// Bare function/task call sites (plan.md §6.23)
// ---------------------------------------------------------------------------

static const CallRecord* findCall(const std::vector<CallRecord>& calls, const std::string& name) {
    for (const auto& c : calls)
        if (c.calleeName == name) return &c;
    return nullptr;
}

TEST_CASE("bare call with two positional arguments emits a CallRecord with two "
          "positional slots", "[compiler][listener][call]") {
    auto result = walkSource(
        "module top;\n"
        "  function int f(int a, int b); f = a + b; endfunction\n"
        "  initial f(1, 2);\n"
        "endmodule\n");
    auto* c = findCall(result.calls, "f");
    REQUIRE(c != nullptr);
    REQUIRE(c->args.size() == 2);
    CHECK(c->args[0].kind == CallArgSlot::Kind::Positional);
    CHECK(c->args[1].kind == CallArgSlot::Kind::Positional);
    CHECK(c->line == 3);
}

TEST_CASE("an elided positional slot is recorded between two supplied ones",
          "[compiler][listener][call]") {
    auto result = walkSource(
        "module top;\n"
        "  function int f(int a, int b = 2, int c = 3); f = a+b+c; endfunction\n"
        "  initial f(1, , 5);\n"
        "endmodule\n");
    auto* c = findCall(result.calls, "f");
    REQUIRE(c != nullptr);
    REQUIRE(c->args.size() == 3);
    CHECK(c->args[0].kind == CallArgSlot::Kind::Positional);
    CHECK(c->args[1].kind == CallArgSlot::Kind::Elided);
    CHECK(c->args[2].kind == CallArgSlot::Kind::Positional);
}

TEST_CASE("a trailing elided slot with nothing after the last comma is recorded",
          "[compiler][listener][call]") {
    auto result = walkSource(
        "module top;\n"
        "  function int f(int a, int b = 2); f = a+b; endfunction\n"
        "  initial f(1, );\n"
        "endmodule\n");
    auto* c = findCall(result.calls, "f");
    REQUIRE(c != nullptr);
    REQUIRE(c->args.size() == 2);
    CHECK(c->args[0].kind == CallArgSlot::Kind::Positional);
    CHECK(c->args[1].kind == CallArgSlot::Kind::Elided);
}

TEST_CASE("named argument connections are recorded with their port names",
          "[compiler][listener][call]") {
    auto result = walkSource(
        "module top;\n"
        "  function int f(int a, int b); f = a + b; endfunction\n"
        "  initial f(.b(2), .a(1));\n"
        "endmodule\n");
    auto* c = findCall(result.calls, "f");
    REQUIRE(c != nullptr);
    REQUIRE(c->args.size() == 2);
    CHECK(c->args[0].kind == CallArgSlot::Kind::Named);
    CHECK(c->args[0].name == "b");
    CHECK(c->args[1].kind == CallArgSlot::Kind::Named);
    CHECK(c->args[1].name == "a");
}

TEST_CASE("a positional prefix followed by a named tail is recorded in order",
          "[compiler][listener][call]") {
    auto result = walkSource(
        "module top;\n"
        "  function int f(int a, int b, int c); f = a+b+c; endfunction\n"
        "  initial f(1, .c(3));\n"
        "endmodule\n");
    auto* c = findCall(result.calls, "f");
    REQUIRE(c != nullptr);
    REQUIRE(c->args.size() == 2);
    CHECK(c->args[0].kind == CallArgSlot::Kind::Positional);
    CHECK(c->args[1].kind == CallArgSlot::Kind::Named);
    CHECK(c->args[1].name == "c");
}

TEST_CASE("a call with empty parens records zero argument slots",
          "[compiler][listener][call]") {
    auto result = walkSource(
        "module top;\n"
        "  task t(); endtask\n"
        "  initial t();\n"
        "endmodule\n");
    auto* c = findCall(result.calls, "t");
    REQUIRE(c != nullptr);
    CHECK(c->args.empty());
}

TEST_CASE("a task call with no parens at all records zero argument slots",
          "[compiler][listener][call]") {
    auto result = walkSource(
        "module top;\n"
        "  task t(int a = 1); endtask\n"
        "  initial t;\n"
        "endmodule\n");
    auto* c = findCall(result.calls, "t");
    REQUIRE(c != nullptr);
    CHECK(c->args.empty());
}

TEST_CASE("a paren-less call statement in a block is recorded, an assignment is not",
          "[compiler][listener][call]") {
    // A block's leading `t;` parses as an implicit-typed declaration of `t`
    // (block_item_declaration comes before the statements), which the walker
    // drops as a misparse -- it is a call statement.
    auto result = walkSource(
        "module top;\n"                                         // 1
        "  task t; endtask\n"                                   // 2
        "  function void f; t; endfunction\n"                   // 3
        "  initial begin\n"                                     // 4
        "    t;\n"                                              // 5
        "  end\n"                                               // 6
        "  initial fork t; join\n"                              // 7
        "  initial begin x = 1; end\n"                          // 8
        "endmodule\n");
    REQUIRE(result.parseErrors.empty());
    std::vector<int> lines;
    for (const auto& c : result.calls) {
        CHECK(c.calleeName == "t");
        CHECK(c.args.empty());
        lines.push_back(c.line);
    }
    std::sort(lines.begin(), lines.end());
    CHECK(lines == std::vector<int>{3, 5, 7});
    CHECK(findRecord(result.records, ParseRecordKind::Signal, "t") == nullptr);
    CHECK(findRecord(result.records, ParseRecordKind::Signal, "x") == nullptr);
}

TEST_CASE("a dotted call is never recorded as a CallRecord",
          "[compiler][listener][call]") {
    auto result = walkSource(
        "module top;\n"
        "  class Foo;\n"
        "    function int bar(int a); bar = a; endfunction\n"
        "  endclass\n"
        "  Foo f_inst;\n"
        "  initial f_inst.bar(1);\n"
        "endmodule\n");
    CHECK(findCall(result.calls, "bar") == nullptr);
}

TEST_CASE("calls in a dotted chain are not recorded, a package-scoped call is",
          "[compiler][listener][call]") {
    // plan.md §6.33 C2: a dotted call parses as a primary name with call
    // parens, not a tf_call; `pkg::f(` and `Class::f(` still are tf_calls.
    auto result = walkSource(
        "module top;\n"
        "  initial begin\n"
        "    a.b(1).c(2);\n"
        "    this_obj.d();\n"
        "    pkg::f(1, 2);\n"
        "  end\n"
        "endmodule\n");
    CHECK(findCall(result.calls, "b") == nullptr);
    CHECK(findCall(result.calls, "c") == nullptr);
    CHECK(findCall(result.calls, "d") == nullptr);
    auto* f = findCall(result.calls, "f");
    REQUIRE(f != nullptr);
    CHECK(f->calleeScope == "pkg");
    CHECK(f->args.size() == 2);
}

TEST_CASE("a half-typed line keeps a method body's scope open to its end keyword",
          "[compiler][listener][scope]") {
    // A body rule ended by a syntax error (`occ` alone before `endfunction`,
    // the usual state while typing) would otherwise end its scope at the
    // header, and completion on that line would see neither the body's
    // locals nor, out of class, its class (plan.md §6.33 C2).
    auto result = walkSource(
        "package p;\n"                                  // 1
        "  class C;\n"                                  // 2
        "    int fld;\n"                                // 3
        "    extern function void run();\n"             // 4
        "    task t();\n"                               // 5
        "      int x;\n"                                // 6
        "      occ\n"                                   // 7
        "    endtask\n"                                 // 8
        "  endclass\n"                                  // 9
        "  function void C::run();\n"                   // 10
        "    occ\n"                                     // 11
        "  endfunction\n"                               // 12
        "  function void after(); endfunction\n"        // 13
        "endpackage\n");                                // 14
    auto* t = findRecord(result.records, ParseRecordKind::Task, "t");
    REQUIRE(t != nullptr);
    CHECK(t->endLine == 8);
    const ParseRecord* body = nullptr;
    for (const auto& r : result.records)
        if (r.kind == ParseRecordKind::Function && r.name == "run" && r.endLine != 0) body = &r;
    REQUIRE(body != nullptr);
    CHECK(body->scope == "p::C");
    CHECK(body->endLine == 12);
    auto* after = findRecord(result.records, ParseRecordKind::Function, "after");
    REQUIRE(after != nullptr);
    CHECK(after->scope == "p");
}

TEST_CASE("the two-stage parse reports exactly the errors and records of an LL parse",
          "[compiler][listener][sll]") {
    // SLL first, then LL from the start after a syntax error (plan.md §6.33
    // C2): the SLL attempt's error is never reported, the lexer's errors
    // only once, and the records are LL's error-recovered ones.
    const std::string src =
        "module m;\n"
        "  int a;\n"
        "  initial begin\n"
        "    a = 1 +;\n"
        "    $display(\"unterminated);\n"
        "  end\n"
        "  function void f(); occ\n"
        "  endfunction\n"
        "endmodule\n";
    const auto two = SvTreeWalker::walk(src);
    const auto ll = SvTreeWalker::walk(src, {}, true, "", svfront::ParsePrediction::LL);
    REQUIRE_FALSE(ll.parseErrors.empty());
    REQUIRE(two.parseErrors.size() == ll.parseErrors.size());
    for (size_t i = 0; i < ll.parseErrors.size(); ++i) {
        CHECK(two.parseErrors[i].line == ll.parseErrors[i].line);
        CHECK(two.parseErrors[i].column == ll.parseErrors[i].column);
        CHECK(two.parseErrors[i].message == ll.parseErrors[i].message);
    }
    REQUIRE(two.records.size() == ll.records.size());
    for (size_t i = 0; i < ll.records.size(); ++i) {
        CHECK(two.records[i].name == ll.records[i].name);
        CHECK(two.records[i].scope == ll.records[i].scope);
        CHECK(two.records[i].endLine == ll.records[i].endLine);
    }
}

TEST_CASE("a file with no calls produces an empty calls vector",
          "[compiler][listener][call]") {
    auto result = walkSource("module m; endmodule\n");
    CHECK(result.calls.empty());
}

// ---------------------------------------------------------------------------
// calleeScope extraction for Class::-qualified calls (plan.md §6.26)
// ---------------------------------------------------------------------------

TEST_CASE("an unqualified bare call records an empty calleeScope",
          "[compiler][listener][call]") {
    auto result = walkSource(
        "module top;\n"
        "  function int f(int a); f = a; endfunction\n"
        "  initial f(1);\n"
        "endmodule\n");
    auto* c = findCall(result.calls, "f");
    REQUIRE(c != nullptr);
    CHECK(c->calleeScope.empty());
}

TEST_CASE("a Class::-qualified call records the class name as calleeScope",
          "[compiler][listener][call]") {
    auto result = walkSource(
        "module top;\n"
        "  class Foo;\n"
        "    static function int bar(int a); bar = a; endfunction\n"
        "  endclass\n"
        "  initial Foo::bar(1);\n"
        "endmodule\n");
    auto* c = findCall(result.calls, "bar");
    REQUIRE(c != nullptr);
    CHECK(c->calleeScope == "Foo");
}

TEST_CASE("a doubly-scoped call (T::type_id::create) records the whole "
          "qualifier", "[compiler][listener][call]") {
    auto result = walkSource(
        "module top;\n"
        "  class type_id;\n"
        "    static function int create(int a); create = a; endfunction\n"
        "  endclass\n"
        "  class T;\n"
        "  endclass\n"
        "  initial T::type_id::create(1);\n"
        "  initial T :: type_id :: create(2);\n"
        "endmodule\n");
    // The whole qualifier, so resolution looks for a type_id declared in T
    // (plan.md §6.30 follow-up, uvm_reg_predictor.svh:141), whitespace
    // around `::` dropped.
    int seen = 0;
    for (const auto& c : result.calls)
        if (c.calleeName == "create") {
            CHECK(c.calleeScope == "T::type_id");
            ++seen;
        }
    CHECK(seen == 2);
}

// ---------------------------------------------------------------------------
// plan.md §6.30 step A: a `pkg::`/`Class::`-qualified type keeps its
// qualifier in `detail`, so resolution can tell pkg_a::Item from
// pkg_b::Item. Parameter value assignments (`#(...)`) are dropped -- only
// the name path matters for resolution.
// ---------------------------------------------------------------------------

TEST_CASE("package-qualified class-typed signal keeps the package in detail",
          "[compiler][listener][phase6.30]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "package pkg_b; class Item; endclass endpackage\n"
        "module m;\n"
        "  pkg_b::Item x;\n"
        "endmodule\n");
    REQUIRE(errs.empty());
    auto* r = findRecord(recs, ParseRecordKind::Signal, "x");
    REQUIRE(r != nullptr);
    CHECK(r->detail == "pkg_b::Item");
}

TEST_CASE("package-qualified queue element keeps the package after the container tag",
          "[compiler][listener][phase6.30]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "package pkg_b; class Item; endclass endpackage\n"
        "module m;\n"
        "  pkg_b::Item q[$];\n"
        "endmodule\n");
    REQUIRE(errs.empty());
    auto* r = findRecord(recs, ParseRecordKind::Signal, "q");
    REQUIRE(r != nullptr);
    CHECK(r->detail == std::string(CONTAINER_QUEUE) + ":pkg_b::Item");
}

TEST_CASE("a nested class type keeps every qualifier; parameters are dropped",
          "[compiler][listener][phase6.30]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "package p;\n"
        "  class Outer #(type T = int); class Inner; endclass endclass\n"
        "endpackage\n"
        "module m;\n"
        "  p::Outer#(int)::Inner n;\n"
        "  p::Outer#(int) o;\n"
        "endmodule\n");
    REQUIRE(errs.empty());
    auto* n = findRecord(recs, ParseRecordKind::Signal, "n");
    REQUIRE(n != nullptr);
    CHECK(n->detail == "p::Outer::Inner");
    auto* o = findRecord(recs, ParseRecordKind::Signal, "o");
    REQUIRE(o != nullptr);
    CHECK(o->detail == "p::Outer");
}

TEST_CASE("a $unit-qualified type keeps the $unit qualifier",
          "[compiler][listener][phase6.30]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "class Top; endclass\n"
        "module m;\n"
        "  $unit::Top t;\n"
        "endmodule\n");
    REQUIRE(errs.empty());
    auto* r = findRecord(recs, ParseRecordKind::Signal, "t");
    REQUIRE(r != nullptr);
    CHECK(r->detail == "$unit::Top");
}

TEST_CASE("a package-qualified extends keeps the package in the class's detail",
          "[compiler][listener][phase6.30]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "package base_p; class Base; endclass endpackage\n"
        "class Child extends base_p::Base; endclass\n");
    REQUIRE(errs.empty());
    auto* r = findRecord(recs, ParseRecordKind::Class, "Child");
    REQUIRE(r != nullptr);
    CHECK(r->detail == "base_p::Base");
}

TEST_CASE("a parameterized extends records only the base class name",
          "[compiler][listener][phase6.30]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "class Base #(type T = int); endclass\n"
        "class Child extends Base #(int); endclass\n");
    REQUIRE(errs.empty());
    auto* r = findRecord(recs, ParseRecordKind::Class, "Child");
    REQUIRE(r != nullptr);
    CHECK(r->detail == "Base");
}

// plan.md §6.30 step A, found building the resolver: data_declaration's
// first alternative accepts an implicit type, so a block's leading
// assignment statement `x = expr;` parses as a declaration of `x` (the LRM
// only allows an implicit-typed declaration with `var`). Those must not be
// recorded -- they'd shadow the real declaration in every scoped lookup.
TEST_CASE("a leading assignment statement in a function body is not recorded as a declaration",
          "[compiler][listener][phase6.30]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "class Base; int level; endclass\n"
        "class Derived extends Base;\n"
        "  int idx;\n"
        "  function void f(); level = 2; idx = level; endfunction\n"
        "endclass\n");
    REQUIRE(errs.empty());
    for (const auto& r : recs) {
        INFO(r.name << " at line " << r.line << " scope " << r.scope);
        CHECK_FALSE(r.scope == "Derived::f");
    }
}

TEST_CASE("implicit-typed declarations that really are declarations are still recorded",
          "[compiler][listener][phase6.30]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "module m;\n"
        "  initial begin\n"
        "    var v1 = 1;\n"
        "  end\n"
        "  function void f();\n"
        "    var [3:0] v2;\n"
        "    int v3;\n"
        "  endfunction\n"
        "endmodule\n");
    REQUIRE(errs.empty());
    CHECK(findRecord(recs, ParseRecordKind::Signal, "v1") != nullptr);
    CHECK(findRecord(recs, ParseRecordKind::Signal, "v2") != nullptr);
    CHECK(findRecord(recs, ParseRecordKind::Signal, "v3") != nullptr);
}

// ---------------------------------------------------------------------------
// plan.md §6.30 step C: typedefs, enum literals, struct/union members and
// genvars are recorded as symbols (previously references/hover/definition
// found nothing for them).
// ---------------------------------------------------------------------------

TEST_CASE("a typedef is recorded as a Typedef, with its aliased type in detail",
          "[compiler][listener][phase6.30][typedef]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "package p;\n"
        "  class Item; endclass\n"
        "  typedef logic [7:0] byte_t;\n"
        "  typedef Item item_alias_t;\n"
        "endpackage\n");
    REQUIRE(errs.empty());
    auto* b = findRecord(recs, ParseRecordKind::Typedef, "byte_t");
    REQUIRE(b != nullptr);
    CHECK(b->scope == "p");
    CHECK(b->line == 3);
    CHECK(b->column == 22);
    auto* a = findRecord(recs, ParseRecordKind::Typedef, "item_alias_t");
    REQUIRE(a != nullptr);
    CHECK(a->detail == "Item");
}

TEST_CASE("a forward typedef is recorded as a Typedef whose detail is its keyword",
          "[compiler][listener][phase6.30][typedef]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "package p;\n"
        "  typedef class Fwd;\n"
        "  typedef interface class IFwd;\n"
        "  typedef enum E;\n"
        "  typedef struct S;\n"
        "  typedef union U;\n"
        "  typedef T;\n"
        "  class Fwd; endclass\n"
        "endpackage\n");
    REQUIRE(errs.empty());
    CHECK(countKind(recs, ParseRecordKind::Typedef) == 6);
    auto* f = findRecord(recs, ParseRecordKind::Typedef, "Fwd");
    REQUIRE(f != nullptr);
    CHECK(f->detail == "class");
    CHECK(f->scope == "p");
    CHECK(f->line == 2);
    CHECK(f->column == 16);
    CHECK(findRecord(recs, ParseRecordKind::Typedef, "IFwd")->detail == "interface class");
    CHECK(findRecord(recs, ParseRecordKind::Typedef, "E")->detail == "enum");
    CHECK(findRecord(recs, ParseRecordKind::Typedef, "S")->detail == "struct");
    CHECK(findRecord(recs, ParseRecordKind::Typedef, "U")->detail == "union");
    // A bare `typedef T;` names no kind: its detail is the keyword `type`.
    CHECK(findRecord(recs, ParseRecordKind::Typedef, "T")->detail == "type");
    CHECK(isForwardTypedefDetail(f->detail));
    CHECK(!isForwardTypedefDetail("Item"));
    CHECK(!isForwardTypedefDetail(""));
    // The real class is still recorded next to it.
    CHECK(findRecord(recs, ParseRecordKind::Class, "Fwd") != nullptr);
}

TEST_CASE("enum literals are recorded in the enum's own scope",
          "[compiler][listener][phase6.30][enum]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "module m;\n"
        "  enum {IDLE, BUSY = 3} st;\n"
        "  typedef enum logic [1:0] {RED, GREEN} color_t;\n"
        "endmodule\n");
    REQUIRE(errs.empty());
    CHECK(countKind(recs, ParseRecordKind::EnumLiteral) == 4);
    auto* idle = findRecord(recs, ParseRecordKind::EnumLiteral, "IDLE");
    REQUIRE(idle != nullptr);
    CHECK(idle->scope == "m");
    CHECK(idle->line == 2);
    CHECK(idle->column == 8);
    auto* green = findRecord(recs, ParseRecordKind::EnumLiteral, "GREEN");
    REQUIRE(green != nullptr);
    CHECK(green->scope == "m");
    CHECK(green->detail == "color_t");
    // The enum-typed variable and the typedef are still recorded.
    CHECK(findRecord(recs, ParseRecordKind::Signal, "st") != nullptr);
    CHECK(findRecord(recs, ParseRecordKind::Typedef, "color_t") != nullptr);
}

TEST_CASE("struct/union members are scoped under their variable or typedef",
          "[compiler][listener][phase6.30][struct]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "module m;\n"
        "  struct packed { logic [3:0] hi; logic [3:0] lo; } s;\n"
        "  typedef struct { int a; struct { int deep; } inner; } pair_t;\n"
        "  typedef union packed { logic [7:0] u8; logic [7:0] raw; } word_t;\n"
        "endmodule\n");
    REQUIRE(errs.empty());
    auto* hi = findRecord(recs, ParseRecordKind::Member, "hi");
    REQUIRE(hi != nullptr);
    CHECK(hi->scope == "m::s");
    CHECK(hi->line == 2);
    CHECK(hi->column == 30);
    auto* a = findRecord(recs, ParseRecordKind::Member, "a");
    REQUIRE(a != nullptr);
    CHECK(a->scope == "m::pair_t");
    auto* inner = findRecord(recs, ParseRecordKind::Member, "inner");
    REQUIRE(inner != nullptr);
    CHECK(inner->scope == "m::pair_t");
    auto* deep = findRecord(recs, ParseRecordKind::Member, "deep");
    REQUIRE(deep != nullptr);
    CHECK(deep->scope == "m::pair_t::inner");
    auto* u8 = findRecord(recs, ParseRecordKind::Member, "u8");
    REQUIRE(u8 != nullptr);
    CHECK(u8->scope == "m::word_t");
    // Members are not Signals of the module.
    CHECK(findRecord(recs, ParseRecordKind::Signal, "hi") == nullptr);
    CHECK(findRecord(recs, ParseRecordKind::Signal, "s") != nullptr);
}

TEST_CASE("genvars are recorded from genvar declarations and inline loop genvars",
          "[compiler][listener][phase6.30][genvar]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "module m;\n"
        "  logic [3:0] v;\n"
        "  genvar g, h;\n"
        "  for (g = 0; g < 4; g++) begin : blk\n"
        "    assign v[g] = 1'b0;\n"
        "  end\n"
        "  for (genvar k = 0; k < 2; k++) begin : blk2 end\n"
        "endmodule\n");
    REQUIRE(errs.empty());
    CHECK(countKind(recs, ParseRecordKind::Genvar) == 3);
    auto* g = findRecord(recs, ParseRecordKind::Genvar, "g");
    REQUIRE(g != nullptr);
    CHECK(g->scope == "m");
    CHECK(g->line == 3);
    CHECK(g->column == 9);
    auto* k = findRecord(recs, ParseRecordKind::Genvar, "k");
    REQUIRE(k != nullptr);
    CHECK(k->line == 7);
    CHECK(k->column == 14);
}

// ---------------------------------------------------------------------------
// plan.md §6.30 step D: an out-of-class method body (`function void
// C::m(); ... endfunction`) is recorded under its class, and its locals and
// arguments nest under `<class scope>::m`, so the class's members are
// visible inside it.
// ---------------------------------------------------------------------------

TEST_CASE("an out-of-class function body is scoped under its class, with its locals and "
          "arguments nested under it",
          "[compiler][listener][phase6.30][outofclass]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "package p;\n"
        "  class C;\n"
        "    extern function void m(int a);\n"
        "  endclass\n"
        "  function void C::m(int a);\n"
        "    int t;\n"
        "  endfunction\n"
        "  int after;\n"
        "endpackage\n");
    REQUIRE(errs.empty());
    std::vector<const ParseRecord*> fns;
    for (const auto& r : recs)
        if (r.kind == ParseRecordKind::Function && r.name == "m") fns.push_back(&r);
    REQUIRE(fns.size() == 2); // the prototype and the body
    const ParseRecord* body = fns[0]->line == 5 ? fns[0] : fns[1];
    CHECK(body->line == 5);
    CHECK(body->scope == "p::C");
    CHECK(body->parent == "C");
    CHECK(body->endLine == 7);
    for (const auto& r : recs) {
        if (r.kind == ParseRecordKind::Signal && r.name == "t") CHECK(r.scope == "p::C::m");
        if (r.kind == ParseRecordKind::Port && r.name == "a" && r.line == 5)
            CHECK(r.scope == "p::C::m");
    }
    // The scope stack is restored after the body.
    auto* after = findRecord(recs, ParseRecordKind::Signal, "after");
    REQUIRE(after != nullptr);
    CHECK(after->scope == "p");
}

TEST_CASE("out-of-class task bodies, nested-class qualifiers and top-level classes",
          "[compiler][listener][phase6.30][outofclass]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "package p;\n"
        "  class Outer;\n"
        "    class Inner; extern task run(); endclass\n"
        "  endclass\n"
        "  task Outer::Inner::run();\n"
        "    int local_r;\n"
        "  endtask\n"
        "endpackage\n"
        "class Top; extern function int get(); endclass\n"
        "function int Top::get();\n"
        "  int local_g;\n"
        "  return 0;\n"
        "endfunction\n");
    REQUIRE(errs.empty());
    for (const auto& r : recs) {
        if (r.kind == ParseRecordKind::Task && r.name == "run" && r.line == 5)
            CHECK(r.scope == "p::Outer::Inner");
        if (r.kind == ParseRecordKind::Function && r.name == "get" && r.line == 10)
            CHECK(r.scope == "Top");
    }
    auto* lr = findRecord(recs, ParseRecordKind::Signal, "local_r");
    REQUIRE(lr != nullptr);
    CHECK(lr->scope == "p::Outer::Inner::run");
    auto* lg = findRecord(recs, ParseRecordKind::Signal, "local_g");
    REQUIRE(lg != nullptr);
    CHECK(lg->scope == "Top::get");
}

// ---------------------------------------------------------------------------
// §6.30 follow-up: class constructors. `function new(...)` in a class, its
// `extern` prototype and an out-of-class `function C::new(...)` body are
// recorded as Function `new` in the class's scope; the constructor's
// arguments and locals nest under `<class scope>::new` instead of leaking
// into the enclosing package.
// ---------------------------------------------------------------------------

TEST_CASE("an in-class constructor is recorded, with its arguments and locals under it",
          "[compiler][listener][phase6.30][ctor]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "package p;\n"
        "  class C;\n"
        "    function new(string name, int n = 1);\n"
        "      int t;\n"
        "      super.new();\n"
        "    endfunction\n"
        "    int after_ctor;\n"
        "  endclass\n"
        "endpackage\n");
    REQUIRE(errs.empty());
    auto* ctor = findRecord(recs, ParseRecordKind::Function, "new");
    REQUIRE(ctor != nullptr);
    CHECK(ctor->scope == "p::C");
    CHECK(ctor->parent == "C");
    CHECK(ctor->line == 3);
    CHECK(ctor->column == 13);
    CHECK(ctor->endLine == 6);
    auto* name = findRecord(recs, ParseRecordKind::Port, "name");
    auto* n    = findRecord(recs, ParseRecordKind::Port, "n");
    auto* t    = findRecord(recs, ParseRecordKind::Signal, "t");
    REQUIRE(name != nullptr);
    REQUIRE(n != nullptr);
    REQUIRE(t != nullptr);
    CHECK(name->scope == "p::C::new");
    CHECK(name->detail == "string");
    CHECK(n->scope == "p::C::new");
    CHECK(t->scope == "p::C::new");
    auto* after = findRecord(recs, ParseRecordKind::Signal, "after_ctor");
    REQUIRE(after != nullptr);
    CHECK(after->scope == "p::C");
}

TEST_CASE("an extern constructor prototype and its out-of-class body share the class scope",
          "[compiler][listener][phase6.30][ctor]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "package p;\n"
        "  class C;\n"
        "    extern function new(string name);\n"
        "    int member;\n"
        "  endclass\n"
        "  function C::new(string name);\n"
        "    string error_str;\n"
        "  endfunction\n"
        "  int after_body;\n"
        "endpackage\n");
    REQUIRE(errs.empty());
    std::vector<const ParseRecord*> ctors;
    for (const auto& r : recs)
        if (r.kind == ParseRecordKind::Function && r.name == "new") ctors.push_back(&r);
    REQUIRE(ctors.size() == 2);
    for (auto* c : ctors) CHECK(c->scope == "p::C");
    const ParseRecord* body = ctors[0]->line == 6 ? ctors[0] : ctors[1];
    CHECK(body->line == 6);
    CHECK(body->column == 14);
    CHECK(body->endLine == 8);
    for (const auto& r : recs)
        if (r.kind == ParseRecordKind::Port && r.name == "name") CHECK(r.scope == "p::C::new");
    auto* es = findRecord(recs, ParseRecordKind::Signal, "error_str");
    REQUIRE(es != nullptr);
    CHECK(es->scope == "p::C::new");
    auto* member = findRecord(recs, ParseRecordKind::Signal, "member");
    REQUIRE(member != nullptr);
    CHECK(member->scope == "p::C");
    auto* after = findRecord(recs, ParseRecordKind::Signal, "after_body");
    REQUIRE(after != nullptr);
    CHECK(after->scope == "p");
}

TEST_CASE("a constructor with no argument list is recorded",
          "[compiler][listener][phase6.30][ctor]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "class C;\n"
        "  function new;\n"
        "  endfunction\n"
        "endclass\n");
    REQUIRE(errs.empty());
    auto* ctor = findRecord(recs, ParseRecordKind::Function, "new");
    REQUIRE(ctor != nullptr);
    CHECK(ctor->scope == "C");
    CHECK(ctor->endLine == 3);
}

// ---------------------------------------------------------------------------
// A declaration initialized with a constructor or a dynamic-array `new[]`
// takes variable_decl_assignment's class_new / dynamic_array_new
// alternatives (`new(...)` is not an expression), whose identifier sits
// under class_variable_identifier / dynamic_array_variable_identifier.
// ---------------------------------------------------------------------------

TEST_CASE("a class variable initialized with new is recorded with its type",
          "[compiler][listener][ctor]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "package p; class A; endclass endpackage\n"
        "class B;\n"
        "  function void f();\n"
        "    p::A x = new(1);\n"
        "    p::A y = new, z;\n"
        "  endfunction\n"
        "endclass\n"
        "module m;\n"
        "  p::A w = new;\n"
        "endmodule\n");
    REQUIRE(errs.empty());
    auto* x = findRecord(recs, ParseRecordKind::Signal, "x");
    auto* y = findRecord(recs, ParseRecordKind::Signal, "y");
    auto* z = findRecord(recs, ParseRecordKind::Signal, "z");
    auto* w = findRecord(recs, ParseRecordKind::Signal, "w");
    REQUIRE(x != nullptr);
    REQUIRE(y != nullptr);
    REQUIRE(z != nullptr);
    REQUIRE(w != nullptr);
    CHECK(x->detail == "p::A");
    CHECK(x->scope == "B::f");
    CHECK(x->line == 4);
    CHECK(x->column == 9);
    CHECK(z->detail == "p::A");
    CHECK(w->scope == "m");
}

TEST_CASE("a dynamic array initialized with new[] is recorded and tagged",
          "[compiler][listener][ctor]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "class A; endclass\n"
        "module m;\n"
        "  int arr[] = new[4];\n"
        "  A objs[][$] = new[2];\n"
        "endmodule\n");
    REQUIRE(errs.empty());
    auto* arr  = findRecord(recs, ParseRecordKind::Signal, "arr");
    auto* objs = findRecord(recs, ParseRecordKind::Signal, "objs");
    REQUIRE(arr != nullptr);
    REQUIRE(objs != nullptr);
    CHECK(arr->detail == "$dynamic_array");
    CHECK(objs->detail == "$dynamic_array:$queue:A");
}

// ---------------------------------------------------------------------------
// Class member access (`local` / `protected`): recorded on the member's own
// row only -- a method's arguments and locals, and plain members, get "".
// ---------------------------------------------------------------------------

TEST_CASE("a class member's local/protected qualifier is recorded as its access",
          "[compiler][listener][access]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "class acc_C;\n"
        "  local int acc_a, acc_b;\n"
        "  protected static int acc_p;\n"
        "  static local int acc_sl;\n"
        "  rand local int acc_r;\n"
        "  int acc_plain;\n"
        "  local const int acc_k = 1;\n"
        "  const local int acc_ck = 2;\n"
        "  const static string acc_cs = \"s\";\n"
        "  const local acc_C acc_ch = new();\n"
        "  local function void acc_f(int acc_arg);\n"
        "    int acc_tmp;\n"
        "  endfunction\n"
        "  protected virtual task acc_t(); endtask\n"
        "  extern local function void acc_ext();\n"
        "  pure virtual protected function void acc_pv();\n"
        "  function void acc_pub(); endfunction\n"
        "endclass\n"
        "function void acc_C::acc_ext(); endfunction\n");
    REQUIRE(errs.empty());
    auto access = [&](ParseRecordKind kind, const char* name) {
        auto* r = findRecord(recs, kind, name);
        REQUIRE(r != nullptr);
        return r->access;
    };
    CHECK(access(ParseRecordKind::Signal, "acc_a") == "local");
    CHECK(access(ParseRecordKind::Signal, "acc_b") == "local");
    CHECK(access(ParseRecordKind::Signal, "acc_p") == "protected");
    CHECK(access(ParseRecordKind::Signal, "acc_sl") == "local");
    CHECK(access(ParseRecordKind::Signal, "acc_r") == "local");
    CHECK(access(ParseRecordKind::Signal, "acc_plain").empty());
    CHECK(access(ParseRecordKind::Signal, "acc_k") == "local");
    CHECK(access(ParseRecordKind::Signal, "acc_ck") == "local");
    CHECK(access(ParseRecordKind::Signal, "acc_cs").empty());
    CHECK(access(ParseRecordKind::Signal, "acc_ch") == "local");
    CHECK(findRecord(recs, ParseRecordKind::Signal, "acc_ch")->detail == "acc_C");
    CHECK(access(ParseRecordKind::Function, "acc_f") == "local");
    CHECK(access(ParseRecordKind::Port, "acc_arg").empty());
    CHECK(access(ParseRecordKind::Signal, "acc_tmp").empty());
    CHECK(access(ParseRecordKind::Task, "acc_t") == "protected");
    CHECK(access(ParseRecordKind::Function, "acc_pv") == "protected");
    CHECK(access(ParseRecordKind::Function, "acc_pub").empty());
    // The extern prototype carries it; the out-of-class body has no qualifier.
    int ext = 0;
    for (const auto& r : recs)
        if (r.kind == ParseRecordKind::Function && r.name == "acc_ext") {
            ++ext;
            CHECK(r.access == (r.line == 15 ? "local" : ""));
        }
    CHECK(ext == 2);
}

TEST_CASE("a class member's static qualifier is recorded (plan.md §6.44 S2)",
          "[compiler][listener][static]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "class st_C;\n"
        "  static int st_a, st_b;\n"
        "  protected static int st_p;\n"
        "  local static int st_l;\n"
        "  const static int st_cs = 1;\n"
        "  static const int st_sc = 2;\n"
        "  rand int st_inst;\n"
        "  static function int st_f(int st_arg);\n"
        "    static int st_local;\n"
        "    return st_arg;\n"
        "  endfunction\n"
        "  function static int st_life(); return 0; endfunction\n"
        "  static task st_t(); endtask\n"
        "  extern static function void st_ext();\n"
        "  function void st_pub(); endfunction\n"
        "endclass\n"
        "function void st_C::st_ext(); endfunction\n"
        "module st_m;\n"
        "  function static int st_mf(); return 0; endfunction\n"
        "  initial begin static int st_mv = 0; end\n"
        "endmodule\n");
    REQUIRE(errs.empty());
    auto isStatic = [&](ParseRecordKind kind, const char* name) {
        auto* r = findRecord(recs, kind, name);
        REQUIRE(r != nullptr);
        return r->isStatic;
    };
    CHECK(isStatic(ParseRecordKind::Signal, "st_a"));
    CHECK(isStatic(ParseRecordKind::Signal, "st_b"));
    CHECK(isStatic(ParseRecordKind::Signal, "st_p"));
    CHECK(isStatic(ParseRecordKind::Signal, "st_l"));
    CHECK(isStatic(ParseRecordKind::Signal, "st_cs"));
    CHECK(isStatic(ParseRecordKind::Signal, "st_sc"));
    CHECK_FALSE(isStatic(ParseRecordKind::Signal, "st_inst"));
    CHECK(isStatic(ParseRecordKind::Function, "st_f"));
    CHECK_FALSE(isStatic(ParseRecordKind::Port, "st_arg"));
    CHECK_FALSE(isStatic(ParseRecordKind::Signal, "st_local")); // a method's local
    CHECK_FALSE(isStatic(ParseRecordKind::Function, "st_life")); // a lifetime, not class-static
    CHECK(isStatic(ParseRecordKind::Task, "st_t"));
    CHECK_FALSE(isStatic(ParseRecordKind::Function, "st_pub"));
    // Outside a class, `static` is only ever a lifetime.
    CHECK_FALSE(isStatic(ParseRecordKind::Function, "st_mf"));
    CHECK_FALSE(isStatic(ParseRecordKind::Signal, "st_mv"));
    // The extern prototype carries it; the out-of-class body doesn't.
    int ext = 0;
    for (const auto& r : recs)
        if (r.kind == ParseRecordKind::Function && r.name == "st_ext") {
            ++ext;
            CHECK(r.isStatic == (r.line == 14));
        }
    CHECK(ext == 2);
}

TEST_CASE("class formals and #(...) actuals are recorded (plan.md §6.44 S6)",
          "[compiler][listener][specialization]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "class sp_reg #(type T = int, string N = \"x\", int W = 8, type U = T);\n"
        "endclass\n"
        "class sp_plain; endclass\n"
        "class sp_item; endclass\n"
        "class sp_sub extends sp_reg #(sp_item, \"sp_item\");\n"
        "  typedef sp_reg #( sp_item ,\n  \"sp_item\" ) type_id;\n"
        "  sp_reg #(.T(int unsigned), .W(4)) a, b;\n"
        "  sp_plain p;\n"
        "endclass\n");
    REQUIRE(errs.empty());
    auto rec = [&](ParseRecordKind kind, const char* name) {
        auto* r = findRecord(recs, kind, name);
        REQUIRE(r != nullptr);
        return *r;
    };
    CHECK(rec(ParseRecordKind::Class, "sp_reg").typeParams == "T\x1FN\x1FW\x1FU");
    CHECK(rec(ParseRecordKind::Class, "sp_plain").typeParams.empty());
    CHECK(rec(ParseRecordKind::Class, "sp_sub").typeArgs == "sp_item\x1F\"sp_item\"");
    CHECK(rec(ParseRecordKind::Class, "sp_sub").detail == "sp_reg");
    // Whitespace collapsed, line breaks too.
    CHECK(rec(ParseRecordKind::Typedef, "type_id").typeArgs == "sp_item\x1F\"sp_item\"");
    CHECK(rec(ParseRecordKind::Typedef, "type_id").detail == "sp_reg");
    CHECK(rec(ParseRecordKind::Signal, "a").typeArgs == ".T(int unsigned)\x1F.W(4)");
    CHECK(rec(ParseRecordKind::Signal, "b").typeArgs == ".T(int unsigned)\x1F.W(4)");
    CHECK(rec(ParseRecordKind::Signal, "p").typeArgs.empty());
}

TEST_CASE("implements lists are recorded (plan.md §6.52 S3)",
          "[compiler][listener][implementation]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "package im_p; interface class im_ic3; endclass endpackage\n"
        "interface class im_ic1; endclass\n"
        "interface class im_ic2 #(type T = int); endclass\n"
        "interface class im_ic4 extends im_ic1, im_ic2 #(int), im_p::im_ic3; endclass\n"
        "class im_base; endclass\n"
        "class im_c extends im_base implements im_ic1, im_ic2 #(byte), im_p::im_ic3;\n"
        "endclass\n"
        "class im_plain; endclass\n");
    REQUIRE(errs.empty());
    auto rec = [&](const char* name) {
        auto* r = findRecord(recs, ParseRecordKind::Class, name);
        REQUIRE(r != nullptr);
        return *r;
    };
    CHECK(rec("im_c").detail == "im_base");
    CHECK(rec("im_c").implements == "im_ic1\x1Fim_ic2\x1Fim_p::im_ic3");
    CHECK(rec("im_ic4").detail == "im_ic1");
    CHECK(rec("im_ic4").implements == "im_ic2\x1Fim_p::im_ic3");
    CHECK(rec("im_plain").implements.empty());
    CHECK(rec("im_ic1").implements.empty());
}

TEST_CASE("a type parameter default's and a module variable's #(...) actuals are recorded "
          "(plan.md §6.45 S1)",
          "[compiler][listener][specialization]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "class dp_fifo #(type T = int); endclass\n"
        "class dp_h #(type T = int, type U = T, type W = dp_fifo #(T)); endclass\n"
        "module dp_m;\n"
        "  dp_fifo #(int) a, b;\n"
        "  dp_h #(int, dp_fifo #(int)) c;\n"
        "  dp_fifo d;\n"
        "endmodule\n");
    REQUIRE(errs.empty());
    auto rec = [&](ParseRecordKind kind, const char* name) {
        auto* r = findRecord(recs, kind, name);
        REQUIRE(r != nullptr);
        return *r;
    };
    CHECK(rec(ParseRecordKind::TypeParameter, "W").detail == "dp_fifo");
    CHECK(rec(ParseRecordKind::TypeParameter, "W").typeArgs == "T");
    CHECK(rec(ParseRecordKind::TypeParameter, "U").detail == "T");
    CHECK(rec(ParseRecordKind::TypeParameter, "U").typeArgs.empty());
    // One actual at module level reads as a nettype's delay; it is the actual.
    CHECK(rec(ParseRecordKind::Signal, "a").typeArgs == "int");
    CHECK(rec(ParseRecordKind::Signal, "b").typeArgs == "int");
    CHECK(rec(ParseRecordKind::Signal, "c").typeArgs == "int\x1F" "dp_fifo #(int)");
    CHECK(rec(ParseRecordKind::Signal, "d").typeArgs.empty());
}

TEST_CASE("a function/task argument's #(...) actuals are recorded (plan.md §6.45 S4)",
          "[compiler][listener][specialization]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "class pa_fifo #(type T = int); endclass\n"
        "class pa_item; endclass\n"
        "class pa_c;\n"
        "  function void f(pa_fifo #(pa_item) q, ref pa_fifo #(.T(pa_item)) r,\n"
        "                  input pa_fifo #(int) s1, s2, pa_fifo u, int n);\n"
        "  endfunction\n"
        "  extern task t(output pa_fifo #(pa_item) o);\n"
        "endclass\n");
    REQUIRE(errs.empty());
    auto args = [&](const char* name) {
        auto* r = findRecord(recs, ParseRecordKind::Port, name);
        REQUIRE(r != nullptr);
        return r->typeArgs;
    };
    CHECK(args("q") == "pa_item");
    CHECK(args("r") == ".T(pa_item)");
    CHECK(args("s1") == "int");
    CHECK(args("s2") == "int"); // the type, and its actuals, carry over
    CHECK(args("u").empty());
    CHECK(args("n").empty());
    CHECK(args("o") == "pa_item"); // a prototype's argument too
}

// ---------------------------------------------------------------------------
// Block scopes (plan.md §6.30, "block scopes"): a begin/end or fork/join
// block that declares something, a named block, a generate block, and a
// for/foreach loop's own variables each get a Block scope. An unnamed
// block's scope segment is "@<line>.<col>" of its `begin`/`fork`/`for`.
// ---------------------------------------------------------------------------

static const ParseRecord* findScoped(const std::vector<ParseRecord>& recs, ParseRecordKind kind,
                                     const std::string& name, const std::string& scope) {
    for (const auto& r : recs)
        if (r.kind == kind && r.name == name && r.scope == scope) return &r;
    return nullptr;
}

TEST_CASE("sibling unnamed blocks each scope their own declarations",
          "[compiler][listener][block]") {
    auto result = walkSource(
        "module m;\n"
        "  initial begin\n"
        "    int x;\n"
        "  end\n"
        "  initial begin\n"
        "    int x;\n"
        "  end\n"
        "endmodule\n");
    const auto* b1 = findScoped(result.records, ParseRecordKind::Block, "@2.10", "m");
    const auto* b2 = findScoped(result.records, ParseRecordKind::Block, "@5.10", "m");
    REQUIRE(b1);
    REQUIRE(b2);
    CHECK(b1->line == 2);
    CHECK(b1->endLine == 4);
    CHECK(b2->endLine == 7);
    CHECK(findScoped(result.records, ParseRecordKind::Signal, "x", "m::@2.10"));
    CHECK(findScoped(result.records, ParseRecordKind::Signal, "x", "m::@5.10"));
    CHECK_FALSE(findScoped(result.records, ParseRecordKind::Signal, "x", "m"));
}

TEST_CASE("a block that declares nothing is not a scope", "[compiler][listener][block]") {
    auto result = walkSource(
        "module m;\n"
        "  int y;\n"
        "  initial begin\n"
        "    y = 1;\n"
        "    fork\n"
        "      y = 2;\n"
        "    join\n"
        "  end\n"
        "endmodule\n");
    CHECK(countKind(result.records, ParseRecordKind::Block) == 0);
}

TEST_CASE("a named block is a scope under its label", "[compiler][listener][block]") {
    auto result = walkSource(
        "module m;\n"
        "  task t();\n"
        "    begin : blk\n"
        "      int z;\n"
        "    end : blk\n"
        "    fork : par\n"
        "    join\n"
        "  endtask\n"
        "endmodule\n");
    const auto* blk = findScoped(result.records, ParseRecordKind::Block, "blk", "m::t");
    REQUIRE(blk);
    CHECK(blk->line == 3);
    CHECK(blk->column == 12);
    CHECK(blk->endLine == 5);
    CHECK(findScoped(result.records, ParseRecordKind::Signal, "z", "m::t::blk"));
    CHECK(findScoped(result.records, ParseRecordKind::Block, "par", "m::t"));
}

TEST_CASE("nested blocks nest their scopes", "[compiler][listener][block]") {
    auto result = walkSource(
        "module m;\n"
        "  function void f();\n"
        "    begin : outer\n"
        "      int a;\n"
        "      begin\n"
        "        int b;\n"
        "      end\n"
        "    end\n"
        "  endfunction\n"
        "endmodule\n");
    CHECK(findScoped(result.records, ParseRecordKind::Signal, "a", "m::f::outer"));
    CHECK(findScoped(result.records, ParseRecordKind::Block, "@5.6", "m::f::outer"));
    CHECK(findScoped(result.records, ParseRecordKind::Signal, "b", "m::f::outer::@5.6"));
}

TEST_CASE("a for loop's variables are scoped to the loop", "[compiler][listener][block]") {
    auto result = walkSource(
        "module m;\n"
        "  function void f();\n"
        "    for (int i = 0, j = 1; i < 4; i++) begin\n"
        "      int k;\n"
        "    end\n"
        "    for (int i = 0; i < 2; i++) ;\n"
        "  endfunction\n"
        "endmodule\n");
    const auto* loop = findScoped(result.records, ParseRecordKind::Block, "@3.4", "m::f");
    REQUIRE(loop);
    CHECK(loop->endLine == 5);
    const auto* i = findScoped(result.records, ParseRecordKind::Signal, "i", "m::f::@3.4");
    REQUIRE(i);
    CHECK(i->column == 13);
    CHECK(findScoped(result.records, ParseRecordKind::Signal, "j", "m::f::@3.4"));
    CHECK(findScoped(result.records, ParseRecordKind::Signal, "k", "m::f::@3.4::@3.39"));
    CHECK(findScoped(result.records, ParseRecordKind::Signal, "i", "m::f::@6.4"));
    CHECK_FALSE(findScoped(result.records, ParseRecordKind::Signal, "i", "m::f"));
}

TEST_CASE("a for loop that assigns existing variables is not a scope",
          "[compiler][listener][block]") {
    auto result = walkSource(
        "module m;\n"
        "  int i;\n"
        "  initial for (i = 0; i < 4; i++) ;\n"
        "endmodule\n");
    CHECK(countKind(result.records, ParseRecordKind::Block) == 0);
}

TEST_CASE("a foreach loop's index variables are scoped to the loop",
          "[compiler][listener][block]") {
    auto result = walkSource(
        "module m;\n"
        "  int arr[4][2];\n"
        "  initial foreach (arr[i, j]) arr[i][j] = 0;\n"
        "  initial foreach (arr[, j]) ;\n"
        "endmodule\n");
    const auto* loop = findScoped(result.records, ParseRecordKind::Block, "@3.10", "m");
    REQUIRE(loop);
    const auto* i = findScoped(result.records, ParseRecordKind::Signal, "i", "m::@3.10");
    REQUIRE(i);
    CHECK(i->column == 23);
    CHECK(findScoped(result.records, ParseRecordKind::Signal, "j", "m::@3.10"));
    CHECK(findScoped(result.records, ParseRecordKind::Signal, "j", "m::@4.10"));
}

TEST_CASE("a generate block is a scope, named or not", "[compiler][listener][block]") {
    auto result = walkSource(
        "module m #(parameter P = 1);\n"
        "  if (P) begin : g_on\n"
        "    logic s;\n"
        "  end else begin\n"
        "    logic s;\n"
        "  end\n"
        "  for (genvar k = 0; k < 2; k++) begin : g_loop\n"
        "    wire w;\n"
        "  end\n"
        "endmodule\n");
    CHECK(findScoped(result.records, ParseRecordKind::Signal, "s", "m::g_on"));
    CHECK(findScoped(result.records, ParseRecordKind::Block, "@4.11", "m"));
    CHECK(findScoped(result.records, ParseRecordKind::Signal, "s", "m::@4.11"));
    CHECK(findScoped(result.records, ParseRecordKind::Signal, "w", "m::g_loop"));
    // The inline genvar stays in the module, as before.
    CHECK(findScoped(result.records, ParseRecordKind::Genvar, "k", "m"));
}

TEST_CASE("a block's leading assignment doesn't make it a scope",
          "[compiler][listener][block]") {
    auto result = walkSource(
        "module m;\n"
        "  int x;\n"
        "  initial begin\n"
        "    x = 1;\n"
        "  end\n"
        "endmodule\n");
    CHECK(countKind(result.records, ParseRecordKind::Block) == 0);
}

TEST_CASE("a scope records the column just past its last token",
          "[compiler][listener][scope-col]") {
    // 0         1         2         3         4         5         6
    // 0123456789012345678901234567890123456789012345678901234567890123
    // module m; function void f(); endfunction initial begin int x; end endmodule
    auto result = walkSource(
        "module m; function void f(); endfunction initial begin int x; end endmodule\n");
    const auto* m = findRecord(result.records, ParseRecordKind::Module, "m");
    const auto* f = findRecord(result.records, ParseRecordKind::Function, "f");
    const auto* b = findRecord(result.records, ParseRecordKind::Block);
    REQUIRE(m);
    REQUIRE(f);
    REQUIRE(b);
    CHECK(f->endLine == 1);
    CHECK(f->endCol == 40);
    CHECK(b->column == 49);
    CHECK(b->endCol == 65);
    CHECK(m->endCol == 75);
}

// ---------------------------------------------------------------------------
// plan.md §6.30, "Follow-up: struct, interface and hierarchical receivers":
// instances are recorded, and a virtual interface's / interface port's /
// net-declared array's type survives into detail.
// ---------------------------------------------------------------------------

TEST_CASE("a module/interface instance is recorded as an Instance of its type",
          "[compiler][listener][receivers]") {
    auto result = walkSource(
        "interface rcv_if(input logic clk); endinterface\n"
        "module rcv_sub(input logic a); endmodule\n"
        "module rcv_top;\n"
        "  logic clk;\n"
        "  rcv_sub u_sub(.a(clk)), u_sub2(.a(clk));\n"
        "  rcv_if u_if(clk);\n"
        "  rcv_sub #(.W(2)) u_arr[2] (.a(clk));\n"
        "endmodule\n");
    REQUIRE(result.parseErrors.empty());
    const auto* s = findRecord(result.records, ParseRecordKind::Instance, "u_sub");
    REQUIRE(s);
    CHECK(s->scope == "rcv_top");
    CHECK(s->detail == "rcv_sub");
    CHECK(s->line == 5);
    CHECK(s->column == 10);
    const auto* s2 = findRecord(result.records, ParseRecordKind::Instance, "u_sub2");
    REQUIRE(s2);
    CHECK(s2->detail == "rcv_sub");
    const auto* i = findRecord(result.records, ParseRecordKind::Instance, "u_if");
    REQUIRE(i);
    CHECK(i->detail == "rcv_if");
    const auto* a = findRecord(result.records, ParseRecordKind::Instance, "u_arr");
    REQUIRE(a);
    CHECK(a->detail == "$fixed_array:rcv_sub");
}

TEST_CASE("a virtual interface keeps its interface type, modport included",
          "[compiler][listener][receivers]") {
    auto result = walkSource(
        "interface rcv_if; logic v; modport mp(input v); endinterface\n"
        "module rcv_m;\n"
        "  virtual rcv_if vif;\n"
        "  virtual interface rcv_if.mp vmp;\n"
        "  virtual rcv_if vifs[2];\n"
        "endmodule\n"
        "class rcv_C;\n"
        "  virtual rcv_if cvif;\n"
        "  typedef virtual rcv_if.mp vif_t;\n"
        "  function virtual rcv_if get_vif(); return cvif; endfunction\n"
        "endclass\n");
    REQUIRE(result.parseErrors.empty());
    auto detailOf = [&](ParseRecordKind k, const char* name) {
        const auto* r = findRecord(result.records, k, name);
        REQUIRE(r);
        return r->detail;
    };
    CHECK(detailOf(ParseRecordKind::Signal, "vif") == "rcv_if");
    CHECK(detailOf(ParseRecordKind::Signal, "vmp") == "rcv_if.mp");
    CHECK(detailOf(ParseRecordKind::Signal, "vifs") == "$fixed_array:rcv_if");
    CHECK(detailOf(ParseRecordKind::Signal, "cvif") == "rcv_if");
    CHECK(detailOf(ParseRecordKind::Typedef, "vif_t") == "rcv_if.mp");
    CHECK(detailOf(ParseRecordKind::Function, "get_vif") == "rcv_if");
}

TEST_CASE("an interface port's detail is its interface and modport",
          "[compiler][listener][receivers]") {
    auto result = walkSource(
        "interface rcv_if; logic v; modport mp(input v); endinterface\n"
        "module rcv_m(rcv_if.mp b, rcv_if c, interface d);\n"
        "endmodule\n");
    REQUIRE(result.parseErrors.empty());
    const auto* b = findRecord(result.records, ParseRecordKind::Port, "b");
    const auto* c = findRecord(result.records, ParseRecordKind::Port, "c");
    const auto* d = findRecord(result.records, ParseRecordKind::Port, "d");
    REQUIRE(b);
    REQUIRE(c);
    REQUIRE(d);
    CHECK(b->detail == "rcv_if.mp");
    CHECK(c->detail == "rcv_if");
    CHECK(d->detail == "interface");
}

TEST_CASE("an unpacked array of a user type parsed as a net declaration keeps its dimensions",
          "[compiler][listener][receivers]") {
    auto result = walkSource(
        "typedef struct { int a; } rcv_st;\n"
        "class rcv_K; endclass\n"
        "module rcv_m;\n"
        "  rcv_st arr[4];\n"
        "  rcv_K objs[2][3], one;\n"
        "endmodule\n");
    REQUIRE(result.parseErrors.empty());
    const auto* arr = findRecord(result.records, ParseRecordKind::Signal, "arr");
    const auto* objs = findRecord(result.records, ParseRecordKind::Signal, "objs");
    const auto* one = findRecord(result.records, ParseRecordKind::Signal, "one");
    REQUIRE(arr);
    REQUIRE(objs);
    REQUIRE(one);
    CHECK(arr->detail == "$fixed_array:rcv_st");
    CHECK(objs->detail == "$fixed_array:$fixed_array:rcv_K");
    CHECK(one->detail == "rcv_K");
}

TEST_CASE("modports and clocking blocks are recorded with their member lists",
          "[compiler][listener][receivers][views]") {
    // plan.md §6.30 leftovers: a Modport / Clocking row in its interface or
    // module, its members listed in `detail` ("<direction> <name>, ...");
    // the members themselves are the enclosing scope's rows.
    auto result = walkSource(
        "interface vw_if(input logic clk);\n"
        "  logic [7:0] data;\n"
        "  logic valid, ready;\n"
        "  task automatic drive(); endtask\n"
        "  clocking cb @(posedge clk);\n"
        "    default input #1step output #2;\n"
        "    input data;\n"
        "    output valid, ready;\n"
        "  endclocking\n"
        "  modport drv(input data, output valid, ready, import drive, clocking cb),\n"
        "          mon(input data, import task drive());\n"
        "endinterface\n"
        "module vw_m(input logic clk);\n"
        "  logic s;\n"
        "  default clocking mcb @(posedge clk); input #1 output #2 s; endclocking\n"
        "  clocking @(posedge clk); input s; endclocking\n"
        "endmodule\n");
    REQUIRE(result.parseErrors.empty());

    const auto* cb = findRecord(result.records, ParseRecordKind::Clocking, "cb");
    REQUIRE(cb);
    CHECK(cb->scope == "vw_if");
    CHECK(cb->line == 5);
    CHECK(cb->column == 11);
    CHECK(cb->endLine == 9);
    CHECK(cb->detail == "input data, output valid, output ready");

    const auto* drv = findRecord(result.records, ParseRecordKind::Modport, "drv");
    REQUIRE(drv);
    CHECK(drv->scope == "vw_if");
    CHECK(drv->line == 10);
    CHECK(drv->column == 10);
    CHECK(drv->detail == "input data, output valid, output ready, import drive, clocking cb");
    const auto* mon = findRecord(result.records, ParseRecordKind::Modport, "mon");
    REQUIRE(mon);
    CHECK(mon->line == 11);
    CHECK(mon->detail == "input data, import drive");

    const auto* mcb = findRecord(result.records, ParseRecordKind::Clocking, "mcb");
    REQUIRE(mcb);
    CHECK(mcb->scope == "vw_m");
    CHECK(mcb->detail == "inout s");

    // The members are not rows of their own, and an unnamed clocking block
    // records nothing.
    for (const auto& r : result.records) {
        CHECK(r.scope.find("::cb") == std::string::npos);
        CHECK(r.scope.find("::drv") == std::string::npos);
    }
    CHECK(std::count_if(result.records.begin(), result.records.end(), [](const ParseRecord& r) {
              return r.kind == ParseRecordKind::Clocking;
          }) == 2);
}

// ---------------------------------------------------------------------------
// Type references (plan.md §6.21 step 2): one TypeRefRecord per user type
// written at a declaration site, at its name token.
// ---------------------------------------------------------------------------

static std::vector<TypeRefRecord> typeRefsNamed(const WalkResult& r, const std::string& name) {
    std::vector<TypeRefRecord> out;
    for (const auto& t : r.typeRefs)
        if (t.name == name) out.push_back(t);
    return out;
}

TEST_CASE("type references: variables, with their qualifiers and name positions",
          "[compiler][listener][phase6.21][typeref]") {
    const auto r = walkSource(
        "package p; class Item; endclass class Outer #(type X = int); class Inner; endclass "
        "endclass endpackage\n"                                   // 1
        "class Top; endclass\n"                                   // 2
        "module m;\n"                                             // 3
        "  C c;\n"                                                // 4
        "  p::Item i;\n"                                          // 5
        "  p::Outer#(int)::Inner n;\n"                            // 6
        "  $unit::Top t;\n"                                       // 7
        "  C a, b;\n"                                             // 8
        "  int x; string s; struct {int f;} st;\n"                // 9
        "endmodule\n"
        "class K; C2 k; endclass\n");                             // 11
    REQUIRE(r.parseErrors.empty());
    const auto c = typeRefsNamed(r, "C");
    REQUIRE(c.size() == 2); // `C a, b;` is one written type
    CHECK(c[0].line == 4);
    CHECK(c[0].column == 2);
    CHECK(c[0].qualifier.empty());
    CHECK(c[1].line == 8);
    const auto item = typeRefsNamed(r, "Item");
    REQUIRE(item.size() == 1);
    CHECK(item[0].qualifier == "p");
    CHECK(item[0].line == 5);
    CHECK(item[0].column == 5);
    const auto inner = typeRefsNamed(r, "Inner");
    REQUIRE(inner.size() == 1);
    CHECK(inner[0].qualifier == "p::Outer");
    CHECK(inner[0].column == 18);
    CHECK(typeRefsNamed(r, "Outer").empty());
    const auto top = typeRefsNamed(r, "Top");
    REQUIRE(top.size() == 1);
    CHECK(top[0].qualifier == "$unit");
    CHECK(top[0].column == 9);
    const auto k = typeRefsNamed(r, "C2");
    REQUIRE(k.size() == 1);
    CHECK(k[0].line == 11);
    for (const auto& t : r.typeRefs) CHECK(t.line != 9);
    CHECK(r.typeRefs.size() == 6);
}

TEST_CASE("type references: ANSI module ports", "[compiler][listener][phase6.21][typeref]") {
    const auto r = walkSource(
        "interface intf; logic x; modport mp(input x); endinterface\n"
        "module pm(input p::C a, output D b, intf.mp m, interface g);\n"
        "endmodule\n");
    REQUIRE(r.parseErrors.empty());
    const auto c = typeRefsNamed(r, "C");
    REQUIRE(c.size() == 1);
    CHECK(c[0].qualifier == "p");
    CHECK(typeRefsNamed(r, "D").size() == 1);
    const auto i = typeRefsNamed(r, "intf");
    REQUIRE(i.size() == 1);
    CHECK(i[0].line == 2);
    CHECK(i[0].column == 36);
    CHECK(r.typeRefs.size() == 3);
}

TEST_CASE("type references: function/task arguments count only their own written type",
          "[compiler][listener][phase6.21][typeref]") {
    const auto r = walkSource(
        "class TfK;\n"
        "  function void f1(C1 a, b); endfunction\n"
        "  function void f2(input C2 a, D2 b); endfunction\n"
        "  extern function void f3(int, my_t);\n"
        "endclass\n");
    REQUIRE(r.parseErrors.empty());
    CHECK(typeRefsNamed(r, "C1").size() == 1);
    CHECK(typeRefsNamed(r, "b").empty()); // the comma shorthand's name
    CHECK(typeRefsNamed(r, "C2").size() == 1);
    CHECK(typeRefsNamed(r, "D2").size() == 1);
    CHECK(typeRefsNamed(r, "my_t").size() == 1);
    CHECK(r.typeRefs.size() == 4);
}

TEST_CASE("type references: parameters, typedefs, return types, members, extends and implements",
          "[compiler][listener][phase6.21][typeref]") {
    const auto r = walkSource(
        "package p2;\n"
        "  class C; endclass class Base; endclass\n"
        "  interface class I1; endclass interface class I2; endclass\n"
        "  interface class I3 extends I1, I2; endclass\n"
        "endpackage\n"
        "module pr #(parameter p2::C P = null) ();\n"
        "endmodule\n"
        "class TpK #(type T = Item);\n"
        "  typedef p2::C c_t;\n"
        "  function p2::C get(); return null; endfunction\n"
        "  extern function p2::Base get2();\n"
        "  struct { Mem m; } s;\n"
        "  const Kc kc = null;\n"
        "endclass\n"
        "class D extends p2::Base implements p2::I1, p2::I2; endclass\n");
    REQUIRE(r.parseErrors.empty());
    const auto c = typeRefsNamed(r, "C");
    REQUIRE(c.size() == 3); // P's type, the typedef's, get's return type
    for (const auto& t : c) CHECK(t.qualifier == "p2");
    CHECK(c[0].line == 6);
    CHECK(c[1].line == 9);
    CHECK(c[2].line == 10);
    CHECK(typeRefsNamed(r, "Item").size() == 1);
    const auto base = typeRefsNamed(r, "Base");
    REQUIRE(base.size() == 2); // get2's return type, D's extends
    CHECK(base[1].line == 15);
    CHECK(base[1].column == 20);
    CHECK(typeRefsNamed(r, "Mem").size() == 1);
    CHECK(typeRefsNamed(r, "Kc").size() == 1);
    const auto i1 = typeRefsNamed(r, "I1");
    REQUIRE(i1.size() == 2); // I3's extends, D's implements
    CHECK(i1[0].qualifier.empty());
    CHECK(i1[1].qualifier == "p2");
    CHECK(typeRefsNamed(r, "I2").size() == 2);
    CHECK(r.typeRefs.size() == 12);
}

TEST_CASE("type references: identifiers read as a data_type inside expressions are not recorded",
          "[compiler][listener][phase6.21][typeref]") {
    const auto r = walkSource(
        "module leaf #(parameter int W = 1) (); endmodule\n"
        "module neg;\n"
        "  logic sig;\n"
        "  localparam int SIZE = 4;\n"
        "  int arr[SIZE];\n"
        "  int w = $bits(sig);\n"
        "  leaf #(.W(SIZE)) u();\n"
        "  initial for (int i = 0; i < 2; i++) ;\n"
        "endmodule\n");
    REQUIRE(r.parseErrors.empty());
    // Only the `#(...)` actual, as a name that may be a value (plan.md
    // §6.48 S2); `$bits(sig)` and `arr[SIZE]` record nothing.
    REQUIRE(r.typeRefs.size() == 1);
    CHECK(r.typeRefs[0].name == "SIZE");
    CHECK(r.typeRefs[0].line == 7);
    CHECK(r.typeRefs[0].maybeValue);
}

TEST_CASE("type references: #(...) actuals and casts (plan.md §6.48 S2)",
          "[compiler][listener][typeref][s48]") {
    const auto r = walkSource(
        "module m48 #(parameter int N = 4);\n"                                  // 1
        "  Box #(int, N, p::T, $unit::U) a;\n"                                   // 2
        "  Box #(Box #(Inner)) b;\n"                                             // 3
        "  Box #(virtual vif, N + 1, 3, $) c;\n"                                 // 4
        "  sub #(.P(Q)) u();\n"                                                  // 5
        "  localparam int K = N'(3);\n"                                          // 6
        "  logic [7:0] x, y;\n"                                                  // 7
        "  initial begin y = W'(x); y = q::T2'(x); y = int'(x); y = 8'(x); y = x[1]'(x); end\n" // 8
        "  initial y = Cfg #(Arg)::get();\n"                                     // 9
        "endmodule\n");
    REQUIRE(r.parseErrors.empty());
    auto one = [&](const std::string& name) {
        const auto v = typeRefsNamed(r, name);
        REQUIRE(v.size() == 1);
        return v[0];
    };
    // Line 2: the declared type Box (strict), then N, p::T, $unit::U.
    CHECK_FALSE(typeRefsNamed(r, "Box")[0].maybeValue);
    const auto n = typeRefsNamed(r, "N"); // line 2's actual, line 6's cast
    REQUIRE(n.size() == 2);
    CHECK(n[0].maybeValue);
    CHECK(n[0].line == 2);
    CHECK(n[0].column == 13);
    CHECK(n[1].line == 6);
    CHECK(n[1].maybeValue);
    CHECK(one("T").qualifier == "p");
    CHECK(one("T").maybeValue);
    CHECK(one("U").qualifier == "$unit");
    // Line 3: the nested class type is a type for certain; its own actual
    // may be a value.
    const auto boxes = typeRefsNamed(r, "Box");
    REQUIRE(boxes.size() == 4); // lines 2, 3 (declared), 3 (actual), 4
    CHECK(boxes[2].line == 3);
    CHECK_FALSE(boxes[2].maybeValue);
    CHECK(one("Inner").maybeValue);
    // Line 4: a virtual interface is a type; an expression, a literal or
    // `$` names nothing.
    CHECK_FALSE(one("vif").maybeValue);
    // Line 5: an instantiation's named actual.
    CHECK(one("Q").maybeValue);
    // Line 6: a constant cast; line 8: expression casts, a qualified one;
    // built-in, sized-literal and selected casts name nothing.
    CHECK(one("W").maybeValue);
    CHECK(one("W").line == 8);
    CHECK(one("T2").qualifier == "q");
    CHECK(typeRefsNamed(r, "x").empty());
    // Line 9: `#(...)` on a class scope in an expression.
    CHECK(one("Arg").maybeValue);
    const auto n6 = std::count_if(r.typeRefs.begin(), r.typeRefs.end(),
                                  [](const TypeRefRecord& t) { return t.line == 6; });
    CHECK(n6 == 1);
}

TEST_CASE("type references: positions are translated through the source map",
          "[compiler][listener][phase6.21][typeref][sourcemap]") {
    // As if line 2 came from src.sv line 20, with a macro expansion earlier
    // on it shifting columns >= 2 by 5.
    const auto r = SvTreeWalker::walk("module m;\n  C sig;\nendmodule\n",
                                      {{"", 1}, {"src.sv", 20, {{2, 5}}}, {"", 3}});
    REQUIRE(r.parseErrors.empty());
    REQUIRE(r.typeRefs.size() == 1);
    CHECK(r.typeRefs[0].file == "src.sv");
    CHECK(r.typeRefs[0].line == 20);
    CHECK(r.typeRefs[0].column == 7);
}

TEST_CASE("a covergroup is recorded as a leaf Covergroup row",
          "[compiler][listener][phase6.21]") {
    const auto r = walkSource(
        "module cgm;\n"
        "  logic clk, a;\n"
        "  covergroup cg_t @(posedge clk); coverpoint a; endgroup\n"
        "  cg_t cg_inst = new;\n"
        "  logic after;\n"
        "endmodule\n");
    REQUIRE(r.parseErrors.empty());
    auto* cg = findRecord(r.records, ParseRecordKind::Covergroup, "cg_t");
    REQUIRE(cg != nullptr);
    CHECK(cg->scope == "cgm");
    CHECK(cg->line == 3);
    // Not a scope frame: what follows stays in the module.
    auto* after = findRecord(r.records, ParseRecordKind::Signal, "after");
    REQUIRE(after != nullptr);
    CHECK(after->scope == "cgm");
    CHECK(typeRefsNamed(r, "cg_t").size() == 1);
}

TEST_CASE("type references: a net's user type, qualified or not, with a delay",
          "[compiler][listener][typeref]") {
    // plan.md §6.39: net_declaration has its own data type rule now; a net's
    // named type is still recorded (detail and type reference) as before.
    const auto r = walkSource(
        "package p; typedef logic [3:0] nib_t; endpackage\n"
        "module nm;\n"
        "  typedef logic [1:0] t2;\n"
        "  wire t2 a;\n"
        "  tri p::nib_t #2 b, c;\n"
        "  wire logic [3:0] #1 d;\n"
        "endmodule\n");
    REQUIRE(r.parseErrors.empty());
    const auto t2 = typeRefsNamed(r, "t2");
    REQUIRE(t2.size() == 1);
    CHECK(t2[0].qualifier.empty());
    CHECK(t2[0].line == 4);
    const auto nib = typeRefsNamed(r, "nib_t");
    REQUIRE(nib.size() == 1);
    CHECK(nib[0].qualifier == "p");
    auto* a = findRecord(r.records, ParseRecordKind::Signal, "a");
    REQUIRE(a != nullptr);
    CHECK(a->detail == "t2");
    auto* c = findRecord(r.records, ParseRecordKind::Signal, "c");
    REQUIRE(c != nullptr);
    CHECK(c->detail == "p::nib_t");
    auto* d = findRecord(r.records, ParseRecordKind::Signal, "d");
    REQUIRE(d != nullptr);
    CHECK(d->detail.empty());
}

TEST_CASE("type references: a variable's declared type in every declaration position",
          "[compiler][listener][typeref]") {
    // plan.md §6.39: data_declaration has a `var` form (data_type_or_implicit)
    // and a typed form (data_type); both record the type as detail and as a
    // type reference.
    const auto r = walkSource(
        "package p; class Obj; endclass typedef enum {A} e_t; string ps; Obj po; endpackage\n"
        "class K;\n"
        "  p::Obj prop; p::e_t mode; string name;\n"
        "  function void f();\n"
        "    p::Obj loc; var p::e_t v; var [3:0] imp;\n"
        "  endfunction\n"
        "endclass\n");
    REQUIRE(r.parseErrors.empty());
    auto detailOf = [&](const char* name) {
        auto* rec = findRecord(r.records, ParseRecordKind::Signal, name);
        return rec ? rec->detail : std::string("<missing>");
    };
    CHECK(detailOf("ps") == "$string");
    CHECK(detailOf("po") == "Obj");
    CHECK(detailOf("prop") == "p::Obj");
    CHECK(detailOf("mode") == "p::e_t");
    CHECK(detailOf("name") == "$string");
    CHECK(detailOf("loc") == "p::Obj");
    CHECK(detailOf("v") == "p::e_t");
    CHECK(detailOf("imp").empty());
    CHECK(typeRefsNamed(r, "Obj").size() == 3);
    CHECK(typeRefsNamed(r, "e_t").size() == 2);
}

TEST_CASE("typedefs, struct members and enums carry their built-in tags; rand properties and "
          "constraints are recorded (plan.md §6.70)", "[compiler][listener][builtin]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "typedef int q_t[$];\n"
        "typedef int aa_t[string];\n"
        "typedef string str_t;\n"
        "typedef enum {A, B} e_t;\n"
        "typedef q_t q2_t;\n"
        "typedef struct { int sq[$]; string ss; e_t se; } st_t;\n"
        "class C;\n"
        "  rand int r; randc bit [3:0] rc; int plain; static rand int sr;\n"
        "  enum {X, Y} inl;\n"
        "  constraint c1 { r < 4; }\n"
        "  extern constraint c2;\n"
        "endclass\n"
        "constraint C::c2 { r > 0; }\n");
    REQUIRE(errs.empty());
    auto detail = [&](ParseRecordKind k, const char* n) {
        auto* r = findRecord(recs, k, n);
        REQUIRE(r);
        return r->detail;
    };
    CHECK(detail(ParseRecordKind::Typedef, "q_t") == CONTAINER_QUEUE);
    CHECK(detail(ParseRecordKind::Typedef, "aa_t") == CONTAINER_ASSOC);
    CHECK(detail(ParseRecordKind::Typedef, "str_t") == CONTAINER_STRING);
    CHECK(detail(ParseRecordKind::Typedef, "e_t") == CONTAINER_ENUM);
    CHECK(detail(ParseRecordKind::Typedef, "q2_t") == "q_t");
    CHECK(detail(ParseRecordKind::Member, "sq") == CONTAINER_QUEUE);
    CHECK(detail(ParseRecordKind::Member, "ss") == CONTAINER_STRING);
    CHECK(detail(ParseRecordKind::Member, "se") == "e_t");
    CHECK(detail(ParseRecordKind::Signal, "inl") == CONTAINER_ENUM);
    auto isRand = [&](const char* n) {
        auto* r = findRecord(recs, ParseRecordKind::Signal, n);
        REQUIRE(r);
        return r->isRand;
    };
    CHECK(isRand("r"));
    CHECK(isRand("rc"));
    CHECK(isRand("sr"));
    CHECK_FALSE(isRand("plain"));
    CHECK(findRecord(recs, ParseRecordKind::Signal, "sr")->isStatic);
    CHECK(countKind(recs, ParseRecordKind::Constraint) == 2); // c1, c2's prototype only
    REQUIRE(findRecord(recs, ParseRecordKind::Constraint, "c1"));
    CHECK(findRecord(recs, ParseRecordKind::Constraint, "c1")->scope == "C");
}

// ---------------------------------------------------------------------------
// plan.md §6.72: coverpoint / cross rows and the `coverage` check
// ---------------------------------------------------------------------------

static std::vector<svfront::ParseError> coverageErrors(const WalkResult& w) {
    std::vector<svfront::ParseError> out;
    for (const auto& e : w.parseErrors)
        if (e.code == "coverage") out.push_back(e);
    return out;
}

TEST_CASE("Coverpoint and Cross rows, scoped by their covergroup (§6.72 S6)",
          "[compiler][listener][covergroup]") {
    auto w = walkSource(
        "module m(input logic clk); int a_var, b_var; logic [3:0] s;\n"
        "  covergroup g1 @(posedge clk);\n"
        "    a : coverpoint a_var;\n"
        "    coverpoint b_var;\n"     // named b_var (LRM 19.5)
        "    coverpoint s[1:0];\n"    // no name usable in the language
        "    ab : cross a, b_var;\n"
        "    cross a, b_var;\n"       // unlabelled cross: no row
        "  endgroup\n"
        "endmodule\n"
        "class C; int x;\n"
        "  covergroup cg; cx : coverpoint x; endgroup\n"
        "endclass\n");
    CHECK(w.parseErrors.empty());
    CHECK(countKind(w.records, ParseRecordKind::Coverpoint) == 3);
    CHECK(countKind(w.records, ParseRecordKind::Cross) == 1);
    auto* a = findRecord(w.records, ParseRecordKind::Coverpoint, "a");
    REQUIRE(a);
    CHECK(a->scope == "m::g1");
    CHECK(a->line == 3);
    auto* b = findRecord(w.records, ParseRecordKind::Coverpoint, "b_var");
    REQUIRE(b);
    CHECK(b->scope == "m::g1");
    CHECK(b->line == 4);
    CHECK(b->column == 15);
    auto* ab = findRecord(w.records, ParseRecordKind::Cross, "ab");
    REQUIRE(ab);
    CHECK(ab->scope == "m::g1");
    auto* cx = findRecord(w.records, ParseRecordKind::Coverpoint, "cx");
    REQUIRE(cx);
    CHECK(cx->scope == "C::cg");
}

TEST_CASE("the LRM's own 19.7 and 19.7.1 option examples have no coverage errors",
          "[compiler][listener][covergroup]") {
    auto w = walkSource(
        "module m(input logic clk); int a_var, b_var;\n"
        "  covergroup g1 (int w, string instComment) @(posedge clk);\n"
        "    option.per_instance = 1;\n"
        "    type_option.comment = \"Coverage model for features x and y\";\n"
        "    type_option.strobe = 1;\n"
        "    type_option.merge_instances = 1;\n"
        "    option.comment = instComment;\n"
        "    a : coverpoint a_var { option.auto_bin_max = 128; option.weight = 2;\n"
        "                           type_option.weight = 3; }\n"
        "    b : coverpoint b_var { option.weight = w; type_option.weight = 5; }\n"
        "    c1 : cross a_var, b_var { option.cross_num_print_missing = 4; }\n"
        "  endgroup\n"
        "  covergroup gc (int maxA, int maxB) @(posedge clk);\n"
        "    a : coverpoint a_var; b : coverpoint b_var;\n"
        "  endgroup\n"
        "  gc g1 = new (10,20);\n"
        "  initial begin\n"
        "    g1.option.comment = \"Here is a comment set for the instance g1\";\n"
        "    g1.a.option.weight = 3;\n"
        "    gc::type_option.comment = \"Here is a comment for covergroup g1\";\n"
        "    gc::a::type_option.weight = 3;\n"
        "  end\n"
        "endmodule\n");
    CHECK(w.parseErrors.empty());
}

TEST_CASE("the coverage check: head, member, level, set twice, definition only (§6.72 S5)",
          "[compiler][listener][covergroup]") {
    auto w = walkSource(
        "module m(input logic clk); int a_var, b_var;\n"
        "  covergroup g1 @(posedge clk);\n"
        "    option.bogus = 1;\n"                    // 3: unknown member
        "    type_option.at_least = 1;\n"            // 4: an instance option only
        "    opt.weight = 1;\n"                      // 5: bad head
        "    option.weight = 1;\n"
        "    option.weight = 2;\n"                   // 7: set twice
        "    type_option.weight = 2;\n"              // a different option: fine
        "    a : coverpoint a_var { option.name = \"x\"; option.weight = 1; }\n" // 9: level
        "    b : coverpoint b_var { option.weight = 1; type_option.strobe = 1; }\n" // 10: level
        "    c : cross a, b { option.auto_bin_max = 4; option.detect_overlap = 1; }\n" // 11: 2x
        "  endgroup\n"
        "  g1 gi = new;\n"
        "  initial begin\n"
        "    gi.option.per_instance = 1;\n"          // 15: definition only
        "    g1::type_option.strobe = 1;\n"          // 16: definition only
        "    gi.a.option.auto_bin_max = 2;\n"        // 17: definition only
        "    gi.option.comment = \"ok\";\n"
        "    g1::type_option.goal = 90;\n"
        "  end\n"
        "endmodule\n");
    const auto errs = coverageErrors(w);
    std::vector<std::pair<int, std::string>> got;
    for (const auto& e : errs) got.emplace_back(e.line, e.message);
    for (const auto& [l, m] : got) UNSCOPED_INFO(l << ": " << m);
    REQUIRE(errs.size() == 11);
    CHECK(got[0] == std::pair<int, std::string>{3, "'bogus' is not a coverage option (LRM Table 19-1)"});
    CHECK(got[1] == std::pair<int, std::string>{4, "'at_least' is not a coverage type option (LRM Table 19-3)"});
    CHECK(got[2] == std::pair<int, std::string>{5, "expected 'option' or 'type_option', not 'opt'"});
    CHECK(got[3] == std::pair<int, std::string>{7, "option.weight is already set on line 6 (LRM 19.7)"});
    CHECK(got[4] == std::pair<int, std::string>{9, "option.name can't be set in a coverpoint (LRM Table 19-2)"});
    CHECK(got[5] == std::pair<int, std::string>{10, "type_option.strobe can't be set in a coverpoint (LRM Table 19-4)"});
    CHECK(got[6] == std::pair<int, std::string>{11, "option.auto_bin_max can't be set in a cross (LRM Table 19-2)"});
    CHECK(got[7] == std::pair<int, std::string>{11, "option.detect_overlap can't be set in a cross (LRM Table 19-2)"});
    CHECK(got[8].first == 15);
    CHECK(got[8].second == "option.per_instance can only be set in the covergroup definition (LRM 19.7)");
    CHECK(got[9].first == 16);
    CHECK(got[10].first == 17);
    // The member is underlined.
    CHECK(errs[0].column == 11);
    CHECK(errs[0].endColumn == 16);
    CHECK(errs[0].severity == 1);
}

// ---------------------------------------------------------------------------
// plan.md §6.73 S3: the `return` check
// ---------------------------------------------------------------------------

TEST_CASE("the return check: a value where none goes, none where one must (§6.73 S3)",
          "[compiler][listener][return]") {
    auto w = walkSource(
        "module m;\n"
        "  function f1(int x); if (x) return; return x; endfunction\n"      // 2: f1 bare return
        "  function [7:0] f2(int x); f2 = x; endfunction\n"                  // ok: name assigned
        "  function void f3(); return 1; endfunction\n"                      // 4
        "  function void f4(); return; endfunction\n"                        // ok
        "  function int f5(); return 5; endfunction\n"                       // ok
        "  task t1(); return 2; endtask\n"                                   // 7
        "  task t2(); return; endtask\n"                                     // ok
        "  function int f6();\n"
        "    randsequence(main) main : { return; } ; endsequence\n"          // ok: a production's
        "    return 1;\n"
        "  endfunction\n"
        "endmodule\n"
        "class C;\n"
        "  function new(); return; endfunction\n"                            // ok
        "  function int m(); return; endfunction\n"                          // 16
        "endclass\n"
        "class D; function new(); return 1; endfunction endclass\n");        // 18
    std::vector<std::pair<int, std::string>> got;
    for (const auto& e : w.parseErrors) {
        UNSCOPED_INFO(e.line << ": " << e.message << " [" << e.code << "]");
        if (e.code == "return") got.emplace_back(e.line, e.message);
    }
    REQUIRE(got.size() == 5);
    CHECK(got[0] == std::pair<int, std::string>{2, "a non-void function's return needs a value (LRM 13.4.1)"});
    CHECK(got[1] == std::pair<int, std::string>{4, "a void function's return has no value (LRM 13.4.1)"});
    CHECK(got[2] == std::pair<int, std::string>{7, "a task's return has no value (LRM 13.3)"});
    CHECK(got[3] == std::pair<int, std::string>{16, "a non-void function's return needs a value (LRM 13.4.1)"});
    CHECK(got[4] == std::pair<int, std::string>{18, "a constructor's return has no value (LRM 8.7)"});
    // Over the `return` keyword.
    const auto it = std::find_if(w.parseErrors.begin(), w.parseErrors.end(),
                                 [](const svfront::ParseError& e) { return e.code == "return"; });
    CHECK(it->column == 29);
    CHECK(it->endColumn == 35);
}

TEST_CASE("the LRM's 13.4 and 13.4.1 function examples have no return errors",
          "[compiler][listener][return]") {
    auto w = walkSource(
        "module m;\n"
        "  function logic [15:0] myfunc1(int x, int y); return x; endfunction\n"
        "  function logic [15:0] myfunc2; input int x; input int y; myfunc2 = x; endfunction\n"
        "  function logic [15:0] myfunc3(int a, int b, output logic [15:0] u, v); endfunction\n"
        "  function [3:0][7:0] myfunc4(input [3:0][7:0] a, b[3:0]); endfunction\n"
        "  function [15:0] myfunc5 (input [7:0] x,y); myfunc5 = x * y - 1; endfunction\n"
        "  function [15:0] myfunc6 (input [7:0] x,y); return x * y - 1; endfunction\n"
        "  function automatic integer factorial (input [31:0] operand);\n"
        "    if (operand >= 2) factorial = factorial (operand - 1) * operand;\n"
        "    else factorial = 1;\n"
        "  endfunction\n"
        "endmodule\n");
    CHECK(w.parseErrors.empty());
}

TEST_CASE("bind directives: target, instance list, instance path, and the bound instance's scope "
          "(§6.74 S1)",
          "[compiler][listener][bind]") {
    auto w = walkSource(
        "bind cpu chk u0(.a(x));\n"
        "module tb;\n"
        "  bind cpu : c1, c2 chk u1(.a(x));\n"
        "  bind top.u_cpu[0] ifc u2();\n"
        "endmodule\n");
    REQUIRE(w.binds.size() == 3);
    CHECK(w.binds[0].target == "cpu");
    CHECK(w.binds[0].scope.empty());
    CHECK(w.binds[0].instType == "chk");
    CHECK(w.binds[0].instName == "u0");
    CHECK(w.binds[0].line == 1);
    CHECK(w.binds[0].column == 0);
    CHECK(w.binds[0].endLine == 1);
    CHECK(w.binds[0].endColumn == 23);
    CHECK(w.binds[0].instColumn == 13);
    CHECK(w.binds[1].scope == "tb");
    CHECK(w.binds[1].targetInstances == std::vector<std::string>{"c1", "c2"});
    CHECK_FALSE(w.binds[1].instanceForm);
    CHECK(w.binds[2].instanceForm);
    CHECK(w.binds[2].target == "top.u_cpu"); // the select is dropped
    CHECK(w.binds[2].targetColumn == 7);
    // A module-name target owns the instance; an instance path keeps it
    // where the bind is written.
    auto scopeOf = [&](const std::string& name) {
        for (const auto& r : w.records)
            if (r.kind == ParseRecordKind::Instance && r.name == name) return r.scope;
        return std::string("?");
    };
    CHECK(scopeOf("u0") == "cpu");
    CHECK(scopeOf("u1") == "cpu");
    CHECK(scopeOf("u2") == "tb");
}

// ---------------------------------------------------------------------------
// Escaped identifiers (IEEE 1800-2017 §5.6.1, plan.md §6.77). The backslash
// and the terminating white space are not part of the name: `\cpu3 ` is
// cpu3, so it is recorded -- and found by references, hover, completion --
// as cpu3. A name only an escape can spell (`\a+b `) keeps its escape, the
// way a user writes it. [!shouldfail]: known gap (escaped identifiers don't
// lex); when a case starts passing, drop the tag.
// ---------------------------------------------------------------------------

TEST_CASE("an escaped simple identifier is recorded under its plain name",
          "[compiler][listener][escaped][!shouldfail]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "module m;\n"
        "  logic \\cpu3 ;\n"
        "  assign cpu3 = 1'b0;\n"
        "endmodule\n");
    CHECK(errs.empty());
    CHECK(findRecord(recs, ParseRecordKind::Signal, "cpu3") != nullptr);
}

TEST_CASE("an escaped keyword is recorded as a name",
          "[compiler][listener][escaped][!shouldfail]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "module \\module (input logic \\input );\n"
        "  logic \\logic ;\n"
        "endmodule\n");
    CHECK(errs.empty());
    CHECK(findRecord(recs, ParseRecordKind::Module, "\\module") != nullptr);
    CHECK(findRecord(recs, ParseRecordKind::Port, "\\input") != nullptr);
    CHECK(findRecord(recs, ParseRecordKind::Signal, "\\logic") != nullptr);
}

TEST_CASE("an escaped name only an escape can spell keeps its escape",
          "[compiler][listener][escaped][!shouldfail]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "module m;\n"
        "  wire \\bus[0] ;\n"
        "  logic \\a+b ;\n"
        "endmodule\n");
    CHECK(errs.empty());
    CHECK(findRecord(recs, ParseRecordKind::Signal, "\\bus[0]") != nullptr);
    CHECK(findRecord(recs, ParseRecordKind::Signal, "\\a+b") != nullptr);
}

TEST_CASE("a variable named std is recorded", "[compiler][listener][identifiers][!shouldfail]") {
    auto [recs, errs, imps, insts, calls, incScopes, typeRefs, binds] = walkSource(
        "module m;\n"
        "  int std;\n"
        "endmodule\n");
    CHECK(errs.empty());
    CHECK(findRecord(recs, ParseRecordKind::Signal, "std") != nullptr);
}

// ---------------------------------------------------------------------------
// plan.md §6.78 S4 (D3, decided 2026-12-22): a function prototype without a
// return type. The LRM requires one there (A.2.6 function_prototype:
// data_type_or_void), but like a function with a body (§13.4) it is taken
// as implicit `logic`, with a Warning on the prototype -- not a syntax error.
// [!shouldfail]: known gap (today a syntax error, and `pure virtual` lands
// on a later line). When a case starts passing, drop the tag.
// ---------------------------------------------------------------------------

TEST_CASE("the prototype-type check: a prototype without a return type is a warning",
          "[compiler][listener][prototype][!shouldfail]") {
    auto w = walkSource(
        "virtual class k;\n"
        "  pure virtual function f1();\n"                          // 2
        "  extern function f2(int x);\n"                           // 3
        "  pure virtual function void f3();\n"                     // ok
        "  extern function int f4();\n"                            // ok
        "  int b;\n"
        "endclass\n"
        "function k::f2(int x); return x; endfunction\n"            // ok: a body
        "function int k::f4(); return 1; endfunction\n"
        "module m;\n"
        "  import \"DPI-C\" function f5();\n"                       // 11
        "endmodule\n");
    std::vector<int> lines;
    for (const auto& e : w.parseErrors) {
        UNSCOPED_INFO(e.line << ": " << e.message << " [" << e.code << "] severity " << e.severity);
        CHECK(e.code == "prototype-type");  // no syntax error
        CHECK(e.severity == 2);             // Warning
        CHECK(e.message.find("logic") != std::string::npos);
        lines.push_back(e.line);
    }
    CHECK(lines == std::vector<int>{2, 3, 11});
    for (const char* name : {"f1", "f2", "f3", "f4"}) {
        INFO(name);
        CHECK(findRecord(w.records, ParseRecordKind::Function, name) != nullptr);
    }
    CHECK(findRecord(w.records, ParseRecordKind::Function, "f5") != nullptr);
    const auto* b = findRecord(w.records, ParseRecordKind::Signal, "b");
    REQUIRE(b != nullptr);
    CHECK(b->parent == "k");
}
