#pragma once

#include <lsp/messages.h>
#include "db/symbol_database.h"

// textDocument/codeLens (plan.md §6.64), opt-in (`"codeLens": true` in
// .svlsp.json, D1): above each class of the file that has subclasses,
// "N subclasses"; above each of its methods that one overrides,
// "overridden in N". Counts of 0 get no lens. Reference counts are left
// out (D2). Each lens's command is kShowImplementations with
// [uri, position, locations] -- VS Code's showReferences shape: an editor
// with a handler for it lists them; without one, the server's
// workspace/executeCommand opens the first (window/showDocument).
class CodeLensProvider {
public:
    static constexpr const char* kShowImplementations = "svlsp.showImplementations";
    static lsp::TextDocument_CodeLensResult getLenses(const std::string& path, SymbolDatabase& db);
};
