#include "lsp/hover.h"
#include "compiler/sv_coverage_options.h"
#include "lsp/macro_resolution.h"
#include "lsp/symbol_resolution.h"
#include "lsp/symbol_utils.h"
#include "lsp/sv_system_tasks.h"
#include <cctype>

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

// plan.md §6.72 S4: `option` / `type_option` and their members, which have
// no rows. The word at the cursor is a member when what is before its '.'
// resolves to an option (resolveReceiverType's tag), and a head when it,
// with what is before it, does.
lsp::TextDocument_HoverResult coverageOptionHover(SymbolDatabase& db, const std::string& path,
                                                  const std::string& text, unsigned line,
                                                  unsigned character)
{
    const auto offset = offsetForPosition(text, line, character);
    if (!offset) return nullptr;
    auto idChar = [](char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_'; };
    size_t start = *offset, end = *offset;
    while (start > 0 && idChar(text[start - 1])) --start;
    while (end < text.size() && idChar(text[end])) ++end;
    if (start == end) return nullptr;
    const std::string word = text.substr(start, end - start);
    const lsp::Position wordPos = positionForOffset(text, start);
    const SrcPos at{static_cast<int>(wordPos.line) + 1, static_cast<int>(wordPos.character)};

    size_t before = start;
    while (before > 0 && std::isspace(static_cast<unsigned char>(text[before - 1]))) --before;
    std::vector<ChainSegment> chain; // what is before the word, the word not included
    if (before > 0 && text[before - 1] == '.') {
        auto dot = dotCompletionContext(text, wordPos.line, wordPos.character);
        if (!dot) return nullptr;
        chain = dot->segments;
        if (auto recv = resolveReceiverType(db, path, text, chain, at))
            if (auto tag = parseCoverageOptionTag(recv->builtin)) {
                const auto* o = findCoverageOption(tag->typeOption, word);
                if (!o) return nullptr;
                std::string levels;
                for (auto l : {COV_COVERGROUP, COV_COVERPOINT, COV_CROSS})
                    if (o->levels & l)
                        levels += (levels.empty() ? "" : ", ") + std::string(coverageLevelName(l));
                std::string content = "**Coverage " +
                                      std::string(tag->typeOption ? "type option" : "option") +
                                      "** `" + (tag->typeOption ? "type_option." : "option.") +
                                      word + "` → `" + std::string(o->type) + "`";
                content += "\n\ndefault `" + std::string(o->defaultValue) + "`; set at " +
                           levels;
                if (o->definitionOnly) content += "; only in the covergroup definition";
                content += "\n\n" + std::string(o->description);
                content += tag->typeOption ? "\n\n*LRM 19.7.1, Table 19-3*"
                                           : "\n\n*LRM 19.7, Table 19-1*";
                lsp::Hover hover;
                hover.contents = lsp::MarkupContent{lsp::MarkupKind::Markdown, std::move(content)};
                hover.range = makeRange(at.line, at.col, static_cast<int>(word.size()));
                return hover;
            }
    }
    if (!isCoverageOptionHead(word)) return nullptr;
    if (chain.empty()) {
        // A bare or `C::`-qualified head.
        ChainSegment head{word, false};
        if (auto sc = scopeCompletionContext(text, wordPos.line, wordPos.character))
            head.qualifier = sc->qualifier;
        chain.push_back(std::move(head));
    } else {
        chain.push_back({word, false});
    }
    auto recv = resolveReceiverType(db, path, text, chain, at);
    if (!recv) return nullptr;
    auto tag = parseCoverageOptionTag(recv->builtin);
    if (!tag) return nullptr;
    std::string content = tag->typeOption
        ? "**Coverage type options** `type_option` of a " +
              std::string(coverageLevelName(tag->level)) +
              "\n\nThe covergroup type's options, shared by every instance: weight, goal, "
              "comment, strobe, merge_instances, distribute_first.\n\n*LRM 19.7.1, Table 19-3*"
        : "**Coverage options** `option` of a " + std::string(coverageLevelName(tag->level)) +
              "\n\nThis instance's options: name, weight, goal, comment, at_least, "
              "auto_bin_max, cross_num_print_missing, detect_overlap, per_instance, "
              "get_inst_coverage.\n\n*LRM 19.7, Table 19-1*";
    lsp::Hover hover;
    hover.contents = lsp::MarkupContent{lsp::MarkupKind::Markdown, std::move(content)};
    hover.range = makeRange(at.line, at.col, static_cast<int>(word.size()));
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
    // The return type wasn't written (plan.md §6.73 S2).
    const std::string implicit =
        isImplicitReturnType(row) ? " (implicit return type, LRM 13.4)" : "";
    if (line.size() <= kMaxInlineSignature)
        return "**" + row.kind + "** `" + line + "`" + implicit;
    return "**" + row.kind + "** `" + row.name + "`" + implicit +
           "\n\n```systemverilog\n" + signatureBlock(sig) + "\n```";
}

// plan.md §6.73 S4: the function's name used inside its own body, not
// called -- the implicit variable holding its return value (LRM 13.4.1).
bool isReturnVariableUse(const SymbolRow& fn, const std::string& path, const std::string& text,
                         const lsp::Position& pos)
{
    const int line = static_cast<int>(pos.line) + 1;
    if (fn.filePath != path || fn.endLine == 0 || line <= fn.line || line >= fn.endLine)
        return false;
    const auto offset = offsetForPosition(text, pos.line, pos.character);
    if (!offset) return false;
    size_t end = *offset;
    while (end < text.size() && (std::isalnum(static_cast<unsigned char>(text[end])) ||
                                 text[end] == '_'))
        ++end;
    while (end < text.size() && std::isspace(static_cast<unsigned char>(text[end]))) ++end;
    return end >= text.size() || text[end] != '(';
}

} // namespace

