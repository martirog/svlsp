#include "lsp/symbol_utils.h"
#include <svfront/path_names.h>
#include <svfront/keywords.h>
#include "lsp/sv_builtin_methods.h"
#include <set>
#include <lsp/fileuri.h>
#include <algorithm>
#include <cctype>
#include <cstring>
#include <filesystem>
#include <string_view>
#include <unordered_set>

namespace {
bool isDeclarationLikeKind(const std::string& kind)
{
    return kind == "Module" || kind == "Interface" || kind == "Program" ||
           kind == "Package" || kind == "Class" || kind == "Function" || kind == "Task";
}

bool isIdChar(char c)
{
    return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '$';
}

// Finds [lineStart, lineEnd) for `line` (0-based) in `text`. Returns false
// (bounds left unset) if `text` has fewer than `line + 1` lines.
bool findLineBounds(const std::string& text, unsigned line, size_t& lineStart, size_t& lineEnd)
{
    unsigned curLine = 0;
    lineStart = 0;
    while (curLine < line) {
        size_t nl = text.find('\n', lineStart);
        if (nl == std::string::npos) return false;
        lineStart = nl + 1;
        ++curLine;
    }
    lineEnd = text.find('\n', lineStart);
    if (lineEnd == std::string::npos) lineEnd = text.size();
    return true;
}
} // namespace

lsp::SymbolKind symbolKindFor(const std::string& kind)
{
    if (kind == "Module")    return lsp::SymbolKind::Module;
    if (kind == "Interface") return lsp::SymbolKind::Interface;
    if (kind == "Package")   return lsp::SymbolKind::Package;
    if (kind == "Class")     return lsp::SymbolKind::Class;
    if (kind == "Function")  return lsp::SymbolKind::Function;
    if (kind == "Task")      return lsp::SymbolKind::Method;
    if (kind == "Port")      return lsp::SymbolKind::Field;
    if (kind == "Signal")    return lsp::SymbolKind::Variable;
    if (kind == "Parameter") return lsp::SymbolKind::Constant;
    if (kind == "Macro")     return lsp::SymbolKind::Constant;
    if (kind == "Typedef")     return lsp::SymbolKind::TypeParameter;
    if (kind == "EnumLiteral") return lsp::SymbolKind::EnumMember;
    if (kind == "Member")      return lsp::SymbolKind::Field;
    if (kind == "Genvar")      return lsp::SymbolKind::Variable;
    if (kind == "Block")       return lsp::SymbolKind::Namespace;
    if (kind == "Instance")    return lsp::SymbolKind::Object;
    if (kind == "Modport")     return lsp::SymbolKind::Interface;
    if (kind == "Clocking")    return lsp::SymbolKind::Event;
    if (kind == "TypeParameter") return lsp::SymbolKind::TypeParameter;
    if (kind == "Covergroup")    return lsp::SymbolKind::Class;
    if (kind == "Constraint")    return lsp::SymbolKind::Property;
    if (kind == "Coverpoint" || kind == "Cross") return lsp::SymbolKind::Field; // §6.72
    if (kind == "Sequence" || kind == "Property" || kind == "Let")
        return lsp::SymbolKind::Function;
    if (kind == "Checker")       return lsp::SymbolKind::Module;
    return lsp::SymbolKind::Variable;
}

lsp::CompletionItemKind completionKindFor(const std::string& kind)
{
    if (kind == "Module")    return lsp::CompletionItemKind::Module;
    if (kind == "Interface") return lsp::CompletionItemKind::Interface;
    if (kind == "Package")   return lsp::CompletionItemKind::Module;
    if (kind == "Class")     return lsp::CompletionItemKind::Class;
    if (kind == "Function")  return lsp::CompletionItemKind::Function;
    if (kind == "Task")      return lsp::CompletionItemKind::Function;
    if (kind == "Port")      return lsp::CompletionItemKind::Field;
    if (kind == "Signal")    return lsp::CompletionItemKind::Variable;
    if (kind == "Parameter") return lsp::CompletionItemKind::Constant;
    if (kind == "Macro")     return lsp::CompletionItemKind::Keyword;
    if (kind == "Typedef")     return lsp::CompletionItemKind::TypeParameter;
    if (kind == "EnumLiteral") return lsp::CompletionItemKind::EnumMember;
    if (kind == "Member")      return lsp::CompletionItemKind::Field;
    if (kind == "Genvar")      return lsp::CompletionItemKind::Variable;
    if (kind == "Instance")    return lsp::CompletionItemKind::Module;
    if (kind == "Block")       return lsp::CompletionItemKind::Module;
    if (kind == "Modport")     return lsp::CompletionItemKind::Interface;
    if (kind == "Clocking")    return lsp::CompletionItemKind::Event;
    if (kind == "TypeParameter") return lsp::CompletionItemKind::TypeParameter;
    if (kind == "Covergroup")    return lsp::CompletionItemKind::Class;
    if (kind == "Constraint")    return lsp::CompletionItemKind::Property;
    if (kind == "Coverpoint" || kind == "Cross") return lsp::CompletionItemKind::Field;
    if (kind == "Sequence" || kind == "Property" || kind == "Let")
        return lsp::CompletionItemKind::Function;
    if (kind == "Checker")       return lsp::CompletionItemKind::Module;
    return lsp::CompletionItemKind::Variable;
}

