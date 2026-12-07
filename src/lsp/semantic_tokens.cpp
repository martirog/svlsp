#include "semantic_tokens.h"
#include "lsp/symbol_utils.h"
#include <cctype>
#include <unordered_map>
#include <unordered_set>

namespace {

enum Type : unsigned {
    Namespace, Class, TypeT, Enum, EnumMember, ParameterT, Variable, Property, FunctionT,
    Method, Macro, ModuleT, TypeParameterT
};

bool identStart(char c) { return std::isalpha(static_cast<unsigned char>(c)) || c == '_'; }
bool identChar(char c)
{
    return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '$';
}

struct Token {
    unsigned line, col, len, type, mods;
};

} // namespace

const std::vector<std::string>& SemanticTokensProvider::tokenTypes()
{
    static const std::vector<std::string> t{"namespace", "class",     "type",     "enum",
                                            "enumMember", "parameter", "variable", "property",
                                            "function",  "method",    "macro",    "module",
                                            "typeParameter"};
    return t;
}

const std::vector<std::string>& SemanticTokensProvider::tokenModifiers()
{
    // None: in S1 every name but a macro use is a declaration, and
    // lsp-mode gives `declaration` a face of its own (its interface face).
    static const std::vector<std::string> m{};
    return m;
}

lsp::SemanticTokens SemanticTokensProvider::getTokens(const std::string& path,
                                                      const std::string& docText,
                                                      SymbolDatabase& db, unsigned startLine,
                                                      unsigned endLine)
{
    const std::string text = blankCommentsAndStrings(docText);
    std::vector<size_t> starts{0};
    for (size_t i = 0; i < text.size(); ++i)
        if (text[i] == '\n') starts.push_back(i + 1);
    const size_t from = startLine < starts.size() ? starts[startLine] : text.size();
    const size_t to   = endLine < starts.size() ? starts[endLine] : text.size();

    std::vector<Token> tokens;
    unsigned line = startLine;
    size_t lineStart = from;
    for (size_t i = from; i < to;) {
        const char c = text[i];
        if (c == '\n') {
            ++line;
            lineStart = ++i;
            continue;
        }
        if (c == '`' && i + 1 < to && identStart(text[i + 1])) {
            size_t e = i + 1;
            while (e < to && identChar(text[e])) ++e;
            const std::string_view d(text.data() + i + 1, e - i - 1);
            static const std::unordered_set<std::string_view> directives{
                "define", "undef", "ifdef", "ifndef", "elsif", "else", "endif", "include",
                "timescale", "resetall", "celldefine", "endcelldefine", "default_nettype",
                "pragma", "line", "begin_keywords", "end_keywords", "undefineall",
                "unconnected_drive", "nounconnected_drive", "__FILE__", "__LINE__"};
            if (!directives.count(d))
                tokens.push_back({line, static_cast<unsigned>(i - lineStart),
                                  static_cast<unsigned>(e - i), Macro, 0});
            // The name after `define is the macro's declaration.
            if (d == "define") {
                size_t k = e;
                while (k < to && (text[k] == ' ' || text[k] == '\t')) ++k;
                size_t ke = k;
                while (ke < to && identChar(text[ke])) ++ke;
                if (ke > k)
                    tokens.push_back({line, static_cast<unsigned>(k - lineStart),
                                      static_cast<unsigned>(ke - k), Macro, 0});
                e = ke;
            }
            i = e;
            continue;
        }
        if (c == '$' || std::isdigit(static_cast<unsigned char>(c))) { // system task, number
            size_t e = i + 1;
            while (e < to && identChar(text[e])) ++e;
            i = e;
            continue;
        }
        ++i;
    }

    // S1 (plan.md §6.63 S0: resolving every name of a gen screen took
    // 60 ms): the file's own declarations, from its rows -- no resolution.
    const auto rows = db.symbolsForFile(path);
    std::unordered_map<std::string, bool> classScope; // scope -> a class's
    for (const auto& r : rows)
        if (r.kind == "Class") classScope[r.scope.empty() ? r.name : r.scope + "::" + r.name] = true;
    auto inClass = [&](const std::string& scope) { return classScope.count(scope) > 0; };
    // `typedef enum {...} t;`: its literals come between the previous
    // declaration of its scope and its name.
    auto isEnumTypedef = [&](const SymbolRow& td) {
        if (!td.detail.empty()) return false;
        const auto at = std::make_pair(td.line, td.col);
        std::pair<int, int> prev{0, 0};
        for (const auto& r : rows)
            if (r.scope == td.scope && r.kind != "EnumLiteral" && std::make_pair(r.line, r.col) < at)
                prev = std::max(prev, std::make_pair(r.line, r.col));
        for (const auto& r : rows)
            if (r.scope == td.scope && r.kind == "EnumLiteral" &&
                std::make_pair(r.line, r.col) > prev && std::make_pair(r.line, r.col) < at)
                return true;
        return false;
    };
    for (const auto& row : rows) {
        if (row.line < static_cast<int>(startLine) + 1 || row.line > static_cast<int>(endLine)) continue;
        const size_t l = static_cast<size_t>(row.line - 1);
        if (l >= starts.size()) continue;
        const size_t at = starts[l] + static_cast<size_t>(row.col);
        if (row.name.empty() || docText.compare(at, row.name.size(), row.name) != 0) continue;
        const std::string& kind = row.kind;
        int type = -1;
        if (kind == "Package") type = Namespace;
        else if (kind == "Class" || kind == "Covergroup") type = Class;
        else if (kind == "Typedef") type = isEnumTypedef(row) ? Enum : TypeT;
        else if (kind == "EnumLiteral") type = EnumMember;
        else if (kind == "Parameter") type = ParameterT;
        else if (kind == "TypeParameter") type = TypeParameterT;
        else if (kind == "Function" || kind == "Task") type = inClass(row.scope) ? Method : FunctionT;
        else if (kind == "Sequence" || kind == "Property" || kind == "Let") type = FunctionT;
        else if (kind == "Member") type = Property;
        else if (kind == "Signal" || kind == "Port" || kind == "Genvar" || kind == "Instance")
            type = inClass(row.scope) ? Property : Variable;
        else if (kind == "Module" || kind == "Interface" || kind == "Program" || kind == "Checker")
            type = ModuleT;
        if (type < 0) continue;
        tokens.push_back({static_cast<unsigned>(l), static_cast<unsigned>(row.col),
                          static_cast<unsigned>(row.name.size()), static_cast<unsigned>(type), 0u});
    }
    // A name declared twice in a row's place (a prototype and its body
    // share none; a port and its signal may): one token.
    std::sort(tokens.begin(), tokens.end(), [](const Token& a, const Token& b) {
        return std::tie(a.line, a.col) < std::tie(b.line, b.col);
    });
    tokens.erase(std::unique(tokens.begin(), tokens.end(),
                             [](const Token& a, const Token& b) { return a.line == b.line && a.col == b.col; }),
                 tokens.end());

    std::sort(tokens.begin(), tokens.end(), [](const Token& a, const Token& b) {
        return std::tie(a.line, a.col) < std::tie(b.line, b.col);
    });
    lsp::SemanticTokens out;
    unsigned prevLine = 0, prevCol = 0;
    for (const auto& t : tokens) {
        const unsigned dl = t.line - prevLine;
        const unsigned dc = dl == 0 ? t.col - prevCol : t.col;
        for (unsigned v : {dl, dc, t.len, t.type, t.mods}) out.data.push_back(v);
        prevLine = t.line;
        prevCol = t.col;
    }
    return out;
}
