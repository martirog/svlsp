#include "folding_ranges.h"
#include "lsp/block_scanner.h"
#include <algorithm>
#include <tuple>

lsp::TextDocument_FoldingRangeResult FoldingRangesProvider::getRanges(const std::string& text,
                                                                     bool lineFoldingOnly)
{
    std::vector<size_t> lineLen;
    {
        size_t start = 0;
        for (size_t i = 0; i <= text.size(); ++i)
            if (i == text.size() || text[i] == '\n') {
                lineLen.push_back(i - start);
                start = i + 1;
            }
    }
    auto blocks = scanBlocks(text);
    std::sort(blocks.begin(), blocks.end(), [](const TextBlock& a, const TextBlock& b) {
        return std::tie(a.startLine, b.endLine) < std::tie(b.startLine, a.endLine);
    });
    lsp::Array<lsp::FoldingRange> out;
    for (const auto& b : blocks) {
        const bool inner = b.kind == TextBlock::Kind::Block || b.kind == TextBlock::Kind::Conditional;
        const int end = inner ? b.endLine - 1 : b.endLine;
        if (end <= b.startLine) continue;
        lsp::FoldingRange r;
        r.startLine = static_cast<lsp::uint>(b.startLine);
        r.endLine   = static_cast<lsp::uint>(end);
        if (!lineFoldingOnly) {
            r.startCharacter = static_cast<lsp::uint>(lineLen[static_cast<size_t>(b.startLine)]);
            r.endCharacter   = static_cast<lsp::uint>(lineLen[static_cast<size_t>(end)]);
        }
        if (b.kind == TextBlock::Kind::Comment) r.kind = lsp::FoldingRangeKind::Comment;
        else if (b.kind == TextBlock::Kind::Imports) r.kind = lsp::FoldingRangeKind::Imports;
        else if (b.kind == TextBlock::Kind::Conditional) r.kind = lsp::FoldingRangeKind::Region;
        out.push_back(std::move(r));
    }
    return out;
}
