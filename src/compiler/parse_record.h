#pragma once
#include <string>
#include <vector>

// One column-drift breakpoint introduced by a mid-line macro expansion.
// For output columns >= outputCol on the owning line, add `delta` to get the
// corresponding column in the original (unexpanded) source line.
struct ColShift {
    int outputCol;  // 0-based column in the expanded output line
    int delta;      // original column = outputCol + delta, for outputCol >= this
};

// Maps one preprocessor output line to its original source location.
struct SourceLine {
    std::string file;  // original file path; empty = same as compiled file
    int         line;  // 1-based line in `file`
    std::vector<ColShift> colShifts{};  // column breakpoints from mid-line macro expansion
};

enum class ParseRecordKind {
    Module,
    Interface,
    Package,
    Class,
    Function,
    Task,
    Port,
    Signal,    // variable or net declaration (logic, wire, reg, …)
    Parameter, // parameter or localparam declaration
    Macro,     // `define macro (populated by SvPreprocessor, not the grammar walker)
    Program,
    Typedef,     // `typedef <type> name;` (not a forward `typedef class Foo;`)
    EnumLiteral, // an enum's named value, scoped like the enum declaration
    Member,      // struct/union member, scoped `<enclosing>::<variable-or-typedef>`
    Genvar,      // `genvar g;` or an inline `for (genvar g = ...)`
    Block,       // a begin/end, fork/join or generate block that is a scope, or a
                 // for/foreach loop's own variables' scope: named by its label,
                 // else "@<line>.<col>" of its begin/fork/for/foreach keyword
    Instance,    // a module/interface/program instance; detail is its type, after
                 // any container tags of an instance array ("$fixed_array:sub")
    Modport,     // an interface's modport; detail lists what it exposes,
                 // "<direction> <name>, ..." (input/output/inout/ref, import/
                 // export for a task or function, clocking for a clocking block)
    Clocking,    // a named clocking block; detail lists its clockvars,
                 // "<input|output|inout> <name>, ..." -- the enclosing scope's
                 // signals of those names (plan.md §6.30 leftovers)
    TypeParameter, // `parameter type T = int` / `localparam type` / `#(type T)`; detail
                   // is the default type ("" for none; plan.md §6.21 step 1)
    Covergroup,    // `covergroup name ...`: a leaf row, so the type is declared
                   // (plan.md §6.21 step 3)
    // Leaf rows, so a package's `import p::name` of one finds it (plan.md
    // §6.37); their ports and bodies aren't recorded.
    Sequence,      // `sequence name ...`
    Property,      // `property name ...`
    Let,           // `let name(...) = ...;`
    Checker,       // `checker name ...`
    Constraint,    // a class's `constraint name ...` (or its prototype), scoped by
                   // the class (plan.md §6.70 S4)
    // plan.md §6.72 S6: a covergroup's coverpoint / cross, scoped
    // `<covergroup's scope>::<covergroup>`. A coverpoint is named by its
    // label, else by its variable when it covers just one (LRM 19.5); an
    // unlabelled cross has no row.
    Coverpoint,
    Cross,
};

// Reserved ParseRecord::detail values for built-in container/data types with
// implicit methods but no ParseRecordKind/DB scope of their own (queues,
// associative arrays, dynamic/fixed-size unpacked arrays, string, event).
// SV identifiers can never start with '$' (reserved for system tasks), so
// these can never collide with a real userTypeName()-extracted type name.
// Powers built-in method completion (plan.md §6.13) -- see
// src/lsp/sv_builtin_methods.h for the method tables each tag selects.
// mailbox/process/semaphore need no tag: they're real class_type references
// (userTypeName() already extracts them verbatim), matched there by literal
// name instead.
inline constexpr const char* CONTAINER_QUEUE         = "$queue";
inline constexpr const char* CONTAINER_ASSOC         = "$assoc_array";
inline constexpr const char* CONTAINER_DYNAMIC_ARRAY = "$dynamic_array";
inline constexpr const char* CONTAINER_FIXED_ARRAY   = "$fixed_array";
inline constexpr const char* CONTAINER_STRING        = "$string";
inline constexpr const char* CONTAINER_EVENT         = "$event";
inline constexpr const char* CONTAINER_ENUM          = "$enum";       // plan.md §6.70
inline constexpr const char* CONTAINER_COVERGROUP    = "$covergroup"; // resolver-only, never stored
inline constexpr const char* CONTAINER_RAND_VAR      = "$rand_var";   // resolver-only (§6.70 S4)
inline constexpr const char* CONTAINER_CONSTRAINT    = "$constraint"; // resolver-only (§6.70 S4)

