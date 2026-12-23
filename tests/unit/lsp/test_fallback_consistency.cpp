// plan.md §6.76: how each feature treats a name the resolver found only by
// its name (the name-only fallback, `exact == false`) and a built-in
// type's member. The rule: what only informs (hover, definition, type and
// implementation, hierarchies, references and highlight, signature help,
// inlay hints) may show the guess; what edits (rename) or warns (the
// missing-argument check) never acts on it. A built-in type's member is
// never a same-named declaration elsewhere.

#include <catch2/catch_test_macros.hpp>
#include "db/compilation_controller.h"
#include "db/database.h"
#include "db/symbol_database.h"
#include "lsp/call_hierarchy.h"
#include "lsp/cancellation.h"
#include "lsp/code_lens.h"
#include "lsp/definition.h"
#include "lsp/document_highlight.h"
#include "lsp/hover.h"
#include "lsp/implementation.h"
#include "lsp/inlay_hints.h"
#include "lsp/references.h"
#include "lsp/rename.h"
#include "lsp/signature_help.h"
#include "lsp/symbol_resolution.h"
#include "lsp/type_hierarchy.h"
#include <lsp/error.h>
#include <algorithm>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace {

struct Fx {
    Database              db{":memory:"};
    SymbolDatabase        sdb{db};
    CompilationController ctrl{sdb};
    std::map<std::string, std::string> files;
    std::map<std::string, std::vector<svfront::ParseError>> errors;

    Fx()
    {
        db.initSchema();
        ctrl.setCalleeResolver(resolveCallees);
        ctrl.setTypeChecker(checkTypeRefs);
    }
    void add(const std::string& path, const std::string& text)
    {
        files[path] = text;
        errors[path] = ctrl.compile(path, text);
    }
    const std::string& text(const std::string& path) { return files.at(path); }
    std::function<std::optional<std::string>(const std::string&)> textFor()
    {
        return [this](const std::string& p) -> std::optional<std::string> {
            auto it = files.find(p);
            if (it == files.end()) return std::nullopt;
            return it->second;
        };
    }
};

// The 0-based position of the `nth` (0-based) `needle` in `text`, moved
// `into` characters into it.
lsp::Position posOf(const std::string& text, const std::string& needle, size_t into = 0,
                    int nth = 0)
{
    size_t at = text.find(needle);
    for (int i = 0; i < nth && at != std::string::npos; ++i) at = text.find(needle, at + 1);
    REQUIRE(at != std::string::npos);
    at += into;
    const auto line = static_cast<unsigned>(std::count(text.begin(), text.begin() + at, '\n'));
    const size_t start = text.rfind('\n', at == 0 ? 0 : at - 1);
    const auto col = static_cast<unsigned>(start == std::string::npos ? at : at - start - 1);
    return {line, col};
}

lsp::TextDocumentIdentifier doc(const std::string& path)
{
    return lsp::TextDocumentIdentifier{lsp::DocumentUri::fromPath(path)};
}

std::string hoverText(Fx& f, const std::string& path, lsp::Position p)
{
    lsp::HoverParams hp;
    hp.textDocument = doc(path);
    hp.position = p;
    const auto h = HoverProvider::getHover(hp, f.sdb, f.text(path));
    if (h.isNull()) return "";
    return std::get<lsp::MarkupContent>(h.value().contents).value;
}

bool hasDefinition(Fx& f, const std::string& path, lsp::Position p)
{
    lsp::DefinitionParams dp;
    dp.textDocument = doc(path);
    dp.position = p;
    return !DefinitionProvider::getDefinition(dp, f.sdb, f.text(path)).isNull();
}

using Pos = std::pair<unsigned, unsigned>;

std::set<Pos> references(Fx& f, const std::string& path, lsp::Position p)
{
    lsp::ReferenceParams rp;
    rp.textDocument = doc(path);
    rp.position = p;
    rp.context.includeDeclaration = true;
    std::set<Pos> out;
    const auto r = ReferencesProvider::getReferences(rp, f.sdb, f.text(path), f.textFor());
    if (r.isNull()) return out;
    for (const auto& loc : r.value()) out.insert({loc.range.start.line, loc.range.start.character});
    return out;
}

