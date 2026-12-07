#pragma once

#include <string>
#include <vector>

// The blocks of a SystemVerilog text, from the text alone (plan.md §6.57
// S1-S2): one pass pairing each opener with its closer, so it works while
// the file has syntax errors and lags nothing behind typing. Used by
// folding ranges (and selection ranges, §6.58).
//
// Openers: begin, fork, case/casex/casez/randcase, module, macromodule,
// interface, program, package, class, function, task, covergroup,
// property, sequence, clocking, generate, specify, checker, config,
// primitive, table; `ifdef/`ifndef regions (each `elsif/`else starts a new
// one). Words that open nothing: `extern`/`pure`/`import`/`export`/`with`
// before a function or task, `typedef class`, `virtual interface`,
// `interface class` (the class opens), `disable fork`, `wait fork`, an
// assertion's `property`/`sequence`, `default clocking cb;`. A `define's
// body is skipped. A closer with no matching opener is ignored; one that
// matches an opener below the stack's top closes the openers above it.
struct TextBlock {
    enum class Kind { Block, Conditional, Comment, Imports };
    Kind        kind{Kind::Block};
    std::string opener; // the keyword ("begin", "module", "`ifdef"...), "" for runs
    // 0-based; the end is the closer's start (`end`, `endmodule`, the next
    // `else/`endif, the comment's or the run's last line's end).
    int startLine{0}, startCol{0};
    int endLine{0}, endCol{0};
    // Just past the closer (its keyword and any `: label`), the block's
    // extent for selection.
    int closeEndLine{0}, closeEndCol{0};
};

// Every block of `text`, in no particular order. Comment blocks: a block
// comment over more than one line, a run of 2+ lines holding only a line
// comment. Import runs: 2+ consecutive `import` or `include lines.
std::vector<TextBlock> scanBlocks(const std::string& text);
