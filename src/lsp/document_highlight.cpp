#include "document_highlight.h"
#include "lsp/references.h"
#include "lsp/symbol_utils.h"

lsp::TextDocument_DocumentHighlightResult DocumentHighlightProvider::getHighlights(
    const lsp::DocumentHighlightParams& params, SymbolDatabase& db, const std::string& docText)
{
    const std::string path{params.textDocument.uri.path()};
    std::string word;
    const auto occurrences = ReferencesProvider::findOccurrences(
        db, path, params.position.line, params.position.character, docText,
        [&](const std::string& p) -> std::optional<std::string> {
            if (p == path) return docText;
            return std::nullopt;
        },
        &word, /*includeLibraries=*/false, /*libraryDeclPath=*/nullptr,
        /*onlyCurrentFile=*/true);
    if (!occurrences || occurrences->empty()) return nullptr;

    lsp::Array<lsp::DocumentHighlight> highlights;
    for (const auto& occ : *occurrences) {
        highlights.push_back(lsp::DocumentHighlight{
            .range = makeRange(occ.line + 1, occ.character, static_cast<int>(word.size())),
            .kind  = occ.isDeclaration ? lsp::DocumentHighlightKind::Write
                                       : lsp::DocumentHighlightKind::Text,
        });
    }
    return highlights;
}