std::set<Pos> highlights(Fx& f, const std::string& path, lsp::Position p)
{
    lsp::DocumentHighlightParams hp;
    hp.textDocument = doc(path);
    hp.position = p;
    std::set<Pos> out;
    const auto r = DocumentHighlightProvider::getHighlights(hp, f.sdb, f.text(path));
    if (r.isNull()) return out;
    for (const auto& h : r.value()) out.insert({h.range.start.line, h.range.start.character});
    return out;
}

lsp::RenameParams renameAt(const std::string& path, lsp::Position p)
{
    lsp::RenameParams rp;
    rp.textDocument = doc(path);
    rp.position = p;
    rp.newName = "zz";
    return rp;
}

std::set<Pos> renameEdits(Fx& f, const std::string& path, lsp::Position p)
{
    std::set<Pos> out;
    const auto r = RenameProvider::getRename(renameAt(path, p), f.sdb, f.text(path), f.textFor());
    if (r.isNull() || !r.value().changes) return out;
    for (const auto& [uri, edits] : *r.value().changes)
        for (const auto& e : edits) out.insert({e.range.start.line, e.range.start.character});
    return out;
}

lsp::PrepareRenameParams prepareAt(const std::string& path, lsp::Position p)
{
    lsp::PrepareRenameParams pp;
    pp.textDocument = doc(path);
    pp.position = p;
    return pp;
}

std::string signatureLabel(Fx& f, const std::string& path, lsp::Position p,
                           std::optional<unsigned>* active = nullptr)
{
    lsp::SignatureHelpParams sp;
    sp.textDocument = doc(path);
    sp.position = p;
    const auto r = SignatureHelpProvider::getSignatureHelp(sp, f.sdb, f.text(path));
    if (r.isNull() || r.value().signatures.empty()) return "";
    if (active) *active = r.value().signatures[0].activeParameter;
    return r.value().signatures[0].label;
}

std::vector<std::string> hintLabels(Fx& f, const std::string& path, unsigned line)
{
    lsp::InlayHintParams ip;
    ip.textDocument = doc(path);
    ip.range = {{line, 0}, {line + 1, 0}};
    std::vector<std::string> out;
    const auto r = InlayHintsProvider::getHints(ip, f.sdb, f.text(path));
    if (r.isNull()) return out;
    for (const auto& h : r.value()) out.push_back(std::get<lsp::String>(h.label));
    return out;
}

bool hasCallCheck(const std::vector<svfront::ParseError>& errs)
{
    return std::any_of(errs.begin(), errs.end(),
                       [](const svfront::ParseError& e) { return e.code == "call"; });
}

// Two classes with a same-named field, and a receiver of a type that
// resolves to nothing: `h.pcnt` is found only by its name.
const std::string kGuess = "/guess.sv";
const std::string kGuessText =
    "class pa; int pcnt; endclass\n"                               // 0
    "class pb; int pcnt; endclass\n"                               // 1
    "module m;\n"                                                  // 2
    "  pa a; pb b; unknown_t h;\n"                                 // 3
    "  initial begin a.pcnt = 1; b.pcnt = 2; h.pcnt = 3; end\n"    // 4
    "endmodule\n";

} // namespace

// --- the name-only fallback: rename never, the rest may ----------------------

TEST_CASE("rename and prepareRename refuse a name found only by its name",
          "[fallback][rename]")
{
    Fx f;
    f.add(kGuess, kGuessText);
    const auto onH = posOf(kGuessText, "h.pcnt", 2);
    CHECK_THROWS_AS(RenameProvider::getRename(renameAt(kGuess, onH), f.sdb, kGuessText, f.textFor()),
                    lsp::RequestError);
    CHECK_THROWS_AS(RenameProvider::prepareRename(prepareAt(kGuess, onH), f.sdb, kGuessText),
                    lsp::RequestError);
}

