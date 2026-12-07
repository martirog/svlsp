#pragma once

#include <functional>
#include <lsp/messages.h>
#include <optional>
#include "db/symbol_database.h"

// workspace/willRenameFiles (plan.md §6.66): every `include "name" that
// resolved to a renamed file (or a file under a renamed folder) rewritten
// to name its new place. The new name is written relative to the
// directory the old one resolved through (the old path minus the written
// name: the includer's directory or an include dir), in the same style;
// failing that, relative to the includer's own directory. When neither
// reaches the new place, the site is left alone and a warning names it.
// Filelists and `.svlsp.json` `files` are never edited (D1).
class FileRenameProvider {
public:
    struct Result {
        lsp::WorkspaceEdit       edit;
        std::vector<std::string> warnings;
    };
    // `textOf(path)`: the includer's live text (an open buffer) or its file
    // on disk; nullopt if unreadable.
    static Result willRename(
        const lsp::RenameFilesParams& params, const SymbolDatabase& db,
        const std::function<std::optional<std::string>(const std::string&)>& textOf);
};
