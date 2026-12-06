#include "code_actions.h"
#include "lsp/symbol_utils.h"
#include <algorithm>
#include <cctype>
#include <map>
#include <regex>
#include <set>

namespace {

std::vector<size_t> lineStarts(const std::string& text)
{
    std::vector<size_t> starts{0};
    for (size_t i = 0; i < text.size(); ++i)
        if (text[i] == '\n') starts.push_back(i + 1);
    return starts;
}

std::string lineText(const std::string& text, const std::vector<size_t>& starts, size_t line)
{
    if (line >= starts.size()) return {};
    size_t end = text.find('\n', starts[line]);
    if (end == std::string::npos) end = text.size();
    return text.substr(starts[line], end - starts[line]);
}

std::string indentOf(const std::string& line)
{
    size_t n = 0;
    while (n < line.size() && (line[n] == ' ' || line[n] == '\t')) ++n;
    return line.substr(0, n);
}

std::string trim(const std::string& s)
{
    size_t b = 0, e = s.size();
    while (b < e && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
    while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
    return s.substr(b, e - b);
}

lsp::Position posAt(const std::vector<size_t>& starts, size_t offset)
{
    const auto it = std::upper_bound(starts.begin(), starts.end(), offset);
    const size_t line = static_cast<size_t>(it - starts.begin()) - 1;
    return {static_cast<lsp::uint>(line), static_cast<lsp::uint>(offset - starts[line])};
}

lsp::CodeAction quickFix(const std::string& title, const lsp::DocumentUri& uri,
                         lsp::Array<lsp::TextEdit> edits, const lsp::Diagnostic& diag)
{
    lsp::CodeAction action;
    action.title = title;
    action.kind = lsp::CodeActionKind::QuickFix;
    action.diagnostics = lsp::Array<lsp::Diagnostic>{diag};
    lsp::WorkspaceEdit edit;
    edit.changes = lsp::Map<lsp::DocumentUri, lsp::Array<lsp::TextEdit>>{};
    (*edit.changes)[uri] = std::move(edits);
    action.edit = std::move(edit);
    return action;
}

lsp::TextEdit insertAt(lsp::Position pos, std::string text)
{
    return lsp::TextEdit{.range = {pos, pos}, .newText = std::move(text)};
}

std::optional<std::string> codeOf(const lsp::Diagnostic& d)
{
    if (!d.source || *d.source != "svlsp" || !d.code) return std::nullopt;
    if (!std::holds_alternative<lsp::String>(*d.code)) return std::nullopt;
    return std::get<lsp::String>(*d.code);
}

// The packages that declare `name` as something a type or value reference
// can name, sorted.
std::vector<std::string> packagesDeclaring(SymbolDatabase& db, const std::string& name)
{
    std::set<std::string> out;
    for (const auto& r : db.findSymbolsByName(name)) {
        if (r.scope.empty() || r.scope.find("::") != std::string::npos) continue;
        if (r.kind != "Class" && r.kind != "Typedef" && r.kind != "Parameter" &&
            r.kind != "EnumLiteral" && r.kind != "Function" && r.kind != "Task" &&
            r.kind != "Signal")
            continue;
        for (const auto& p : db.findSymbolsByName(r.scope))
            if (p.kind == "Package" && p.scope.empty()) out.insert(r.scope);
    }
    return {out.begin(), out.end()};
}

// Where an `import` for a use at (0-based line, col) goes: after the last
// import that opens the enclosing module / interface / program / package
// body, else after its header; at the top of the file outside any.
// {position, indentation}.
std::pair<lsp::Position, std::string> importSite(SymbolDatabase& db, const std::string& path,
                                                 const std::string& text,
                                                 const std::vector<size_t>& starts,
                                                 unsigned line, unsigned col)
{
    const std::string scope =
        db.scopeAtPosition(path, {static_cast<int>(line) + 1, static_cast<int>(col)}, false);
    const std::string unitName = scope.substr(0, scope.find("::"));
    std::optional<SymbolRow> unit;
    if (!unitName.empty())
        for (auto& r : db.symbolsForFile(path))
            if (r.name == unitName && r.scope.empty() && r.endLine > 0 &&
                (r.kind == "Module" || r.kind == "Interface" || r.kind == "Program" ||
                 r.kind == "Package"))
                unit = r;
    if (!unit) return {{0, 0}, ""};

    // The header's `;` at paren depth 0.
    const std::string blanked = blankCommentsAndStrings(text);
    size_t i = starts[static_cast<size_t>(unit->line - 1)] + static_cast<size_t>(unit->col);
    int depth = 0;
    for (; i < blanked.size(); ++i) {
        const char c = blanked[i];
        if (c == '(' || c == '[' || c == '{') ++depth;
        else if (c == ')' || c == ']' || c == '}') --depth;
        else if (c == ';' && depth == 0) break;
    }
    if (i >= blanked.size()) return {{0, 0}, ""};
    size_t after = posAt(starts, i).line; // the header's last line
    std::string indent = indentOf(lineText(text, starts, static_cast<size_t>(unit->line - 1))) + "  ";
    bool indentSet = false;
    for (size_t l = after + 1; l < starts.size() && static_cast<int>(l) < unit->endLine - 1; ++l) {
        const std::string raw = lineText(blanked, starts, l);
        const std::string t = trim(raw);
        if (t.empty()) continue;
        if (!indentSet) {
            indent = indentOf(lineText(text, starts, l));
            indentSet = true;
        }
        if (t.rfind("import ", 0) == 0) {
            after = l;
            continue;
        }
        break;
    }
    return {{static_cast<lsp::uint>(after + 1), 0}, indent};
}

} // namespace

lsp::TextDocument_CodeActionResult CodeActionsProvider::getCodeActions(
    const lsp::CodeActionParams& params, SymbolDatabase& db, const std::string& docText)
{
    const std::string path{params.textDocument.uri.path()};
    const auto& uri = params.textDocument.uri;
    const auto starts = lineStarts(docText);
    lsp::Array<lsp::OneOf<lsp::Command, lsp::CodeAction>> actions;

    static const std::regex kQuoted{"'([A-Za-z_][A-Za-z0-9_$]*)'"};
    static const std::regex kMissing{
        "missing required argument '([A-Za-z_][A-Za-z0-9_$]*)' in call to '([^']*)'"};

    std::set<std::string> silencedHere, silencedFile;
    std::set<std::pair<lsp::uint, lsp::uint>> callsDone;
    for (const auto& diag : params.context.diagnostics) {
        const auto code = codeOf(diag);
        if (!code || code->empty()) continue;
        const lsp::uint line = diag.range.start.line;

        // S2: imports.
        std::smatch m;
        if (*code == "reference" && std::regex_search(diag.message, m, kQuoted)) {
            const std::string name = m[1];
            for (const auto& pkg : packagesDeclaring(db, name)) {
                const auto [pos, indent] =
                    importSite(db, path, docText, starts, line, diag.range.start.character);
                actions.push_back(quickFix("Import " + pkg + "::" + name, uri,
                                           {insertAt(pos, indent + "import " + pkg + "::" + name + ";\n")},
                                           diag));
                actions.push_back(quickFix("Import " + pkg + "::*", uri,
                                           {insertAt(pos, indent + "import " + pkg + "::*;\n")},
                                           diag));
                actions.push_back(quickFix("Write " + pkg + "::" + name, uri,
                                           {lsp::TextEdit{.range = diag.range,
                                                          .newText = pkg + "::" + name}},
                                           diag));
            }
        }

        // S3: missing arguments, once per call (every missing argument's
        // diagnostic covers the callee's name).
        if (*code == "call" && std::regex_search(diag.message, m, kMissing) &&
            callsDone.insert({line, diag.range.start.character}).second) {
            const std::string callee = m[2];
            std::vector<std::string> missing;
            for (const auto& d : params.context.diagnostics) {
                std::smatch dm;
                if (d.range.start.line == line &&
                    d.range.start.character == diag.range.start.character &&
                    std::regex_search(d.message, dm, kMissing) && dm[2] == callee)
                    missing.push_back(dm[1]);
            }
            std::string named;
            for (const auto& a : missing) named += (named.empty() ? "." : ", .") + a + "()";
            const std::string blanked = blankCommentsAndStrings(docText);
            if (line < starts.size()) {
                size_t i = starts[line] + diag.range.end.character;
                while (i < blanked.size() && std::isspace(static_cast<unsigned char>(blanked[i]))) ++i;
                std::optional<lsp::TextEdit> edit;
                if (i >= blanked.size() || blanked[i] != '(') {
                    edit = insertAt(diag.range.end, "(" + named + ")");
                } else {
                    int depth = 0;
                    size_t close = i;
                    for (; close < blanked.size(); ++close) {
                        if (blanked[close] == '(') ++depth;
                        else if (blanked[close] == ')' && --depth == 0) break;
                    }
                    if (close < blanked.size()) {
                        const std::string inside = trim(blanked.substr(i + 1, close - i - 1));
                        if (inside.empty())
                            edit = insertAt(posAt(starts, close), named);
                        else if (inside[0] == '.')
                            edit = insertAt(posAt(starts, close), ", " + named);
                        // D3: a positional call gets no action.
                    }
                }
                if (edit)
                    actions.push_back(quickFix("Add the missing arguments", uri, {*edit}, diag));
            }
        }

        // S1: silence.
        if (silencedHere.insert(*code + '\x1F' + std::to_string(line)).second) {
            const std::string indent = indentOf(lineText(docText, starts, line));
            actions.push_back(quickFix("Silence " + *code + " on this line", uri,
                                       {insertAt({line, 0}, indent + "// svlsp-disable-next-line " +
                                                                *code + "\n")},
                                       diag));
        }
        if (silencedFile.insert(*code).second)
            actions.push_back(quickFix("Silence " + *code + " in this file", uri,
                                       {insertAt({0, 0}, "// svlsp-disable " + *code + "\n")},
                                       diag));
    }
    if (actions.empty()) return nullptr;
    return actions;
}