TEST_CASE("rename from a declaration edits a guessed use only where definition takes it",
          "[fallback][rename]")
{
    Fx f;
    f.add(kGuess, kGuessText);
    const auto aDecl = posOf(kGuessText, "pcnt");          // pa's
    const auto bDecl = posOf(kGuessText, "pcnt", 0, 1);    // pb's
    const auto aUse = posOf(kGuessText, "a.pcnt", 2);
    const auto bUse = posOf(kGuessText, "b.pcnt", 2);
    const auto onH = posOf(kGuessText, "h.pcnt", 2);
    const Pos hPos{onH.line, onH.character};

    // Where go-to-definition takes the guess.
    lsp::DefinitionParams dp;
    dp.textDocument = doc(kGuess);
    dp.position = onH;
    const auto def = DefinitionProvider::getDefinition(dp, f.sdb, kGuessText);
    REQUIRE_FALSE(def.isNull());
    const auto& loc = std::get<lsp::Location>(def.get<lsp::Definition>());
    const bool toA = loc.range.start.line == aDecl.line;

    std::set<Pos> a{{aDecl.line, aDecl.character}, {aUse.line, aUse.character}};
    std::set<Pos> b{{bDecl.line, bDecl.character}, {bUse.line, bUse.character}};
    (toA ? a : b).insert(hPos);
    // Each class's rename: its own uses, the guess with one of them only.
    CHECK(renameEdits(f, kGuess, aDecl) == a);
    CHECK(renameEdits(f, kGuess, bDecl) == b);
    CHECK_FALSE(RenameProvider::prepareRename(prepareAt(kGuess, aDecl), f.sdb, kGuessText).isNull());
}

TEST_CASE("references and highlight list a guessed use; hover and definition show the guess",
          "[fallback][references]")
{
    Fx f;
    f.add(kGuess, kGuessText);
    const auto decl = posOf(kGuessText, "pcnt");
    const auto onH = posOf(kGuessText, "h.pcnt", 2);
    const auto bDecl = posOf(kGuessText, "pcnt", 0, 1);
    const Pos hPos{onH.line, onH.character};

    // From pa's declaration: its own uses and the guess, not pb's.
    const auto fromDecl = references(f, kGuess, decl);
    CHECK(fromDecl.count(hPos) == 1);
    CHECK(fromDecl.count({bDecl.line, bDecl.character}) == 0);
    CHECK(highlights(f, kGuess, decl).count(hPos) == 1);

    // From the guess itself: something to look at, the guess among it.
    CHECK(references(f, kGuess, onH).count(hPos) == 1);
    CHECK(highlights(f, kGuess, onH).count(hPos) == 1);
    CHECK(hoverText(f, kGuess, onH).find("pcnt") != std::string::npos);
    CHECK(hasDefinition(f, kGuess, onH));
}

TEST_CASE("call and type hierarchy and implementation answer a guessed name",
          "[fallback][hierarchy]")
{
    Fx f;
    const std::string path = "/hier.sv";
    const std::string text =
        "class base; virtual function void run(); endfunction endclass\n"   // 0
        "class kid extends base; function void run(); endfunction endclass\n" // 1
        "module hm;\n"                                                       // 2
        "  unknown_t u;\n"                                                   // 3
        "  initial begin u.run(); end\n"                                     // 4
        "endmodule\n";
    f.add(path, text);
    const auto onRun = posOf(text, "u.run", 2);
    lsp::CallHierarchyPrepareParams cp;
    cp.textDocument = doc(path);
    cp.position = onRun;
    CHECK_FALSE(CallHierarchyProvider::prepare(cp, f.sdb, text).isNull());
    lsp::ImplementationParams ip;
    ip.textDocument = doc(path);
    ip.position = onRun;
    CHECK_FALSE(ImplementationProvider::getImplementation(ip, f.sdb, text).isNull());

    // `unknown_t::base` can't be followed: the class by its name alone.
    const std::string path2 = "/hier2.sv";
    const std::string text2 = "module hm2; initial void'(unknown_p::base::run()); endmodule\n";
    f.add(path2, text2);
    lsp::TypeHierarchyPrepareParams tp;
    tp.textDocument = doc(path2);
    tp.position = posOf(text2, "base");
    CHECK_FALSE(TypeHierarchyProvider::prepare(tp, f.sdb, text2).isNull());
}