// Separator byte inside a function/task parameter's Port::detail (plan.md
// §6.22 follow-up), splitting the "<direction> <type>" prefix (rendered
// before the parameter name) from the suffix rendered after it: the
// argument's unpacked dimensions as written, then an optional
// " = <default value>" -- e.g. "int\x1F = 8" for "int width = 8",
// "ref C\x1F[$]" for "ref C q[$]". A real SV source character sequence can
// never contain this byte, so a plain module/interface/program port's
// detail (just "input"/"output"/...) is never mistaken for having a suffix.
// Read it with portHasDefault() below, and portLabel()
// (src/lsp/signature_help.cpp) / portValueType() (src/lsp/symbol_utils.h);
// enterTf_port_item in src/compiler/sv_tree_walker.cpp writes it.
inline constexpr char PARAM_DEFAULT_VALUE_SEP = '\x1F';

// True if a Port's detail records a default value (see above).
inline bool portHasDefault(const std::string& detail)
{
    const auto sep = detail.find(PARAM_DEFAULT_VALUE_SEP);
    return sep != std::string::npos && detail.find(" = ", sep) != std::string::npos;
}

// A forward `typedef [class|interface class|enum|struct|union] T;` is
// recorded as a Typedef whose detail is that keyword (`type` for a bare
// `typedef T;`). A real typedef's detail is a type name or "", never a
// keyword, so the detail alone tells the two apart. The forward row is a
// fallback: the real declaration wins wherever it is visible (plan.md
// §6.30, "Follow-up: forward typedefs and declare-before-use").
inline bool isForwardTypedefDetail(const std::string& detail)
{
    return detail == "class" || detail == "interface class" || detail == "enum" ||
           detail == "struct" || detail == "union" || detail == "type";
}

struct ParseRecord {
    ParseRecordKind kind;
    std::string     name;
    int             line;          // 1-based in `file`
    int             column;        // 0-based
    std::string     parent;        // immediate enclosing scope name (e.g. "MyClass")
    std::string     detail;        // kind-specific: port direction, class parent, return type,
                                    // macro body, declared user type (Signal/Parameter/Member),
                                    // default type (TypeParameter),
                                    // aliased type (Typedef; the keyword
                                    // of a forward typedef), enum typedef name (EnumLiteral)
    int             endLine{0};    // 1-based; last line of scope body; 0 for leaf symbols
    std::string     scope{};       // full enclosing scope chain, e.g. "MyModule::MyClass"
    std::string     file{};        // original source file; empty = same as compiled file
    std::string     doc{};         // cleaned doc comment (plan.md §6.31); "" = none
    std::string     access{};      // class member's "local" / "protected"; "" = public
    int             endCol{0};     // 0-based column just past a scope's last token
                                    // (on endLine); 0 = unknown (whole end line)
    bool            isStatic{false}; // class member declared `static` (plan.md §6.44 S2)
    bool            isRand{false};   // class property declared `rand`/`randc` (§6.70 S4)
    // plan.md §6.44 S6, '\x1F'-joined lists. typeParams: a Class's
    // parameter port names, in order. typeArgs: the `#(...)` actuals of the
    // class type a Signal / Typedef is declared with, or a Class `extends`
    // -- each one's text, a named one as `.N(text)`.
    std::string     typeParams{};
    std::string     typeArgs{};
    // plan.md §6.52 S3, '\x1F'-joined: a Class's `implements` interface
    // classes, or an interface class's `extends` after the first (the
    // first is its detail), each as written without `#(...)`.
    std::string     implements{};
};

struct ParseError {
    int         line;    // 1-based (ANTLR4 convention)
    int         column;  // 0-based
    std::string message;
    std::string file{};  // original source file; empty = same as compiled file
    int         severity{1}; // LSP DiagnosticSeverity: 1 error, 2 warning, 3 information
    // 0-based, end-exclusive end column on `line`; 0 = one character
    // (plan.md §6.35: an `include error covers its directive).
    int         endColumn{0};
    // The id it is published and suppressed by (plan.md §6.55 S0): a lint
    // rule's id, else its check's public name (`syntax`, `call`, ...).
    // Set where diagnostics are published, except the walker's own
    // "coverage" errors (plan.md §6.72 S5), which carry it from the walk --
    // through the parse worker too -- so the controller can store them
    // under their own source. Never stored as a column.
    std::string code{};
};

