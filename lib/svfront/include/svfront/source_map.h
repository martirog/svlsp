#pragma once
#include <string>
#include <utility>
#include <vector>

namespace svfront {

// The preprocessor's source map and the parse's errors (plan.md §6.47 S1):
// what the preprocessor and the parser share, apart from svlsp's records
// (parse_record.h). ParseError lines and columns are in original source
// coordinates once mapped through the SourceLines.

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

struct ParseError {
    int         line;    // 1-based (ANTLR4 convention)
    int         column;  // 0-based
    std::string message;
    std::string file{};  // original source file; empty = same as compiled file
    int         severity{1}; // LSP DiagnosticSeverity: 1 error, 2 warning, 3 information
    // 0-based, end-exclusive end column on `line`; 0 = one character
    // (plan.md §6.35: an `include error covers its directive).
    int         endColumn{0};
    // The diagnostic's id, "" for a syntax error from the parse. A user of
    // the parse sets it to tell its own checks' errors apart. (svlsp: the
    // id a diagnostic is published and suppressed by, plan.md §6.55 S0;
    // the walker's "coverage" / "return" errors carry theirs from the walk
    // -- through the parse worker too -- so the controller stores them
    // under their own source, §6.72 S5. Never stored as a column.)
    std::string code{};
};

// Translates a 1-based compiled line number through the source map.
// Returns the original {file, line}; file is empty when the position belongs
// to the primary compiled file (same-file, no attribution change needed).
inline std::pair<std::string, int> translateLine(int compiledLine,
                                                 const std::vector<SourceLine>& map)
{
    int idx = compiledLine - 1;
    if (idx >= 0 && idx < static_cast<int>(map.size()))
        return {map[idx].file, map[idx].line};
    return {"", compiledLine};
}

// Translates a 0-based column on `compiledLine` (1-based) through that line's
// colShifts, undoing any column drift introduced by mid-line macro expansion
// earlier on the same line. Columns before the first breakpoint, or lines
// with no breakpoints at all, pass through unchanged.
inline int translateColumn(int compiledLine, int compiledCol,
                           const std::vector<SourceLine>& map)
{
    int idx = compiledLine - 1;
    if (idx < 0 || idx >= static_cast<int>(map.size())) return compiledCol;
    int delta = 0;
    for (const auto& shift : map[idx].colShifts) {
        if (compiledCol >= shift.outputCol) delta = shift.delta;
        else break;
    }
    return compiledCol + delta;
}

} // namespace svfront
