#include "call_hierarchy.h"
#include "lsp/cancellation.h"
#include <svfront/path_names.h>
#include "lsp/macro_resolution.h"
#include "lsp/references.h"
#include "lsp/sv_keywords.h"
#include "lsp/symbol_resolution.h"
#include "lsp/symbol_utils.h"
#include <algorithm>
#include <cctype>
#include <map>
#include <set>
#include <tuple>
#include <unordered_set>

namespace {

bool isCallableRow(const SymbolRow& r) { return r.kind == "Function" || r.kind == "Task"; }

bool isIdChar(char c)
{
    return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '$';
}

using DeclKey = std::tuple<std::string, int, int>;
DeclKey keyOf(const SymbolRow& r) { return {r.filePath, r.line, r.col}; }

bool isClassScope(SymbolDatabase& db, const std::string& scope)
{
    if (scope.empty()) return false;
    const auto sep = scope.rfind("::");
    const std::string name = sep == std::string::npos ? scope : scope.substr(sep + 2);
    for (const auto& r : db.findSymbolsByName(name))
        if (r.kind == "Class" && (r.scope.empty() ? r.name : r.scope + "::" + r.name) == scope)
            return true;
    return false;
}

lsp::SymbolKind kindOf(SymbolDatabase& db, const SymbolRow& r)
{
    if (r.kind == "Module" || r.kind == "Program" || r.kind == "Checker") return lsp::SymbolKind::Module;
    if (r.kind == "Interface") return lsp::SymbolKind::Interface;
    if (r.kind == "Package") return lsp::SymbolKind::Package;
    if (r.kind == "Class") return lsp::SymbolKind::Class;
    if (r.kind == "Block") return lsp::SymbolKind::Namespace;
    if (r.name == "new") return lsp::SymbolKind::Constructor;
    return isClassScope(db, r.scope) ? lsp::SymbolKind::Method : lsp::SymbolKind::Function;
}

lsp::CallHierarchyItem itemOf(SymbolDatabase& db, const SymbolRow& row)
{
    const auto sel = makeRange(row.line, row.col, static_cast<int>(row.name.size()));
    lsp::Range range = sel;
    if (row.endLine > row.line) range.end = lsp::Position{static_cast<lsp::uint>(row.endLine - 1), 0};
    lsp::json::Object data;
    data["path"] = lsp::json::String{row.filePath};
    data["line"] = lsp::json::Integer{row.line};
    data["col"]  = lsp::json::Integer{row.col};
    lsp::CallHierarchyItem item{
        .name           = row.name,
        .kind           = kindOf(db, row),
        .uri            = clientUri(row.filePath),
        .range          = range,
        .selectionRange = sel,
    };
    if (!row.scope.empty()) item.detail = row.scope;
    item.data = lsp::json::Value{std::move(data)};
    return item;
}

// The row an item names: by its data, else by its uri and selection range.
std::optional<SymbolRow> rowOfItem(SymbolDatabase& db, const lsp::CallHierarchyItem& item)
{
    std::string path = svfront::pathnames::fromClient(std::string{item.uri.path()});
    int line = static_cast<int>(item.selectionRange.start.line) + 1;
    int col  = static_cast<int>(item.selectionRange.start.character);
    if (item.data && item.data->isObject()) {
        const auto& o = item.data->object();
        const auto* p = o.find("path");
        const auto* l = o.find("line");
        const auto* c = o.find("col");
        if (p && l && c && p->isString() && l->isInteger() && c->isInteger()) {
            path = p->string();
            line = l->integer();
            col  = c->integer();
        }
    }
    for (auto& r : db.findSymbolsByName(item.name))
        if (r.filePath == path && r.line == line && r.col == col) return r;
    return std::nullopt;
}

// 0-based line start offsets of `text`.
std::vector<size_t> lineStarts(const std::string& text)
{
    std::vector<size_t> starts{0};
    for (size_t i = 0; i < text.size(); ++i)
        if (text[i] == '\n') starts.push_back(i + 1);
    return starts;
}

// Whether the identifier at [start, start+len) of `blanked` is a call: the
// next non-blank character is `(`, or it ends a whole statement (`;` next,
// and before it -- past any `a.b.` / `C::` receiver -- a `;`, `)`, or one
// of the keywords a statement can follow).
bool isCallAt(const std::string& blanked, size_t start, size_t len)
{
    size_t i = start + len;
    while (i < blanked.size() && std::isspace(static_cast<unsigned char>(blanked[i]))) ++i;
    if (i >= blanked.size()) return false;
    if (blanked[i] == '(') return true;
    if (blanked[i] != ';') return false;
    // Back past the receiver chain.
    size_t b = start;
    while (b > 0) {
        const char c = blanked[b - 1];
        if (isIdChar(c) || c == '.' || c == ':') --b;
        else break;
    }
    if (b > 0 && blanked[b - 1] == '`') return false; // a macro
    while (b > 0 && std::isspace(static_cast<unsigned char>(blanked[b - 1]))) --b;
    if (b == 0) return false;
    const char prev = blanked[b - 1];
    if (prev == ';' || prev == ')') return true;
    if (!isIdChar(prev)) return false;
    size_t w = b;
    while (w > 0 && isIdChar(blanked[w - 1])) --w;
    static const std::unordered_set<std::string> kStmtKeywords{
        "begin", "else", "fork", "join", "join_any", "join_none", "do", "initial", "final",
        "always", "always_comb", "always_ff", "always_latch", "forever"};
    return kStmtKeywords.count(blanked.substr(w, b - w)) > 0;
}

// The innermost callable row of `scopes` holding (1-based line, col), else
// the innermost non-block scope row.
const SymbolRow* callerAt(const std::vector<SymbolRow>& scopes, int line, int col)
{
    const SymbolRow* bestCallable = nullptr;
    const SymbolRow* bestUnit = nullptr;
    auto contains = [&](const SymbolRow& r) {
        const bool starts = r.line < line || (r.line == line && r.col <= col);
        return starts && r.endLine >= line;
    };
    auto inner = [](const SymbolRow* a, const SymbolRow& b) {
        return !a || std::tie(b.line, b.col) > std::tie(a->line, a->col);
    };
    for (const auto& r : scopes) {
        if (!contains(r)) continue;
        if (isCallableRow(r)) {
            if (inner(bestCallable, r)) bestCallable = &r;
        } else if (r.kind != "Block") {
            if (inner(bestUnit, r)) bestUnit = &r;
        }
    }
    return bestCallable ? bestCallable : bestUnit;
}

} // namespace

