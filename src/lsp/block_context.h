#pragma once
// The block an expression at the cursor belongs to (plan.md §6.49): an
// inline constraint's `with { ... }`, a class's `constraint c { ... }`, an
// array method's or a covergroup bin's `with ( ... )`, or a macro call's
// argument. Text only -- what the names resolve to is completion's job.

#include "compiler/sv_coverage_options.h"
#include "lsp/symbol_utils.h"

#include <functional>
#include <optional>
#include <string>
#include <vector>

struct BlockContext {
    enum class Kind {
        InlineConstraint, // `obj.randomize(...) with [(ids)] { | }` (LRM 18.7)
        Constraint,       // `constraint c { | }`
        ArrayMethod,      // `arr.find[(x)] with ( | )` (LRM 7.12)
        CoverBins,        // `bins b = {...} with ( | )` (LRM 19.5)
        MacroArg,         // `` `m(a, | ) ``
    };
    Kind kind{};
    // InlineConstraint: the object's chain (`req`, `p.cfg`). Empty for a
    // bare `randomize() with` (this: its members are visible anyway) and
    // for `std::randomize(...) with` (`localOnly`: its names are local).
    std::vector<ChainSegment> object{};
    bool localOnly = false;
    // InlineConstraint: a restricted `with (a, b)`'s names, which alone go
    // to the object (LRM 18.7).
    std::vector<std::string> restricted{};
    // ArrayMethod: the array's chain; ArrayMethod and CoverBins: the
    // iterator's name (`item` unless named).
    std::vector<ChainSegment> array{};
    std::string iterator{};
    // MacroArg: the macro's name, the cursor's argument and every
    // argument's text as written (trimmed).
    std::string macro{};
    size_t argIndex = 0;
    std::vector<std::string> args{};
};

// The innermost such block around `offset` in `text`, or nullopt. Reads
// back at most 8 KB and stops at a `begin`, `end`, `function`, `task`,
// `class`, ... keyword outside brackets: one short scan per completion.
std::optional<BlockContext> blockContextAt(const std::string& text, size_t offset);

// The receiver chain of an expression's text (`p.cfg`, `q[i]`), as
// dotCompletionContext reads one; nullopt if it isn't one.
std::optional<std::vector<ChainSegment>> chainOfExpression(const std::string& expr);

// The array methods that take a `with` clause (LRM 7.12).
bool isIteratorArrayMethod(const std::string& name);

// A macro's parameters and body, by name; nullopt when there is none.
struct MacroText {
    std::vector<std::string> params{};
    std::string body{};
};
using MacroLookup = std::function<std::optional<MacroText>(const std::string&)>;

// Which of `macro`'s arguments is randomized with argument `argIndex` as
// its inline constraint block (plan.md §6.49 S2): `G.randomize(...) with
// F` in its body, F being that argument's parameter, gives G's index; a
// call `` `N(..., F, ...) `` in the body is followed into N, up to depth 8.
// `` `uvm_do_with(SEQ_OR_ITEM, CONSTRAINTS) `` -> `` `uvm_do `` ->
// `` `uvm_rand_send `` -> `SEQ_OR_ITEM.randomize() with CONSTRAINTS`: 0.
std::optional<size_t> randomizedArgument(const MacroLookup& lookup, const std::string& macro,
                                         size_t argIndex);

// The covergroup level of `offset` in `text` (plan.md §6.72 S3): inside a
// covergroup's body, COV_COVERGROUP; inside a coverpoint's or cross's
// `{ }` (not a bins value list in it), COV_COVERPOINT / COV_CROSS. nullopt
// outside a covergroup, in its header (up to its first `;`) and in any
// other brace. Text only; reads back to the nearest `covergroup`.
std::optional<CoverageLevel> coverageLevelAt(const std::string& text, size_t offset);