// --- built-in members ----------------------------------------------------------

namespace {
const std::string kBuiltin = "/builtin.sv";
const std::string kBuiltinText =
    "class qbag; function int size(); return 0; endfunction endclass\n"          // 0
    "module qm;\n"                                                               // 1
    "  int q[$]; string s; qbag bag;\n"                                          // 2
    "  initial begin\n"                                                          // 3
    "    void'(q.size()); void'(s.len()); q.insert(0, 2);\n"                     // 4
    "    void'(bag.size()); void'(bag.randomize()); $display(\"%0d\", q.size());\n" // 5
    "  end\n"                                                                    // 6
    "endmodule\n";
} // namespace

TEST_CASE("a built-in type's member is never a same-named declaration elsewhere",
          "[fallback][builtin]")
{
    Fx f;
    f.add(kBuiltin, kBuiltinText);
    const auto qSize = posOf(kBuiltinText, "q.size", 2);
    const auto bagSize = posOf(kBuiltinText, "bag.size", 4);
    const auto decl = posOf(kBuiltinText, "size");

    const std::string h = hoverText(f, kBuiltin, qSize);
    CHECK(h.find("size()") != std::string::npos);
    CHECK(h.find("queue") != std::string::npos);
    CHECK(h.find("qbag") == std::string::npos);
    CHECK_FALSE(hasDefinition(f, kBuiltin, qSize));
    CHECK(references(f, kBuiltin, qSize).empty());

    // qbag::size's uses: bag.size, not either q.size.
    const auto qSize2 = posOf(kBuiltinText, "q.size", 2, 1);
    const auto refs = references(f, kBuiltin, decl);
    CHECK(refs.count({bagSize.line, bagSize.character}) == 1);
    CHECK(refs.count({qSize.line, qSize.character}) == 0);
    CHECK(refs.count({qSize2.line, qSize2.character}) == 0);
    CHECK(renameEdits(f, kBuiltin, decl) ==
          std::set<Pos>{{decl.line, decl.character}, {bagSize.line, bagSize.character}});
}

TEST_CASE("hover shows built-in members, randomize-family methods and system tasks",
          "[fallback][builtin][hover]")
{
    Fx f;
    f.add(kBuiltin, kBuiltinText);
    const std::string len = hoverText(f, kBuiltin, posOf(kBuiltinText, "s.len", 2));
    CHECK(len.find("len()") != std::string::npos);
    CHECK(len.find("*string*") != std::string::npos);
    const std::string rnd = hoverText(f, kBuiltin, posOf(kBuiltinText, "bag.randomize", 4));
    CHECK(rnd.find("randomize()") != std::string::npos);
    CHECK(rnd.find("*qbag*") != std::string::npos);
    const std::string sys = hoverText(f, kBuiltin, posOf(kBuiltinText, "$display", 1));
    CHECK(sys.find("System task") != std::string::npos);
    CHECK(sys.find("$display") != std::string::npos);
    // A user method of that name is still the user's.
    CHECK(hoverText(f, kBuiltin, posOf(kBuiltinText, "bag.size", 4)).find("qbag") !=
          std::string::npos);
    // Not inside a string, and not an unknown `$name`.
    CHECK(hoverText(f, kBuiltin, posOf(kBuiltinText, "%0d", 1)).empty());
}

