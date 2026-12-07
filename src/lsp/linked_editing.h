#pragma once

#include <lsp/messages.h>

// textDocument/linkedEditingRange (plan.md §6.62): a block's name and its
// end label edit together -- `class foo` / `endclass : foo`, `begin : blk`
// / `end : blk`, modules, interfaces, programs, packages, functions, tasks,
// fork labels... -- from §6.57's scanBlocks over the live text. At a name
// with no end label, the name alone; a label that doesn't match its name
// (an edit half made) links nothing.
class LinkedEditingProvider {
public:
    static lsp::TextDocument_LinkedEditingRangeResult getRanges(const std::string& text,
                                                                lsp::Position pos);
};
