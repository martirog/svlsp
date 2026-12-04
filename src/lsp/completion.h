#pragma once

#include <lsp/messages.h>
#include "db/symbol_database.h"

// CompletionProvider handles textDocument/completion requests.
class CompletionProvider {
public:
    // `fuzzyEnabled` (plan.md §6.11, default true = today's unchanged
    // behavior): with a typed prefix, true fuzzy-scores/ranks candidates
    // (typo/skip-tolerant subsequence matching); false restores the
    // pre-fuzzy strict-prefix filter, DB order preserved, unranked.
    //
    // `labelDetails` (the client's completionItem.labelDetailsSupport,
    // plan.md §6.46 S3): a function/task item shows its arguments in
    // labelDetails and its return type in detail; without it, detail is
    // the whole signature.
    static lsp::TextDocument_CompletionResult getCompletion(
        const lsp::CompletionParams& params, SymbolDatabase& db, const std::string& docText,
        bool fuzzyEnabled = true, bool labelDetails = true);

    // completionItem/resolve (plan.md §6.31): fills `documentation` from the
    // doc comment of the symbol the item's `data` names (path, line, col,
    // kind, scope -- set by getCompletion on every DB-symbol item). An item
    // without `data` (a keyword, a built-in method) or without a doc comes
    // back unchanged. A Function/Task item's detail becomes its signature
    // line (plan.md §6.46 S3), with `data.bindings` (formal -> actual)
    // substituted.
    static lsp::CompletionItem resolve(lsp::CompletionItem item, SymbolDatabase& db);
};
