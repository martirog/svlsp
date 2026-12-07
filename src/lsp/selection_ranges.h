#pragma once

#include <lsp/messages.h>

// textDocument/selectionRange (plan.md §6.58): for each position, the chain
// lsp-extend-selection walks, innermost first, each range containing the
// one before: the word; the dotted or `::` name (D1); each enclosing
// bracket pair's contents, then the pair; the statement (the previous `;`,
// block keyword or bracket to the next `;`); each enclosing block's body,
// then the block (scanBlocks: begin/end, case, function, class, module,
// `ifdef...); the file. From the live text alone.
class SelectionRangesProvider {
public:
    static lsp::TextDocument_SelectionRangeResult getRanges(const lsp::SelectionRangeParams& params,
                                                            const std::string& text);
};
