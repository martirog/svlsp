#include "lsp/hover.h"
#include "lsp/macro_resolution.h"
#include "lsp/symbol_resolution.h"
#include "lsp/symbol_utils.h"

namespace {

// A macro body can be a whole UVM class skeleton on one joined line.
constexpr size_t kMaxMacroBody = 400;

lsp::TextDocument_HoverResult macroHover(const MacroNameAt& at, SymbolDatabase& db,
                                         const std::string& curPath)
{
    const auto macro = pickMacro(db, at.name, curPath, static_cast<int>(at.line) + 1);
    if (!macro) return nullptr;

    std::string content = "**Macro** `` " + macroSignature(*macro) + " ``";
    if (!macro->doc.empty()) content += "\n\n" + docMarkdown(macro->doc);
    if (!macro->body.empty()) {
        std::string body = macro->body;
        if (body.size() > kMaxMacroBody) body = body.substr(0, kMaxMacroBody) + " …";
        content += "\n\n```systemverilog\n" + body + "\n```";
    }
    content += "\n\ndefined at *" + macro->filePath + ":" + std::to_string(macro->line) + "*";

    lsp::Hover hover;
    hover.contents = lsp::MarkupContent{lsp::MarkupKind::Markdown, std::move(content)};
    hover.range    = makeRange(static_cast<int>(at.line) + 1, static_cast<int>(at.character),
                               static_cast<int>(at.name.size()));
    return hover;
}

// A signature longer than this goes in a fenced block, one argument per
// line (plan.md §6.46 decision 1).
constexpr size_t kMaxInlineSignature = 80;

// A Function/Task's header (plan.md §6.46 S2): its signature, with the
// bound formals substituted (§6.45 S3) -- inline when short,
// ``**Function** `int f(int a)` ``, else the name and a fenced block.
std::string callableHeader(SymbolDatabase& db, const SymbolRow& row, const TypeBindings& bindings,
                           std::vector<std::pair<std::string, std::string>>& used)
{
    CallableSignature sig = callableSignature(
        row, db.portsOf(row.scope.empty() ? row.name : row.scope + "::" + row.name));
    sig.ret = substituteFormals(sig.ret, bindings, &used);
    for (auto& p : sig.params) p = substituteFormals(p, bindings, &used);
    const std::string line = signatureLine(sig, /*taskKeyword=*/false);
    if (line.size() <= kMaxInlineSignature) return "**" + row.kind + "** `" + line + "`";
    return "**" + row.kind + "** `" + row.name + "`\n\n```systemverilog\n" +
           signatureBlock(sig) + "\n```";
}

} // namespace

lsp::TextDocument_HoverResult HoverProvider::getHover(
    const lsp::HoverParams& params, SymbolDatabase& db, const std::string& docText)
{
    const std::string curPath{params.textDocument.uri.path()};
    // A macro name never falls through to a same-named symbol.
    if (auto macro = macroNameAt(docText, params.position.line, params.position.character))
        return macroHover(*macro, db, curPath);

    const auto resolved = resolveSymbolAt(db, curPath, docText,
                                          params.position.line, params.position.character);
    if (!resolved) return nullptr;
    const SymbolRow& best = resolved->row;

    // A formal the specialization binds shows as its actual, and a last
    // line says which (plan.md §6.45 S3).
    std::vector<std::pair<std::string, std::string>> used;
    std::string content = "**" + best.kind + "** `" + best.name + "`";
    if (best.kind == "Function" || best.kind == "Task")
        content = callableHeader(db, best, resolved->bindings, used);
    else if (isForwardTypedef(best))
        content = "**" + best.kind + "** `typedef " +
                  (best.detail == "type" ? "" : best.detail + " ") + best.name + "`";
    else if (const std::string detail = substituteFormals(displayDetail(best), resolved->bindings,
                                                          &used);
             !detail.empty())
        content += " → `" + detail + "`";  // →
    if (const std::string doc = symbolDoc(db, best); !doc.empty())
        content += "\n\n" + docMarkdown(doc);
    if (const std::string scope = displayScope(best.scope); !scope.empty())
        content += "\n\nin *" + scope + "*";
    if (!used.empty()) content += "\n\n" + bindingsNote(used);

    lsp::Hover hover;
    hover.contents = lsp::MarkupContent{lsp::MarkupKind::Markdown, std::move(content)};
    hover.range    = makeRange(best.line, best.col, static_cast<int>(best.name.size()));
    return hover;
}