namespace {

// The identifier at a 0-based position: its bounds on the line, or none.
std::optional<std::pair<size_t, size_t>> wordBoundsAt(const std::string& text, unsigned line,
                                                      unsigned character, size_t& lineStart)
{
    lineStart = 0;
    for (unsigned l = 0; l < line; ++l) {
        lineStart = text.find('\n', lineStart);
        if (lineStart == std::string::npos) return std::nullopt;
        ++lineStart;
    }
    size_t lineEnd = text.find('\n', lineStart);
    if (lineEnd == std::string::npos) lineEnd = text.size();
    const size_t at = lineStart + character;
    if (at > lineEnd) return std::nullopt;
    auto id = [](char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '$'; };
    size_t b = at, e = at;
    while (b > lineStart && id(text[b - 1])) --b;
    while (e < lineEnd && id(text[e])) ++e;
    if (b == e) return std::nullopt;
    return std::pair{b, e};
}

lsp::Hover markdownHover(std::string content, unsigned line, size_t col, size_t length)
{
    lsp::Hover hover;
    hover.contents = lsp::MarkupContent{lsp::MarkupKind::Markdown, std::move(content)};
    hover.range = makeRange(static_cast<int>(line) + 1, static_cast<int>(col),
                            static_cast<int>(length));
    return hover;
}

// What the language defines and no declaration names (plan.md §6.76 S3):
// a built-in type's member, a class's randomize-family method, a `$`
// system task or function.
lsp::TextDocument_HoverResult builtinHover(SymbolDatabase& db, const std::string& path,
                                           const std::string& text, unsigned line,
                                           unsigned character)
{
    size_t lineStart = 0;
    const auto bounds = wordBoundsAt(text, line, character, lineStart);
    if (!bounds || insideCommentOrString(text, bounds->first)) return nullptr;
    const auto [b, e] = *bounds;
    if (text[b] == '$') {
        const SystemTask* task = findSystemTask(std::string_view(text).substr(b, e - b));
        if (!task) return nullptr;
        std::string content = "**System task** `" + std::string(task->name) + "(" +
                              std::string(task->params) + ")`";
        if (!task->doc.empty()) content += "\n\n" + std::string(task->doc);
        return markdownHover(std::move(content), line, b - lineStart, e - b);
    }
    const auto member = builtinMemberAt(db, path, text, line, character);
    if (!member) return nullptr;
    const bool method = member->member->kind == lsp::CompletionItemKind::Method;
    std::string content = std::string("**") + (method ? "Method" : "Property") + "** `" +
                          std::string(member->member->detail) + "`\n\nbuilt in, of *" +
                          member->typeName + "*";
    return markdownHover(std::move(content), line, b - lineStart, e - b);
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
    if (!resolved) {
        auto builtin = builtinHover(db, curPath, docText, params.position.line,
                                    params.position.character);
        if (!builtin.isNull()) return builtin;
        return coverageOptionHover(db, curPath, docText, params.position.line,
                                   params.position.character);
    }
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
    if (best.kind == "Function" && best.name != "new" &&
        isReturnVariableUse(best, curPath, docText, params.position))
        content += "\n\nhere: the function's return value variable (LRM 13.4.1)";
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