lsp::TextDocument_PrepareCallHierarchyResult CallHierarchyProvider::prepare(
    const lsp::CallHierarchyPrepareParams& params, SymbolDatabase& db, const std::string& docText)
{
    const auto r = resolveSymbolAt(db, std::string{params.textDocument.uri.path()}, docText,
                                   params.position.line, params.position.character);
    if (!r || !isCallableRow(r->row)) return nullptr;
    return lsp::Array<lsp::CallHierarchyItem>{itemOf(db, r->row)};
}

lsp::CallHierarchy_IncomingCallsResult CallHierarchyProvider::incoming(
    const lsp::CallHierarchyIncomingCallsParams& params, SymbolDatabase& db,
    const TextFor& textFor)
{
    const auto row = rowOfItem(db, params.item);
    if (!row || !isCallableRow(*row)) return nullptr;
    const auto declText = textFor(row->filePath);
    if (!declText) return nullptr;

    // Each file's text, blanked text, line starts and scope rows, read once.
    struct FileInfo {
        std::string blanked;
        std::vector<size_t> starts;
        std::vector<SymbolRow> scopes;
    };
    std::map<std::string, FileInfo> files;
    // Each text read once: the search reads every file, the grouping below
    // the ones with hits.
    std::map<std::string, std::optional<std::string>> texts{{row->filePath, declText}};
    auto textCache = [&](const std::string& path) -> std::optional<std::string> {
        auto it = texts.find(path);
        if (it == texts.end()) it = texts.emplace(path, textFor(path)).first;
        return it->second;
    };
    std::string name;
    const auto occurrences = ReferencesProvider::findOccurrences(
        db, row->filePath, static_cast<unsigned>(row->line - 1), static_cast<unsigned>(row->col),
        *declText, textCache, &name, /*includeLibraries=*/true);
    if (!occurrences) return nullptr;

    std::map<DeclKey, size_t> index;
    lsp::Array<lsp::CallHierarchyIncomingCall> calls;
    for (const auto& occ : *occurrences) {
        cancellation::throwIfRequested(); // plan.md §6.76 S5
        if (occ.isDeclaration) continue;
        auto it = files.find(occ.path);
        if (it == files.end()) {
            const auto text = textCache(occ.path);
            if (!text) continue;
            FileInfo fi{blankCommentsAndStrings(*text), {}, db.scopeRowsOfFile(occ.path)};
            fi.starts = lineStarts(fi.blanked);
            it = files.emplace(occ.path, std::move(fi)).first;
        }
        const auto& fi = it->second;
        if (static_cast<size_t>(occ.line) >= fi.starts.size()) continue;
        const size_t offset = fi.starts[occ.line] + static_cast<size_t>(occ.character);
        if (!isCallAt(fi.blanked, offset, name.size())) continue;
        const SymbolRow* caller = callerAt(fi.scopes, occ.line + 1, occ.character);
        if (!caller) continue;
        const auto range = makeRange(occ.line + 1, occ.character, static_cast<int>(name.size()));
        auto [pos, fresh] = index.emplace(keyOf(*caller), calls.size());
        if (fresh)
            calls.push_back(lsp::CallHierarchyIncomingCall{.from = itemOf(db, *caller), .fromRanges = {}});
        calls[pos->second].fromRanges.push_back(range);
    }
    return calls;
}

