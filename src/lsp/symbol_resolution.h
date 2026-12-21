#pragma once
#include "compiler/parse_record.h"
#include "db/symbol_database.h"
#include "lsp/symbol_utils.h"
#include "lsp/sv_builtin_methods.h"
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>
#include <unordered_map>
#include <utility>

// What a class's type parameters stand for in one specialization (plan.md
// §6.44 S6): formal name -> the actual's text, and where to resolve it
// (where it was written). An unbound formal means its default.
struct TypeBinding;
using TypeBindings = std::map<std::string, TypeBinding>;
struct TypeBinding {
    std::string text;
    std::string ctxPath;
    SrcPos      ctxAt;
    // The bindings `text`'s own formals take, when `text` is a default
    // written in terms of other formals (`type C = cmp #(T)`, plan.md
    // §6.45 S1); null when `text` was written where it is resolved.
    std::shared_ptr<const TypeBindings> outer{};
};

// `text` with each whole identifier that is a formal bound in `bindings`
// replaced by its actual's text (plan.md §6.45 S3) -- not inside a string,
// and not after `::` or `.` (`pkg::T`, `x.T` aren't the class's own). Each
// substitution made goes into `used` (formal, actual) once, in order.
std::string substituteFormals(const std::string& text, const TypeBindings& bindings,
                              std::vector<std::pair<std::string, std::string>>* used = nullptr);
// "with T = my_comp, U = int" for substituteFormals' `used`; "" if empty.
std::string bindingsNote(const std::vector<std::pair<std::string, std::string>>& used);

// Scope-aware resolution of the identifier under the cursor to the single
// declaration it refers to (plan.md §6.30 step A). Shared by hover,
// go-to-definition, references and rename (step B), replacing their
// name-only findSymbolsByName + pickBestSymbol lookup.
//
// Shapes, tried in order:
//   1. `A::B::name` -- walk the qualifier (package, class, nested class,
//      `$unit`), then find `name` in that scope (a class scope includes its
//      `extends` ancestors).
//   2. `.name` preceded by '(' or ',' -- a named port / parameter / argument
//      connection: `name` is a Port or Parameter of the instantiated module
//      (or of the called function/task), not a member of anything.
//   3. `recv.name` -- resolve the receiver chain to the row owning its
//      members (see ReceiverType; types are resolved in the context of
//      *their own* declaration, so an imported or `pkg::`-qualified type
//      means what it meant there), then find `name` among them -- for a
//      class, among its and its ancestors' members.
//   4. a bare `name` -- innermost lexical scope first; inside a class, the
//      class's inherited members at the class's own level; then a specific
//      import, then wildcard-imported packages, then other files' top level.
//      A name followed by `::` only matches a Package or Class.
//
// `exact` is false when the qualifier/receiver/name couldn't be understood
// at all (an unknown package, a receiver of unknown type or a container, a
// name nothing visible declares) and the result is the old name-only
// fallback -- kept so those shapes don't regress. When the qualifier or
// receiver *is* understood but has no such member, the result is nullopt
// rather than a guess (plan.md §6.26's own rule).
struct ResolvedSymbol {
    SymbolRow row;
    bool      exact;
    // The bindings in force for the row's own scope, when it was reached
    // through a specialized class (`my_comp::type_id::create`, `req` in a
    // `uvm_driver #(my_item)` subclass; plan.md §6.45 S3); else empty.
    TypeBindings bindings{};
    // Not exact only because the name is used above its declaration in a
    // scope around the use (declare-before-use, a module's signal declared
    // after the `initial` that writes it): the one declaration it can
    // mean, not a guess. Rename takes it (plan.md §6.76 S1).
    bool declaredLater = false;

    // Exact, or declared later: what an edit may act on.
    bool proven() const { return exact || declaredLater; }
};

std::optional<ResolvedSymbol> resolveSymbolAt(SymbolDatabase& db, const std::string& path,
                                              const std::string& text, unsigned line,
                                              unsigned character);