TEST_CASE("signature help and inlay hints name a built-in method's formals",
          "[fallback][builtin][signature-help][inlay-hints]")
{
    Fx f;
    f.add(kBuiltin, kBuiltinText);
    std::optional<unsigned> active;
    CHECK(signatureLabel(f, kBuiltin, posOf(kBuiltinText, "q.insert(0, 2)", 12), &active) ==
          "insert(index, item)");
    CHECK(active == 1u);
    CHECK(signatureLabel(f, kBuiltin, posOf(kBuiltinText, "q.size()", 7)) == "size()");
    CHECK(hintLabels(f, kBuiltin, 4) == std::vector<std::string>{"index:", "item:"});
}

TEST_CASE("builtinMemberParams reads a table signature's formals", "[fallback][builtin]")
{
    CHECK(builtinMemberParams({"insert", "insert(index, item)", lsp::CompletionItemKind::Method}) ==
          std::vector<std::string>{"index", "item"});
    CHECK(builtinMemberParams({"size", "size()", lsp::CompletionItemKind::Method}).empty());
    CHECK(builtinMemberParams({"find", "find(expr) with (...)", lsp::CompletionItemKind::Method}) ==
          std::vector<std::string>{"expr"});
    CHECK(builtinMemberParams({"name", "name", lsp::CompletionItemKind::Property}).empty());
}

// --- a call the file can't see: informed, never warned -----------------------

TEST_CASE("an unimported call: hover, signature help and inlay hints guess, the "
          "missing-argument check doesn't",
          "[fallback][call]")
{
    Fx f;
    const std::string pkg = "/qp.sv";
    f.add(pkg, "package qp; function automatic int qf(int qa, int qb); return qa; endfunction "
               "endpackage\n");
    const std::string path = "/use.sv";
    const std::string text =
        "module um;\n"                       // 0
        "  int n;\n"                         // 1
        "  initial begin n = qf(1); end\n"   // 2
        "endmodule\n";
    f.add(path, text);

    CHECK(hoverText(f, path, posOf(text, "qf")).find("qf(int qa, int qb)") != std::string::npos);
    CHECK(signatureLabel(f, path, posOf(text, "qf(1)", 3)) == "qf(int qa, int qb)");
    CHECK(hintLabels(f, path, 2) == std::vector<std::string>{"qa:"});
    CHECK_FALSE(hasCallCheck(f.errors.at(path)));

    // Imported, the callee is exact: the check flags the missing `qb`.
    const std::string path2 = "/use2.sv";
    const std::string text2 =
        "module um2;\n"
        "  import qp::*;\n"
        "  int n;\n"
        "  initial begin n = qf(1); end\n"
        "endmodule\n";
    f.add(path2, text2);
    CHECK(hasCallCheck(f.errors.at(path2)));
    CHECK(hintLabels(f, path2, 3) == std::vector<std::string>{"qa:"});
}

TEST_CASE("a qualified or dotted call the resolver can't follow gets no guessed formals",
          "[fallback][call]")
{
    Fx f;
    f.add("/qp.sv", "package qp; function automatic int qf(int qa, int qb); return qa; endfunction "
                    "endpackage\n");
    const std::string path = "/use.sv";
    const std::string text =
        "module um;\n"
        "  int n; unknown_t u;\n"
        "  initial begin n = nopkg::qf(1); n = u.qf(1); end\n"
        "endmodule\n";
    f.add(path, text);
    CHECK(signatureLabel(f, path, posOf(text, "qf(1)", 3)).empty());
    CHECK(signatureLabel(f, path, posOf(text, "u.qf(1)", 5)).empty());
    CHECK(hintLabels(f, path, 2).empty());
}

// --- code lens and go-to-implementation agree --------------------------------

TEST_CASE("code lens counts the overriding bodies implementation lists", "[fallback][code-lens]")
{
    Fx f;
    const std::string path = "/lens.sv";
    const std::string text =
        "class lb; virtual function void f(); endfunction endclass\n"
        "class lk1 extends lb; function void f(); endfunction endclass\n"
        "class lk2 extends lb; extern function void f(); endclass\n";
    f.add(path, text);
    const auto lenses = CodeLensProvider::getLenses(path, f.sdb);
    REQUIRE_FALSE(lenses.isNull());
    std::vector<std::string> titles;
    for (const auto& l : lenses.value()) titles.push_back(l.command->title);
    CHECK(std::find(titles.begin(), titles.end(), "overridden in 1") != titles.end());

    lsp::ImplementationParams ip;
    ip.textDocument = doc(path);
    ip.position = posOf(text, "f()");
    const auto impl = ImplementationProvider::getImplementation(ip, f.sdb, text);
    REQUIRE_FALSE(impl.isNull());
    // lb's body and lk1's: lk2 has a prototype only.
    CHECK(std::get<lsp::Array<lsp::Location>>(impl.get<lsp::Definition>()).size() == 2);
}

