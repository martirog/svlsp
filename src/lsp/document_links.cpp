#include "document_links.h"
#include "lsp/symbol_utils.h"

lsp::TextDocument_DocumentLinkResult DocumentLinksProvider::getLinks(
    const lsp::DocumentLinkParams& params, SymbolDatabase& db, const std::string& docText)
{
    const auto sites = db.includesWrittenIn(std::string{params.textDocument.uri.path()});
    if (sites.empty()) return nullptr;
    const std::string blanked = blankCommentsAndStrings(docText);

    lsp::Array<lsp::DocumentLink> links;
    size_t lineStart = 0;
    int line = 1;
    for (const auto& [siteLine, target] : sites) {
        while (line < siteLine && lineStart != std::string::npos) {
            lineStart = docText.find('\n', lineStart);
            if (lineStart != std::string::npos) ++lineStart;
            ++line;
        }
        if (lineStart == std::string::npos) break;
        size_t lineEnd = docText.find('\n', lineStart);
        if (lineEnd == std::string::npos) lineEnd = docText.size();
        // The directive outside comments (the blanked text keeps it), then
        // its quoted or <> name in the live text.
        size_t dir = blanked.find("`include", lineStart);
        if (dir == std::string::npos || dir >= lineEnd) continue;
        size_t open = docText.find_first_of("\"<", dir + 8);
        if (open == std::string::npos || open >= lineEnd) continue;
        const char close = docText[open] == '"' ? '"' : '>';
        const size_t end = docText.find(close, open + 1);
        if (end == std::string::npos || end >= lineEnd || end == open + 1) continue;
        lsp::DocumentLink link;
        link.range = makeRange(line, static_cast<int>(open + 1 - lineStart),
                               static_cast<int>(end - open - 1));
        link.target = clientUri(target);
        link.tooltip = target;
        links.push_back(std::move(link));
    }
    if (links.empty()) return nullptr;
    return links;
}