// One package import/export statement: `import pkgName::item`, `import pkgName::*`,
// `export pkgName::item`, `export pkgName::*`, or `export *::*` (pkgName and
// item both "*").
struct ImportRecord {
    std::string pkgName;   // package being imported/exported
    std::string item;      // symbol name, or "*" for wildcard
    int         line{0};   // 1-based line in `file`
    std::string file{};    // empty = same as compiled file
    bool        isExport{false}; // true for `export`, false for plain `import`
    std::string scope{};   // enclosing scope chain ("" = compilation unit)
    // 0-based columns in `file` (plan.md §6.37): of the item, and of the
    // package name. A wildcard's item column is its package's.
    int         column{0};
    int         pkgColumn{0};
};

// One module/interface/program instantiation: `Foo u0 (...);` — a reference
// to a design unit that may or may not be declared anywhere yet known.
struct InstantiationRecord {
    std::string typeName;   // module/interface/program identifier being instantiated
    std::string instName;   // instance_identifier text (name_of_instance)
    int         line{0};    // 1-based line in `file`
    std::string file{};     // empty = same as compiled file
    // Inside an `if` / `case` generate branch, which may not be elaborated
    // (plan.md §6.39 S3): its module unresolved is a Warning, not an Error.
    bool        conditional{false};
};

// One `bind` directive (plan.md §6.74 S1, LRM 23.11): what it binds
// (`inst_type inst_name`) into which target. Positions are 1-based lines,
// 0-based columns in `file`.
struct BindRecord {
    // A module/interface name (`bind cpu ...`, `bind cpu : u1, u2 ...`), or
    // with `instanceForm` an instance's hierarchical path as written
    // (`bind top.u_cpu ...`). A lone name is always the first form here:
    // the grammar can't tell `bind u_cpu ...` from `bind cpu ...`.
    std::string target;
    bool        instanceForm{false};
    std::vector<std::string> targetInstances{}; // `: u1, u2` (first form)
    std::string instType;  // the bound module/interface/program/checker
    std::string instName;  // its (first) instance name
    std::string scope{};   // the scope the directive is written in
    std::string file{};    // empty = same as compiled file
    int line{0}, column{0};       // `bind`
    int endLine{0}, endColumn{0}; // just past the closing `;`
    int targetLine{0}, targetColumn{0};
    int instLine{0}, instColumn{0};
};

// One argument slot at a bare function/task call site (plan.md §6.23): a
// supplied positional expression, an elided positional slot (SV allows
// skipping a defaulted parameter by position while still supplying later
// ones, e.g. `foo(a, , c)`), or a named `.identifier(...)` connection --
// legal for plain function/task calls too, not just module port
// connections. `name` is populated only for Kind::Named.
struct CallArgSlot {
    enum class Kind { Positional, Elided, Named };
    Kind        kind;
    std::string name{};
};

// One bare (undotted) function/task call site: `my_func(a, .b(2))`.
// Dotted calls (`obj.method(...)`) are never recorded here -- see
// enterTf_call, src/compiler/sv_tree_walker.cpp. `args` is ordered exactly
// as written; positional/elided slots always precede any named ones (the
// grammar's own list_of_arguments rule never interleaves them).
struct CallRecord {
    std::string calleeName;
    // The whole qualifier of an explicitly `Class::`/`pkg::`-qualified call
    // (e.g. "type_id" for `type_id::create(...)`, "T::type_id" for the
    // doubly-qualified `T::type_id::create(...)` idiom, so resolution looks
    // for a type_id declared in T) -- empty for a genuinely unqualified
    // call. Retained (not discarded) so resolution can scope the lookup to
    // that exact name's own class hierarchy rather than searching the whole
    // database by bare name alone
    // (plan.md §6.26 -- this used to be dropped here, the root cause of
    // most of that section's disclosed false positives).
    std::string calleeScope;
    std::vector<CallArgSlot> args;
    int         line{0};    // 1-based line in `file`
    int         column{0};  // 0-based
    std::string file{};     // empty = same as compiled file
    // Where `calleeName` itself is (after any qualifier), same convention as
    // line/column -- what the callee is resolved at.
    int         nameLine{0};
    int         nameColumn{0};
};

// One user type named at a declaration site (plan.md §6.21 step 2): `T x;`,
// `input p::C c`, `extends Base`, a return type, a typedef's aliased type,
// ... -- once per written type, not per declarator.
struct TypeRefRecord {
    std::string name;       // the type's own identifier (last segment)
    std::string qualifier;  // "pkg", "p::Outer", "$unit", or "" (unqualified)
    int         line{0};    // of `name`, 1-based in `file`
    int         column{0};  // of `name`, 0-based
    std::string file{};     // empty = same as compiled file
    // The name may be a value (plan.md §6.48 S2): a bare name in a `#(...)`
    // or a cast's prefix (`#(W)`, `N'(x)`) -- checked as naming anything.
    bool        maybeValue{false};
};
