#pragma once

#include <lsp/messages.h>

// textDocument/foldingRange (plan.md §6.57), from scanBlocks over the live
// text (D1: no DB). A block folds from its opener's line to the line before
// its closer (`end`, `endmodule`, the next `else/`endif stays visible);
// comments and import runs to their last line. With `lineFoldingOnly` no
// characters are sent.
class FoldingRangesProvider {
public:
    static lsp::TextDocument_FoldingRangeResult getRanges(const std::string& text,
                                                          bool lineFoldingOnly);
};