// resolveSymbolAt for many positions in one file, sharing a single
// comment/string-blanked copy of `text` -- references and rename resolve
// every lexical hit of a name. Each position is a 0-based (line,
// character); result[i] is the resolution of positions[i].
std::vector<std::optional<ResolvedSymbol>> resolveSymbolsAt(
    SymbolDatabase& db, const std::string& path, const std::string& text,
    const std::vector<std::pair<unsigned, unsigned>>& positions);

// The Function/Task each of `calls` (all in `path`, whose source is `text`)
// invokes, resolved at the callee name as resolveSymbolsAt resolves it;
// result[i] is calls[i]'s. A `::`-qualified call fails closed unless that
// is exact (plan.md §6.26); an unqualified one nothing visible declares
// falls back to a name-only Function/Task search with a same-file
// tie-break. nullopt also for a call whose name isn't at its recorded
// position in `text` (one expanded from a macro). This is
// CompilationController's CalleeResolver for the missing-argument check
// (plan.md §6.23).
// For each of `refs` (declared type names of one compile unit, whose primary
// file is `path`; a ref's `file` is "" there, else its own path): nullopt
// if a type of that name is visible where it is written, else the warning's
// message (plan.md §6.21 step 3). `refs` must be in the order they are
// written (the walker's). A reference whose name isn't at its recorded
// position in its file's text in `texts` (one a macro expanded to) is not
// checked; a file with no entry skips that test. CompilationController's
// TypeChecker.
std::vector<std::optional<std::string>> checkTypeRefs(
    SymbolDatabase& db, const std::string& path,
    const std::unordered_map<std::string, std::string>& texts,
    const std::vector<TypeRefRecord>& refs);

// Each call's callee, for the missing-argument check: the Function/Task
// `resolveSymbolAt` resolves its name to exactly, else nullopt -- never a
// same-named callable the call can't see (decided 2026-11-03). A call
// whose name isn't at its recorded position (macro-expanded) is nullopt.
// CompilationController's CalleeResolver.
std::vector<std::optional<SymbolRow>> resolveCallees(SymbolDatabase& db, const std::string& path,
                                                     const std::string& text,
                                                     const std::vector<CallRecord>& calls);

// What a dot receiver's value is. `owner` is the row whose qualified scope
// holds its members: a Class (members include its ancestors'), a struct/
// union Typedef or a variable/member declared with an inline struct, an
// Interface/Module/Program (an instance, a virtual interface, an interface
// port, or a design unit named from the top), a named Block, or a Modport /
// Clocking row (its members are those it lists, see viewMembers).
// Otherwise `builtin` is the remaining type text: a container (`$queue:C`),
// a built-in (`$string`, `mailbox`), a type name that resolves to nothing,
// or `$root`.
struct ReceiverType {
    std::optional<SymbolRow> owner;
    std::string              builtin;
    TypeBindings             bindings{}; // owner's, when it is a specialized class
};

// A language-defined member under the cursor (plan.md §6.76 S3): a method
// or member of a built-in type (`q.size`, `s.len`, `mbx.put`, `e.name`)
// from sv_builtin_methods.h, or a class's randomize-family method no
// declaration of the class provides. `typeName` is what it is a member of,
// as written for a reader (`queue`, `string`, `mailbox`, the class name).
struct BuiltinMemberAt {
    const BuiltinMethod* member;
    std::string          typeName;
};
std::optional<BuiltinMemberAt> builtinMemberAt(SymbolDatabase& db, const std::string& path,
                                               const std::string& text, unsigned line,
                                               unsigned character);

// A built-in member's formals, from its table signature
// (`insert(index, item)` -> {index, item}); empty for none.
std::vector<std::string> builtinMemberParams(const BuiltinMethod& member);

// The type of the receiver chain `segments` (dotCompletionContext's) at
// `at` (1-based line) in `path`, whose source is `text` -- what dot
// completion offers members of (plan.md §6.30, "Follow-up: struct,
// interface and hierarchical receivers"). nullopt when a segment resolves
// to nothing. A lone `$root` is {nullopt, "$root"}: its members are the
// top-level design units (topLevelDesignUnits).
std::optional<ReceiverType> resolveReceiverType(SymbolDatabase& db, const std::string& path,
                                                const std::string& text,
                                                const std::vector<ChainSegment>& segments,
                                                SrcPos at);