lsp::CallHierarchy_OutgoingCallsResult CallHierarchyProvider::outgoing(
    const lsp::CallHierarchyOutgoingCallsParams& params, SymbolDatabase& db,
    const TextFor& textFor)
{
    auto row = rowOfItem(db, params.item);
    if (!row || !isCallableRow(*row)) return nullptr;
    // A prototype's body: the same-named Function/Task with a span in its scope.
    if (row->endLine == 0)
        for (auto& r : db.findSymbolsInScope(row->scope, row->name))
            if (isCallableRow(r) && r.endLine > 0) {
                row = r;
                break;
            }
    if (row->endLine == 0) return lsp::Array<lsp::CallHierarchyOutgoingCall>{};
    const auto text = textFor(row->filePath);
    if (!text) return nullptr;
    const std::string blanked = blankCommentsAndStrings(*text);
    const auto starts = lineStarts(blanked);
    if (static_cast<size_t>(row->line - 1) >= starts.size()) return nullptr;
    const size_t begin = starts[row->line - 1] + static_cast<size_t>(row->col) + row->name.size();
    const size_t end = static_cast<size_t>(row->endLine) < starts.size() ? starts[row->endLine]
                                                                          : blanked.size();

    static const std::unordered_set<std::string> kKeywords = [] {
        std::unordered_set<std::string> s;
        for (const auto& k : SV_KEYWORDS) s.emplace(k.text);
        return s;
    }();

    std::vector<std::pair<unsigned, unsigned>> positions;
    std::vector<size_t> lengths;
    size_t line = static_cast<size_t>(row->line - 1);
    for (size_t i = begin; i < end;) {
        if (!isIdChar(blanked[i]) || (i > 0 && isIdChar(blanked[i - 1]))) {
            ++i;
            continue;
        }
        size_t j = i;
        while (j < end && isIdChar(blanked[j])) ++j;
        const std::string word = blanked.substr(i, j - i);
        const bool skip = std::isdigit(static_cast<unsigned char>(word[0])) || word[0] == '$' ||
                          (i > 0 && (blanked[i - 1] == '`' || blanked[i - 1] == '\'')) ||
                          kKeywords.count(word);
        if (!skip && isCallAt(blanked, i, word.size())) {
            while (line + 1 < starts.size() && starts[line + 1] <= i) ++line;
            positions.emplace_back(static_cast<unsigned>(line), static_cast<unsigned>(i - starts[line]));
            lengths.push_back(word.size());
        }
        i = j;
    }
    const auto resolved = resolveSymbolsAt(db, row->filePath, *text, positions);

    std::map<DeclKey, size_t> index;
    lsp::Array<lsp::CallHierarchyOutgoingCall> calls;
    for (size_t k = 0; k < positions.size(); ++k) {
        const auto& r = resolved[k];
        if (!r || !isCallableRow(r->row)) continue;
        const auto range = makeRange(static_cast<int>(positions[k].first) + 1,
                                     static_cast<int>(positions[k].second),
                                     static_cast<int>(lengths[k]));
        auto [pos, fresh] = index.emplace(keyOf(r->row), calls.size());
        if (fresh)
            calls.push_back(lsp::CallHierarchyOutgoingCall{.to = itemOf(db, r->row), .fromRanges = {}});
        calls[pos->second].fromRanges.push_back(range);
    }
    return calls;
}