lsp::CompletionItemKind completionKindFor(const SymbolRow& row)
{
    if (isForwardTypedef(row)) {
        if (row.detail == "class")           return lsp::CompletionItemKind::Class;
        if (row.detail == "interface class") return lsp::CompletionItemKind::Interface;
        if (row.detail == "enum")            return lsp::CompletionItemKind::Enum;
        if (row.detail == "struct" || row.detail == "union")
            return lsp::CompletionItemKind::Struct;
    }
    return completionKindFor(row.kind);
}

std::optional<std::pair<size_t, size_t>> escapedSpanAt(const std::string& text, size_t offset)
{
    auto space = [](char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v'; };
    if (offset > text.size()) return std::nullopt;
    // The white-space-free run around `offset`; an escape in it runs to its
    // end, so the first `\` at or before `offset` is the one.
    size_t b = offset;
    while (b > 0 && !space(text[b - 1])) --b;
    size_t start = std::string::npos;
    for (size_t i = b; i <= offset && i < text.size(); ++i)
        if (text[i] == '\\') { start = i; break; }
    if (start == std::string::npos) return std::nullopt;
    size_t end = start + 1;
    while (end < text.size() && !space(text[end])) ++end;
    if (end == start + 1) return std::nullopt;
    if (!svfront::plainEscapedName(std::string_view(text).substr(start, end - start)).empty())
        return std::nullopt;
    return std::pair{start, end};
}

std::string wordAtPosition(const std::string& text, unsigned line, unsigned character)
{
    size_t lineStart, lineEnd;
    if (!findLineBounds(text, line, lineStart, lineEnd)) return "";
    if (lineStart + character > lineEnd) return "";
    const size_t pos = lineStart + character;
    if (auto esc = escapedSpanAt(text, pos)) return text.substr(esc->first, esc->second - esc->first);

    size_t start = pos;
    while (start > lineStart && isIdChar(text[start - 1])) --start;
    size_t end = pos;
    while (end < lineEnd && isIdChar(text[end])) ++end;

    return (start < end) ? text.substr(start, end - start) : "";
}

std::string wordBeforePosition(const std::string& text, unsigned line, unsigned character)
{
    size_t lineStart, lineEnd;
    if (!findLineBounds(text, line, lineStart, lineEnd)) return "";
    if (lineStart + character > lineEnd) return "";
    const size_t pos = lineStart + character;

    size_t start = pos;
    while (start > lineStart && isIdChar(text[start - 1])) --start;
    return text.substr(start, pos - start);
}

lsp::Range makeRange(int line1, int col0, int nameLen)
{
    const auto l = static_cast<unsigned>(line1 - 1);
    const auto c = static_cast<unsigned>(col0);
    return lsp::Range{{l, c}, {l, c + static_cast<unsigned>(nameLen)}};
}

lsp::DocumentUri pathToUri(const std::string& path)
{
    // Not FileUri::fromPath: it canonicalizes, and a URI must name the file
    // the way the client does to match the one it sent.
    lsp::Uri uri;
    uri.setScheme(lsp::FileUri::Scheme);
    uri.setAuthority({});
    uri.setPath(std::filesystem::absolute(path).string());
    return lsp::DocumentUri{std::move(uri)};
}

lsp::DocumentUri clientUri(const std::string& path)
{
    return pathToUri(svfront::pathnames::toClient(std::filesystem::absolute(path).string()));
}

const SymbolRow* pickBestSymbol(const std::vector<SymbolRow>& rows, const std::string& curPath)
{
    // A forward typedef only when nothing else has the name.
    for (const auto& r : rows)
        if (r.filePath == curPath && !isForwardTypedef(r)) return &r;

    for (const auto& r : rows)
        if (isDeclarationLikeKind(r.kind) && !isForwardTypedef(r)) return &r;

    for (const auto& r : rows)
        if (!isForwardTypedef(r)) return &r;

    return &rows.front();
}

namespace {
// Finds the `openCh` matching the `closeCh` at text[closePos], walking left
// with a balance counter (seeded at 1 for the close delimiter already
// known) and a minimal in-string state so a '.'/openCh/closeCh inside a
// string-literal argument (e.g. foo("a.b"), aa["a.b"]) never perturbs the
// count. Returns std::string::npos if no balanced match exists before
// lineStart. Shared by call-paren matching (§6.14) and index-bracket
// matching (§6.15) -- same technique, different delimiter pair.
size_t matchingOpenDelim(const std::string& text, size_t lineStart, size_t closePos,
                          char openCh, char closeCh)
{
    size_t i = closePos;
    int depth = 1;
    bool inString = false;
    while (i > lineStart) {
        char c = text[i - 1];
        if (inString) {
            if (c == '"' && (i - 1 == lineStart || text[i - 2] != '\\')) inString = false;
        } else if (c == '"') {
            inString = true;
        } else if (c == closeCh) {
            ++depth;
        } else if (c == openCh) {
            --depth;
            if (depth == 0) return i - 1;
        }
        --i;
    }
    return std::string::npos;
}
} // namespace

namespace {
// The `A::B` qualifier that ends just before `pos` (whitespace and line
// breaks allowed around each `::`), leftmost first. A segment keeps its
// `#(...)` as written, whitespace collapsed (`C #(X)`, plan.md §6.45 S2). Empty when no `::` precedes `pos`; nullopt when one does but what
// comes before it isn't a qualifier (`f(1)::`, `3::`, a bare `::`).
std::optional<std::vector<std::string>> qualifierBefore(const std::string& text, size_t pos,
                                                        size_t* start = nullptr)
{
    auto skipWs = [&](size_t& k) {
        while (k > 0 && std::isspace(static_cast<unsigned char>(text[k - 1]))) --k;
    };
    // `::` ending at k, not the tail of a longer colon run.
    auto scopeOpAt = [&](size_t k) {
        return k >= 2 && text[k - 1] == ':' && text[k - 2] == ':' && (k < 3 || text[k - 3] != ':');
    };

    size_t i = pos;
    skipWs(i);
    std::vector<std::string> qualifier;
    if (!scopeOpAt(i)) return qualifier;
    while (true) {
        i -= 2; // over the `::`
        skipWs(i);
        size_t written = i; // end of the segment as written, `#(...)` included
        if (i > 0 && text[i - 1] == ')') { // `C#(params)::`
            const size_t open = matchingOpenDelim(text, 0, i - 1, '(', ')');
            if (open == std::string::npos) return std::nullopt;
            i = open;
            skipWs(i);
            if (i == 0 || text[i - 1] != '#') return std::nullopt;
            --i;
            skipWs(i);
        } else {
            written = std::string::npos;
        }
        const size_t segEnd = i;
        while (i > 0 && isIdChar(text[i - 1])) --i;
        if (i == segEnd || std::isdigit(static_cast<unsigned char>(text[i]))) return std::nullopt;
        if (written == std::string::npos) {
            qualifier.push_back(text.substr(i, segEnd - i));
        } else { // `C #( X ,\n Y )` -> `C #(X , Y)`: whitespace collapsed
            std::string seg;
            bool space = false;
            for (size_t k = i; k < written; ++k) {
                const char c = text[k];
                if (std::isspace(static_cast<unsigned char>(c))) { space = !seg.empty(); continue; }
                if (space && seg.back() != '(' && c != ')' && c != ',') seg += ' ';
                space = false;
                seg += c;
            }
            qualifier.push_back(std::move(seg));
        }
        size_t k = i;
        skipWs(k);
        if (!scopeOpAt(k)) break;
        i = k;
    }
    std::reverse(qualifier.begin(), qualifier.end());
    if (start) *start = i;
    return qualifier;
}
} // namespace

std::optional<DotCompletion> dotCompletionContext(
    const std::string& text, unsigned line, unsigned character)
{
    size_t lineStart, lineEnd;
    if (!findLineBounds(text, line, lineStart, lineEnd)) return std::nullopt;
    if (lineStart + character > lineEnd) return std::nullopt;
    const size_t pos = lineStart + character;

    // Same left/right identifier walk as wordAtPosition, to recover the
    // (possibly empty) typed member prefix.
    size_t prefixStart = pos;
    while (prefixStart > lineStart && isIdChar(text[prefixStart - 1])) --prefixStart;
    size_t prefixEnd = pos;
    while (prefixEnd < lineEnd && isIdChar(text[prefixEnd])) ++prefixEnd;
    const std::string prefix =
        (prefixStart < prefixEnd) ? text.substr(prefixStart, prefixEnd - prefixStart) : "";

    // No '.' immediately to the left of the prefix -> not a dot-completion.
    if (prefixStart == lineStart || text[prefixStart - 1] != '.') return std::nullopt;

    // Walk left extracting one chain segment at a time (rightmost first),
    // stopping once a segment isn't immediately preceded by another '.'.
    std::vector<ChainSegment> segments;
    size_t dotPos = prefixStart - 1; // position of the '.' before the next segment

    while (true) {
        if (dotPos == lineStart) return std::nullopt; // bare '.', nothing before it

        const size_t segEnd = dotPos; // exclusive end of this segment's text
        std::string name;
        bool isCall = false;
        int indexDepth = 0;
        size_t segStart;

        if (text[segEnd - 1] == ')') {
            const size_t openParen = matchingOpenDelim(text, lineStart, segEnd - 1, '(', ')');
            if (openParen == std::string::npos || openParen == lineStart) return std::nullopt;
            size_t idEnd = openParen;
            while (idEnd > lineStart && (text[idEnd - 1] == ' ' || text[idEnd - 1] == '\t')) --idEnd;
            size_t idStart = idEnd;
            while (idStart > lineStart && isIdChar(text[idStart - 1])) --idStart;
            if (idStart == idEnd) return std::nullopt; // "(...)" with no name before it
            name = text.substr(idStart, idEnd - idStart);
            isCall = true;
            segStart = idStart;
        } else if (text[segEnd - 1] == ']') {
            // Walk left over one or more consecutive "[...]" groups
            // (arr[i][j] is one segment with indexDepth=2, not two segments
            // -- there's no '.' between the brackets).
            size_t cursor = segEnd;
            while (cursor > lineStart && text[cursor - 1] == ']') {
                const size_t openBracket = matchingOpenDelim(text, lineStart, cursor - 1, '[', ']');
                if (openBracket == std::string::npos || openBracket == lineStart) return std::nullopt;
                ++indexDepth;
                cursor = openBracket;
            }
            size_t idEnd = cursor;
            size_t idStart = idEnd;
            while (idStart > lineStart && isIdChar(text[idStart - 1])) --idStart;
            if (idStart == idEnd) return std::nullopt; // "[...]" with no name before it
            name = text.substr(idStart, idEnd - idStart);
            segStart = idStart;
        } else if (isIdChar(text[segEnd - 1])) {
            segStart = segEnd;
            while (segStart > lineStart && isIdChar(text[segStart - 1])) --segStart;
            name = text.substr(segStart, segEnd - segStart);
        } else {
            return std::nullopt; // nothing identifier/call/index-like before the dot
        }

        segments.push_back({std::move(name), isCall, indexDepth});

        if (segStart == lineStart || text[segStart - 1] != '.') { // segment 0 reached
            // `uvm_factory::get().`, `pkg::cfg.` (plan.md §6.44 S4).
            auto qualifier = qualifierBefore(text, segStart);
            if (!qualifier) return std::nullopt;
            segments.back().qualifier = std::move(*qualifier);
            break;
        }
        dotPos = segStart - 1;
    }

    std::reverse(segments.begin(), segments.end());
    return DotCompletion{std::move(segments), prefix};
}

std::optional<ScopeCompletion> scopeCompletionContext(
    const std::string& text, unsigned line, unsigned character)
{
    const auto cursor = offsetForPosition(text, line, character);
    if (!cursor) return std::nullopt;

    size_t i = *cursor;
    while (i > 0 && isIdChar(text[i - 1])) --i;
    std::string prefix = text.substr(i, *cursor - i);

    size_t start = 0;
    auto qualifier = qualifierBefore(text, i, &start);
    if (!qualifier || qualifier->empty()) return std::nullopt;
    return ScopeCompletion{std::move(*qualifier), std::move(prefix),
                           outOfBlockKeywordBefore(text, start)};
}

std::string outOfBlockKeywordBefore(const std::string& text, size_t pos)
{
    auto skipWs = [&](size_t& k) {
        while (k > 0 && std::isspace(static_cast<unsigned char>(text[k - 1]))) --k;
    };
    size_t i = pos;
    // A return type is a few tokens at most (`logic signed [7:0]`,
    // `pkg::C#(T)::t`, `automatic`); anything longer isn't a header.
    for (int tokens = 0; tokens < 16; ++tokens) {
        skipWs(i);
        if (i == 0) return "";
        const char c = text[i - 1];
        if (c == ']') { // packed dimensions
            const size_t open = matchingOpenDelim(text, 0, i - 1, '[', ']');
            if (open == std::string::npos) return "";
            i = open;
        } else if (c == ')') { // a return type's `#(...)`
            const size_t open = matchingOpenDelim(text, 0, i - 1, '(', ')');
            if (open == std::string::npos) return "";
            i = open;
            skipWs(i);
            if (i == 0 || text[i - 1] != '#') return "";
            --i;
        } else if (c == ':') { // a qualified return type, `pkg::t`
            if (i < 2 || text[i - 2] != ':') return "";
            i -= 2;
        } else if (isIdChar(c)) {
            const size_t end = i;
            while (i > 0 && isIdChar(text[i - 1])) --i;
            const std::string word = text.substr(i, end - i);
            if (word == "function" || word == "task") return word;
        } else {
            return "";
        }
    }
    return "";
}

std::vector<TextOccurrence> findIdentifierOccurrences(
    const std::string& text, const std::string& name)
{
    std::vector<TextOccurrence> result;
    if (name.empty()) return result;

    bool inBlockComment = false;
    int lineNo = 0;
    size_t pos = 0;
    while (pos <= text.size()) {
        size_t eol = text.find('\n', pos);
        const size_t lineEnd = (eol == std::string::npos) ? text.size() : eol;

        for (size_t i = pos; i < lineEnd; ) {
            if (inBlockComment) {
                size_t end = text.find("*/", i);
                if (end == std::string::npos || end >= lineEnd) { i = lineEnd; break; }
                inBlockComment = false;
                i = end + 2;
                continue;
            }
            if (i + 1 < lineEnd && text[i] == '/' && text[i + 1] == '*') {
                inBlockComment = true;
                i += 2;
                continue;
            }
            if (i + 1 < lineEnd && text[i] == '/' && text[i + 1] == '/')
                break; // rest of the line is a line comment
            if (text[i] == '"') {
                ++i;
                while (i < lineEnd && text[i] != '"') {
                    if (text[i] == '\\' && i + 1 < lineEnd) i += 2;
                    else ++i;
                }
                if (i < lineEnd) ++i; // closing quote
                continue;
            }
            if (text[i] == '\\') {
                // An escaped identifier, to white space (LRM 5.6.1): `\cpu3`
                // is cpu3, found where its record is (after the `\`);
                // `\a+b` is a name as written.
                const size_t start = i;
                while (i < lineEnd && !std::isspace(static_cast<unsigned char>(text[i]))) ++i;
                const std::string_view esc(text.data() + start, i - start);
                const std::string_view plain = svfront::plainEscapedName(esc);
                if (!plain.empty() ? plain == name : esc == name)
                    result.push_back({lineNo, static_cast<int>(start - pos + (plain.empty() ? 0 : 1))});
                continue;
            }
            if (isIdChar(text[i]) && !std::isdigit(static_cast<unsigned char>(text[i]))) {
                size_t start = i;
                while (i < lineEnd && isIdChar(text[i])) ++i;
                if (i - start == name.size() && text.compare(start, i - start, name) == 0)
                    result.push_back({lineNo, static_cast<int>(start - pos)});
                continue;
            }
            ++i;
        }

        if (eol == std::string::npos) break;
        pos = eol + 1;
        ++lineNo;
    }
    return result;
}

lsp::Position positionForOffset(const std::string& text, size_t offset)
{
    offset = std::min(offset, text.size());
    unsigned line = 0;
    size_t lineStart = 0;
    for (size_t i = 0; i < offset; ++i) {
        if (text[i] == '\n') { ++line; lineStart = i + 1; }
    }
    return lsp::Position{line, static_cast<unsigned>(offset - lineStart)};
}

std::optional<size_t> offsetForPosition(const std::string& text, unsigned line,
                                        unsigned character)
{
    size_t offset = 0;
    for (unsigned cur = 0; cur < line; ++cur) {
        const size_t nl = text.find('\n', offset);
        if (nl == std::string::npos) return std::nullopt;
        offset = nl + 1;
    }
    offset += character;
    return offset <= text.size() ? std::optional<size_t>(offset) : std::nullopt;
}

namespace {
// Position of the next single ':' layer separator at or after `from`,
// skipping every "::" (a `pkg::`/`Outer::` qualifier inside one layer's
// type name, plan.md §6.30 step A). npos if there is none.
size_t nextLayerSeparator(const std::string& detail, size_t from)
{
    for (size_t i = from; i < detail.size(); ++i) {
        if (detail[i] != ':') continue;
        if (i + 1 < detail.size() && detail[i + 1] == ':') { ++i; continue; }
        return i;
    }
    return std::string::npos;
}

} // namespace

// A container/element detail string is a ':'-delimited list of layers,
// outermost first (plan.md §6.15 -- see containerDimensionTags() in
// src/compiler/sv_tree_walker.cpp for how it's built). Splits on single
// ':' only; a qualified type name's "::" stays inside its layer.
std::vector<std::string> splitLayers(const std::string& detail)
{
    std::vector<std::string> layers;
    size_t start = 0;
    while (start <= detail.size()) {
        size_t colon = nextLayerSeparator(detail, start);
        if (colon == std::string::npos) {
            layers.push_back(detail.substr(start));
            break;
        }
        layers.push_back(detail.substr(start, colon - start));
        start = colon + 1;
    }
    return layers;
}

bool isContainerDimensionTag(const std::string& layer)
{
    return layer == CONTAINER_QUEUE || layer == CONTAINER_ASSOC ||
           layer == CONTAINER_DYNAMIC_ARRAY || layer == CONTAINER_FIXED_ARRAY;
}

std::string firstTypeLayer(const std::string& detail)
{
    const size_t colon = nextLayerSeparator(detail, 0);
    return colon == std::string::npos ? detail : detail.substr(0, colon);
}

bool isBuiltinType(const std::string& typeText)
{
    const std::string first = firstTypeLayer(typeText);
    if (first.empty()) return false;
    if (first[0] == '$' || !builtinMethodsFor(first).empty()) return true;
    size_t end = 0;
    while (end < first.size() && isIdChar(first[end])) ++end;
    static const std::set<std::string, std::less<>> kTypes = {
        "bit",  "logic",     "reg",      "int",      "integer", "byte",   "shortint",
        "longint", "real",   "shortreal", "realtime", "time",   "chandle", "string",
        "event", "void",     "signed",   "unsigned", "wire",    "tri"};
    return kTypes.count(std::string_view(first).substr(0, end)) > 0;
}

std::string peelDimensionLayers(const std::string& detail, int depth)
{
    if (depth <= 0) return detail;
    std::vector<std::string> layers = splitLayers(detail);
    int dimCount = 0;
    while (dimCount < static_cast<int>(layers.size()) && isContainerDimensionTag(layers[dimCount]))
        ++dimCount;
    if (depth > dimCount) return "";

    std::string result;
    for (size_t i = static_cast<size_t>(depth); i < layers.size(); ++i) {
        if (i > static_cast<size_t>(depth)) result += ':';
        result += layers[i];
    }
    return result;
}

std::string portValueType(const std::string& detail)
{
    const auto sep = detail.find(PARAM_DEFAULT_VALUE_SEP);
    std::string type = detail.substr(0, sep);
    std::string suffix = sep == std::string::npos ? "" : detail.substr(sep + 1);

    auto trim = [](std::string& t) {
        const auto b = t.find_first_not_of(' ');
        const auto e = t.find_last_not_of(' ');
        t = b == std::string::npos ? "" : t.substr(b, e - b + 1);
    };
    // Leading direction words: input/output/inout/ref, `const ref` (with or
    // without the space the token text may have kept), `var`.
    for (bool stripped = true; stripped;) {
        stripped = false;
        trim(type);
        for (const char* word : {"input", "output", "inout", "constref", "const", "ref", "var"}) {
            const size_t n = std::strlen(word);
            if (type.compare(0, n, word) == 0 && (type.size() == n || type[n] == ' ')) {
                type.erase(0, n);
                stripped = true;
                break;
            }
        }
    }
    // `C #(T)` -> C; a packed dimension (`bit [7:0]`) can't be a class.
    if (const auto cut = type.find_first_of("#["); cut != std::string::npos) type.erase(cut);
    trim(type);
    if (type == "string") type = CONTAINER_STRING;
    if (type == "event")  type = CONTAINER_EVENT;

    std::vector<std::string> layers;
    static const char* const kBuiltinIndexTypes[] = {
        "string", "int", "integer", "byte", "shortint", "longint", "bit", "logic", "reg"};
    for (size_t i = 0; i < suffix.size() && suffix[i] == '[';) {
        size_t depth = 0, j = i;
        for (; j < suffix.size(); ++j) {
            if (suffix[j] == '[') ++depth;
            else if (suffix[j] == ']' && --depth == 0) break;
        }
        if (j == suffix.size()) break; // unbalanced -- not a dimension list
        std::string inner = suffix.substr(i + 1, j - i - 1);
        trim(inner);
        std::string tag = CONTAINER_FIXED_ARRAY;
        if (inner.empty())                 tag = CONTAINER_DYNAMIC_ARRAY;
        else if (inner.front() == '$')     tag = CONTAINER_QUEUE;
        else if (inner == "*")             tag = CONTAINER_ASSOC;
        else
            for (const char* kw : kBuiltinIndexTypes) {
                const size_t n = std::strlen(kw);
                if (inner.compare(0, n, kw) == 0 &&
                    (inner.size() == n || !isIdChar(inner[n]))) {
                    tag = CONTAINER_ASSOC;
                    break;
                }
            }
        layers.push_back(tag);
        i = j + 1;
        while (i < suffix.size() && suffix[i] == ' ') ++i;
    }
    if (!type.empty()) layers.push_back(type);

    std::string result;
    for (size_t i = 0; i < layers.size(); ++i) {
        if (i) result += ':';
        result += layers[i];
    }
    return result;
}

std::string displayScope(const std::string& scope)
{
    std::string out;
    for (size_t start = 0; start <= scope.size();) {
        size_t sep = scope.find("::", start);
        if (sep == std::string::npos) sep = scope.size();
        if (sep > start && scope[start] != '@')
            out += (out.empty() ? "" : "::") + scope.substr(start, sep - start);
        start = sep + 2;
    }
    return out;
}

namespace {
// `detail` without a leading `signed`/`unsigned` keyword, "" if it has none.
std::string_view signingOf(std::string_view detail)
{
    for (std::string_view kw : {"signed", "unsigned"})
        if (detail.substr(0, kw.size()) == kw &&
            (detail.size() == kw.size() || detail[kw.size()] == '['))
            return kw;
    return {};
}
} // namespace

bool isImplicitReturnType(const SymbolRow& row)
{
    if (row.kind != "Function" || row.name == "new") return false;
    return row.detail.empty() || row.detail[0] == '[' || !signingOf(row.detail).empty();
}

std::string implicitReturnType(const std::string& detail)
{
    const std::string_view signing = signingOf(detail);
    const std::string dims = detail.substr(signing.size());
    std::string out = "logic";
    if (!signing.empty()) out += " " + std::string(signing);
    if (!dims.empty()) out += " " + dims;
    return out;
}

std::string displayDetail(const SymbolRow& row)
{
    if (isImplicitReturnType(row)) return implicitReturnType(row.detail); // §6.73 S1
    if (row.kind != "Port") return row.detail;
    std::string d = row.detail;
    d.erase(std::remove(d.begin(), d.end(), PARAM_DEFAULT_VALUE_SEP), d.end());
    return d;
}

std::string portLabel(const SymbolRow& port)
{
    const auto sep = port.detail.find(PARAM_DEFAULT_VALUE_SEP);
    const std::string prefix = sep == std::string::npos ? port.detail : port.detail.substr(0, sep);
    const std::string suffix = sep == std::string::npos ? "" : port.detail.substr(sep + 1);
    std::string label = prefix.empty() ? port.name : prefix + " " + port.name;
    label += suffix;
    return label;
}

CallableSignature callableSignature(const SymbolRow& row, const std::vector<SymbolRow>& ports)
{
    CallableSignature sig;
    sig.name   = row.name;
    sig.isTask = row.kind == "Task";
    if (!sig.isTask && row.name != "new") sig.ret = displayDetail(row);
    sig.params.reserve(ports.size());
    for (const auto& p : ports) sig.params.push_back(portLabel(p));
    return sig;
}

std::string paramList(const CallableSignature& sig)
{
    std::string out = "(";
    for (size_t i = 0; i < sig.params.size(); ++i) out += (i ? ", " : "") + sig.params[i];
    return out + ")";
}

namespace {
std::string signatureHead(const CallableSignature& sig, bool taskKeyword)
{
    if (sig.isTask) return (taskKeyword ? "task " : "") + sig.name;
    return sig.ret.empty() ? sig.name : sig.ret + " " + sig.name;
}
} // namespace

std::string signatureLine(const CallableSignature& sig, bool taskKeyword)
{
    return signatureHead(sig, taskKeyword) + paramList(sig);
}

std::string signatureBlock(const CallableSignature& sig)
{
    std::string out = signatureHead(sig, /*taskKeyword=*/true) + "(";
    for (size_t i = 0; i < sig.params.size(); ++i)
        out += "\n    " + sig.params[i] + (i + 1 < sig.params.size() ? "," : "");
    return out + ")";
}

// True if the '(' at `parenPos` opens a named port connection ("
// .portName(" -- ubiquitous in real SV instantiations), i.e. an identifier
// immediately precedes it and a '.' that starts a fresh argument (preceded
// by '(' or ',', or the start of text) immediately precedes *that*. Without
// this check, a cursor positioned to type the connected signal (right after
// ".a(") would make findEnclosingParen stop at *this* paren instead of
// continuing out to the instantiation's own -- which is what active-
// parameter tracking below actually needs. Deliberately narrower than
// "any identifier followed by '('", so a genuine dotted method call like
// `obj.get_val(` -- where an identifier, not '(' or ',', precedes the '.'
// -- is correctly left alone (and simply fails to resolve later, since no
// per-parameter data exists for arbitrary calls; see this file's own header
// comment).
bool isNamedConnectionParen(const std::string& text, size_t parenPos)
{
    auto skipWsBack = [&](size_t& i) {
        while (i > 0 && std::isspace(static_cast<unsigned char>(text[i - 1]))) --i;
    };

    size_t i = parenPos;
    skipWsBack(i);
    size_t idEnd = i;
    while (i > 0 && isIdChar(text[i - 1])) --i;
    if (i == idEnd) return false; // no identifier immediately before '('

    skipWsBack(i);
    if (i == 0 || text[i - 1] != '.') return false;
    --i; // consume the '.'
    skipWsBack(i);
    return i == 0 || text[i - 1] == '(' || text[i - 1] == ',';
}

// The enclosing `(` of the argument list `offset` sits inside, found by
// walking backward with a paren-depth counter -- skipping past a named port
// connection's own parens (see isNamedConnectionParen) rather than stopping
// there, since those belong to the *same* argument list, not a nested one.
// A simple lexical scan -- deliberately not comment/string-aware (unlike
// findIdentifierOccurrences), since a comment or string literal inside a
// port-connection list is rare enough for this feature that the added
// complexity wasn't justified; see this file's own header comment for the
// feature's overall disclosed scope.
std::optional<size_t> findEnclosingParen(const std::string& text, size_t offset)
{
    int depth = 0;
    for (size_t i = offset; i-- > 0; ) {
        char c = text[i];
        if (c == ')') {
            ++depth;
        } else if (c == '(') {
            if (depth == 0) {
                if (isNamedConnectionParen(text, i)) continue;
                return i;
            }
            --depth;
        }
    }
    return std::nullopt;
}

// `text` with every comment and string-literal body replaced by spaces
// (newlines and the quotes themselves kept), so offsets are unchanged. All
// scanning runs on this copy: a comment between `)` and an instance name, or
// a '.'/'(' inside a string, can't derail it, and a cursor inside a comment
// or string resolves to nothing (handoff "wordAtPosition resolves symbols
// inside comments/strings").
namespace {

// One pass of the comment/string scanner over text[0, limit): blanks what it
// scans into `out` when given, and returns whether it ended inside a
// comment or string. A pair (`//`, `/*`, `*/`, an escape) straddling
// `limit` is scanned whole.
bool scanCommentsAndStrings(const std::string& text, size_t limit, std::string* out)
{
    enum { Code, Line, Block, Str } state = Code;
    auto blank = [&](size_t i) { if (out) (*out)[i] = ' '; };
    for (size_t i = 0; i < limit && i < text.size(); ++i) {
        const char c = text[i];
        const char next = i + 1 < text.size() ? text[i + 1] : '\0';
        switch (state) {
        case Code:
            if (c == '/' && next == '/') { state = Line;  blank(i); blank(i + 1); ++i; }
            else if (c == '/' && next == '*') { state = Block; blank(i); blank(i + 1); ++i; }
            else if (c == '"') state = Str;
            break;
        case Line:
            if (c == '\n') state = Code; else blank(i);
            break;
        case Block:
            if (c == '*' && next == '/') { state = Code; blank(i); blank(i + 1); ++i; }
            else if (c != '\n') blank(i);
            break;
        case Str:
            if (c == '\\' && next != '\n' && next != '\0') { blank(i); blank(i + 1); ++i; }
            else if (c == '"' || c == '\n') state = Code;
            else blank(i);
            break;
        }
    }
    return state != Code;
}

} // namespace

std::string blankCommentsAndStrings(const std::string& text)
{
    std::string out = text;
    scanCommentsAndStrings(text, text.size(), &out);
    return out;
}

bool insideCommentOrString(const std::string& text, size_t offset)
{
    return scanCommentsAndStrings(text, offset, nullptr);
}

std::string symbolDoc(SymbolDatabase& db, const SymbolRow& row)
{
    std::string doc = db.docFor(row);
    // Only a class method has a prototype/body pair; at top level ("")
    // this would scan every top-level symbol.
    if (!doc.empty() || row.scope.empty() || (row.kind != "Function" && row.kind != "Task"))
        return doc;
    for (const auto& other : db.findSymbolsInScope(row.scope)) {
        if (other.name != row.name || other.kind != row.kind) continue;
        if (other.filePath == row.filePath && other.line == row.line && other.col == row.col)
            continue;
        if (doc = db.docFor(other); !doc.empty()) return doc;
    }
    return "";
}

std::string docMarkdown(const std::string& doc)
{
    std::string out;
    for (size_t i = 0; i < doc.size(); ++i) {
        if (doc[i] == '\n' && i > 0 && doc[i - 1] != '\n' && i + 1 < doc.size() &&
            doc[i + 1] != '\n')
            out += "  ";
        out += doc[i];
    }
    return out;
}

std::vector<std::string> viewMemberNames(const std::string& detail)
{
    std::vector<std::string> names;
    for (size_t start = 0; start < detail.size();) {
        size_t end = detail.find(", ", start);
        if (end == std::string::npos) end = detail.size();
        const std::string entry = detail.substr(start, end - start);
        const size_t sp = entry.rfind(' ');
        names.push_back(sp == std::string::npos ? entry : entry.substr(sp + 1));
        start = end + 2;
    }
    return names;
}