// plan.md §6.74 S2: where the names at `at` in `path` resolve when it is
// inside a `bind`'s instantiation -- the end of the target module or
// interface (`target`), as if the instance were written there (LRM
// 23.11). nullopt outside a bind, on its target or bound type, or when
// the target is known nowhere.
struct BindTarget {
    std::string path;
    SrcPos      at;
    SymbolRow   target;
};
std::optional<BindTarget> bindTargetAt(SymbolDatabase& db, const std::string& path,
                                       const std::string& text, SrcPos at);

// The scope a `A::B::` qualifier (scopeCompletionContext's) names at `at`
// (1-based line) in `path`, whose source is `text`, as hover/definition
// resolve it (plan.md §6.44 S1): a package's name, a class's qualified
// scope (`isClass`; a nested typedef such as `C::type_id` followed to its
// class), or "" for `$unit`. The first segment is a package if one has that
// name, else a type resolved from the cursor's context (so an imported
// class needs no `pkg::`). nullopt when a segment names nothing.
struct QualifierScope {
    std::string  scope;
    bool         isClass;
    TypeBindings bindings{}; // a class's, from its written `#(...)` (plan.md §6.45 S2)
};
std::optional<QualifierScope> resolveQualifier(SymbolDatabase& db, const std::string& path,
                                               const std::string& text,
                                               const std::vector<std::string>& qualifier, SrcPos at);

// For each class on `classScope`'s `extends` chain (itself first; a
// top-level one may be written `$unit::C`), the bindings in force for the
// members it declares when `classScope` is bound by `bindings` -- what a
// member's formals stand for when reached through it (plan.md §6.45
// leftover, completion item detail). A class with none is left out, so
// the map is empty when nothing on the chain is specialized.
std::map<std::string, TypeBindings> classMemberBindings(SymbolDatabase& db,
                                                        const std::string& path,
                                                        const std::string& text,
                                                        const std::string& classScope,
                                                        const TypeBindings& bindings);

// Every Module/Interface/Program declared at the top level -- what
// `$root.` names.
std::vector<SymbolRow> topLevelDesignUnits(SymbolDatabase& db);

// The rows a Modport / Clocking row exposes: each name its detail lists
// (viewMemberNames), found in the scope the view is declared in, in list
// order; a name with no row there (a modport expression port) is skipped.
std::vector<SymbolRow> viewMembers(SymbolDatabase& db, const SymbolRow& view);

// Identifies `row`'s override family: for a class method (Function/Task
// scoped to a class), the same-named Function/Task declared by the topmost
// `extends` ancestor that declares one (the method itself if no ancestor
// does); for anything else, `row`. Two rows with the same root declaration
// (file, line, column, name -- row ids are per DB, so an attached library's
// collide with the project's) are the same symbol for references and
// rename -- a virtual method, its overrides and calls dispatched to either
// must be renamed together.
SymbolRow overrideFamilyRoot(SymbolDatabase& db, const SymbolRow& row);

// plan.md §6.59: the declaration of `sym`'s type -- its element type past
// any queue / array layers: a class, a typedef (not what it aliases), an
// interface (a virtual interface's), a module (an instance's), or a
// function's return type. A type parameter bound where `sym` was reached
// is its actual. nullopt for a built-in type or a row without a type.
std::optional<SymbolRow> typeDefinitionOf(SymbolDatabase& db, const ResolvedSymbol& sym);

// plan.md §6.52/§6.53. A Class row's direct supertypes: its base, then each
// `implements` interface class (an interface class: each one it extends),
// resolved where the class is declared; an unresolvable one is left out.
std::vector<SymbolRow> classSupertypes(SymbolDatabase& db, const SymbolRow& cls);
// The classes that name `cls` as a direct supertype (`extends` or
// `implements`) and resolve that name to `cls` itself -- not to a
// same-named class in another package. Attached library DBs included.
std::vector<SymbolRow> directSubclasses(SymbolDatabase& db, const SymbolRow& cls);
// directSubclasses, transitively, each class once (cycle-guarded).
std::vector<SymbolRow> allSubclasses(SymbolDatabase& db, const SymbolRow& cls);
