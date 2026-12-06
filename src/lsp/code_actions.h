#pragma once

#include <lsp/messages.h>
#include "db/symbol_database.h"

// textDocument/codeAction (plan.md §6.55): quick fixes for svlsp's own
// diagnostics in the request's context (source "svlsp", `code` the
// diagnostic's id -- a lint rule id or a check's name):
//   - "Silence <id> on this line": `// svlsp-disable-next-line <id>` above
//     it, with the line's indentation; "... in this file":
//     `// svlsp-disable <id>` on the first line (S1);
//   - an unknown type or name ("reference") declared in packages P...:
//     "Import P::name" (`import P::name;` after the enclosing unit's last
//     import, else after its header), "Import P::*" (D2), and "Write
//     P::name" (S2);
//   - missing required arguments ("call"): "Add the missing arguments",
//     appending `.a(), .b()` to a call that binds by name or has none; a
//     positional call gets nothing (S3, D3).
class CodeActionsProvider {
public:
    static lsp::TextDocument_CodeActionResult getCodeActions(const lsp::CodeActionParams& params,
                                                             SymbolDatabase& db,
                                                             const std::string& docText);
};