// --- cancellation ----------------------------------------------------------------

TEST_CASE("a cancelled request's reference search stops with RequestCancelled",
          "[cancel][references]")
{
    Fx f;
    f.add(kGuess, kGuessText);
    auto token = std::make_shared<std::atomic<bool>>(false);
    {
        cancellation::Scope scope{token};
        CHECK_FALSE(cancellation::requested());
        CHECK_FALSE(references(f, kGuess, posOf(kGuessText, "pcnt")).empty());
        token->store(true);
        CHECK(cancellation::requested());
        try {
            references(f, kGuess, posOf(kGuessText, "pcnt"));
            FAIL("no RequestError");
        } catch (const lsp::RequestError& e) {
            CHECK(e.code() == lsp::MessageError::RequestCancelled);
        }
        CHECK_THROWS_AS(renameEdits(f, kGuess, posOf(kGuessText, "pcnt")), lsp::RequestError);
    }
    // Outside the scope nothing is cancelled.
    CHECK_FALSE(cancellation::requested());
    CHECK_FALSE(references(f, kGuess, posOf(kGuessText, "pcnt")).empty());
}

TEST_CASE("a use above its declaration renames with it: declared later is no guess",
          "[fallback][rename]")
{
    Fx f;
    const std::string path = "/later.sv";
    const std::string text =
        "module lm;\n"                    // 0
        "  initial lt_local = 1;\n"       // 1
        "  int lt_local;\n"               // 2
        "endmodule\n";
    f.add(path, text);
    const auto use = posOf(text, "lt_local");
    const auto decl = posOf(text, "lt_local", 0, 1);
    const std::set<Pos> both{{use.line, use.character}, {decl.line, decl.character}};
    CHECK(renameEdits(f, path, use) == both);
    CHECK(renameEdits(f, path, decl) == both);
    CHECK_FALSE(RenameProvider::prepareRename(prepareAt(path, use), f.sdb, text).isNull());
}

TEST_CASE("a use above its declaration never renames another module's same-named symbol",
          "[fallback][rename]")
{
    Fx f;
    const std::string path = "/later2.sv";
    const std::string text =
        "module la;\n"                    // 0
        "  initial lx = 1;\n"             // 1: above la's declaration
        "  int lx;\n"                     // 2
        "endmodule\n"                     // 3
        "module lb;\n"                    // 4
        "  int lx;\n"                     // 5
        "  initial lx = 2;\n"             // 6
        "endmodule\n";
    f.add(path, text);
    const auto aUse = posOf(text, "lx");
    const auto aDecl = posOf(text, "lx", 0, 1);
    const auto bDecl = posOf(text, "lx", 0, 2);
    const auto bUse = posOf(text, "lx", 0, 3);
    const std::set<Pos> a{{aUse.line, aUse.character}, {aDecl.line, aDecl.character}};
    const std::set<Pos> b{{bDecl.line, bDecl.character}, {bUse.line, bUse.character}};
    // From a declared-later target: lb's exact hits are not its own.
    CHECK(renameEdits(f, path, aUse) == a);
    CHECK(renameEdits(f, path, aDecl) == a);
    // From an exact target: la's declared-later use is not lb's.
    CHECK(renameEdits(f, path, bDecl) == b);
    CHECK(renameEdits(f, path, bUse) == b);
    CHECK(references(f, path, aUse) == a);
    CHECK(references(f, path, bDecl) == b);
}
