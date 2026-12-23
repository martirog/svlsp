#pragma once
#include <lsp/messages.h>
#include <optional>
#include <string>
#include <vector>
#include "db/symbol_database.h"

// Shared utilities used by LSP feature providers.

// Map a ParseRecordKind string ("Module", "Signal", …) to lsp::SymbolKind.
lsp::SymbolKind        symbolKindFor(const std::string& kind);

// Map a ParseRecordKind string to lsp::CompletionItemKind.
lsp::CompletionItemKind completionKindFor(const std::string& kind);
// As above, but a forward typedef (`typedef class C;`) is the kind it
// declares: Class, Interface, Enum or Struct.
lsp::CompletionItemKind completionKindFor(const SymbolRow& row);

// Extract the identifier token at (line, character) in text.
// line and character are 0-based (LSP convention).
// Returns "" when the position is out of range or not on an identifier character.
std::string wordAtPosition(const std::string& text, unsigned line, unsigned character);

// The escaped identifier (LRM 5.6.1: `\` up to white space) at `offset`, as
// [begin, end) from its backslash, when it is a name only the escape can
// spell (`\a+b`, `\bus[0]`, `\logic`). nullopt elsewhere -- `\cpu3` is the
// name cpu3, which an ordinary identifier scan finds (plan.md §6.77 S2).
std::optional<std::pair<size_t, size_t>> escapedSpanAt(const std::string& text, size_t offset);

// The identifier characters immediately before (line, character) -- the
// part of the word under the cursor that has been typed, which is what
// completion filters by (an LSP client replaces only that part).
std::string wordBeforePosition(const std::string& text, unsigned line, unsigned character);

// Build an LSP Range spanning one identifier.
// line1 is 1-based (ParseRecord convention); col0 is 0-based.
lsp::Range makeRange(int line1, int col0, int nameLen);

// Build a file:// DocumentUri from a filesystem path, kept as given but
// absolutized (a relative path against the server's cwd, which is why
// stored paths must already be absolute -- plan.md §6.33 C8). Symlinks are
// not resolved (lsp::FileUri::fromPath would): a path stored from a client
// URI must map back to that same URI.
lsp::DocumentUri pathToUri(const std::string& path);

// The URI the client knows stored path `path` by (plan.md §6.40 D6): paths
// inside svlsp are canonical, and the client's own name for the file (or
// for a directory above it) is used when it sent one. Every URI in a
// response or notification goes through this; pathToUri is for the
// server's own keys.
lsp::DocumentUri clientUri(const std::string& path);

// Pick the best match among same-named symbols for hover/definition, given the
// path of the file the request originated in. `rows` must be non-empty.
// 1. A same-file match always wins (existing behavior).
// 2. Otherwise, prefer a "declaration-like" kind (Module/Interface/Program/
//    Package/Class/Function/Task) over a "data-like" one (Signal/Port/
//    Parameter/Macro) — defense-in-depth against `findSymbolsByName`'s
//    alphabetical-by-path tiebreak picking an unrelated same-named variable
//    over the intended definition on an unlucky name collision.
// 3. Otherwise, the first row (caller's existing path,line order).
const SymbolRow* pickBestSymbol(const std::vector<SymbolRow>& rows, const std::string& curPath);

// One segment of a dot-completion chain: a bare identifier ("foo"), a call
// ("get_child(...)" -- argument text is never captured, only the identifier
// and the fact that it was called matter for resolution), or an indexed
// access ("arr[i][j]" -- indexDepth counts the consecutive bracket groups,
// 2 here; index expression text is never captured either, only how many
// there are, plan.md §6.15). isCall and indexDepth > 0 never both apply to
// the same segment (indexing directly off a call's result is out of scope
// for §6.15 -- see dotCompletionContext's own doc comment).
struct ChainSegment {
    std::string name;
    bool        isCall;
    int         indexDepth = 0;
    // Segment 0 only: the `A::B` it is written under (`uvm_factory::get()`,
    // `pkg::cfg`; plan.md §6.44 S4), leftmost first. Empty for a bare name.
    std::vector<std::string> qualifier{};
};

// A dot/member-access completion context: `segments` is the chain of
// identifiers/calls before the triggering '.' (segments[0] is leftmost —
// e.g. "foo.bar." is [{"foo",false},{"bar",false}]), `prefix` is whatever
// partial member name has been typed after the last '.' (possibly empty,
// e.g. right after `foo.`). A single-identifier chain like `foo.` is just
// a 1-segment case, not a separate concept.
struct DotCompletion {
    std::vector<ChainSegment> segments;
    std::string               prefix;
};

// Detects a dot-completion context at (line, character): a chain of
// identifiers, calls, and/or indexed accesses immediately preceded by a '.'
// (e.g. "foo.b|" -> segments=[{"foo",false,0}], prefix="b"; "a().b().c|" ->
// segments=[{"a",true,0},{"b",true,0}], prefix="c"; "arr[i][j].m|" ->
// segments=[{"arr",false,2}], prefix="m" -- one segment, not two, since
// there's no '.' between the bracket groups). Returns std::nullopt when the
// cursor isn't in one: no '.' immediately before the prefix identifier, or
// nothing identifier/call/index-like before some '.' in the chain either (a
// bare "." with no object).
//
// Walks left one segment at a time: a segment ending in ')' is read as a
// call by paren-balance-matching back to the '(' (nested calls and
// string-literal arguments containing '.'/'(' /')' are handled -- the
// balance walk tracks a minimal in-string state so `foo("a.b").c` isn't
// confused by the dot inside the string), then reads the identifier
// immediately before that '('; a segment ending in ']' is read as an
// indexed access the same way, bracket-matching back to '[' and repeating
// for each further consecutive ']' immediately to its left (same in-string
// tracking, so `aa["a.b"].c` isn't confused either), then reads the
// identifier immediately before the leftmost '['; anything else reads as a
// plain identifier. A segment ending in ')' preceded by a further ']', or
// vice versa (indexing a call's own result), is not supported -- fails
// closed the same as any other unrecognized shape, plan.md §6.15 leaves
// this as a distinct follow-up. Each segment's own left edge is checked for
// a preceding '.' to decide whether to continue the chain leftward or stop
// (segment 0 reached). Whitespace before a call's own '(' is tolerated;
// whitespace around the chain's '.'s is not (matches this function's
// pre-existing convention). Segment 0 may be `::`-qualified
// (ChainSegment::qualifier, read as scopeCompletionContext reads one); a
// `::` before it that isn't a readable qualifier fails closed.
std::optional<DotCompletion> dotCompletionContext(
    const std::string& text, unsigned line, unsigned character);

// A `::` scope completion context (plan.md §6.44 S1): `qualifier` is the
// `A::B` chain before the last `::` (leftmost first; `$unit`, `std` and a
// specialized `C#(...)` kept as their bare names), `prefix` the partial
// name typed after it (possibly empty).
struct ScopeCompletion {
    std::vector<std::string> qualifier;
    std::string              prefix;
    // "function" / "task" when the qualifier is an out-of-block method
    // header's (`function void C::|`, plan.md §6.44 S5), else "".
    std::string              outOfBlock{};
};

// Detects `pkg::he|`, `C::|`, `pkg::C#(int)::|`, `$unit::|` at (line,
// character). Whitespace and line breaks are allowed around each `::`, a
// segment's `#(...)` parameters are skipped. nullopt for anything else,
// notably a single `:` (`a ? b : c`, `begin : lbl`, `[3:0]`).
std::optional<ScopeCompletion> scopeCompletionContext(
    const std::string& text, unsigned line, unsigned character);

// "function" or "task" when the text before offset `pos` (where a method
// name's `C::` qualifier starts) is an out-of-block method header's start:
// that keyword, then optional qualifiers (`static`, `automatic`, `virtual`)
// and a return type (keywords, a possibly `::`-qualified or `#(...)`-
// specialized type name, packed dimensions). "" otherwise -- a statement
// (`x = C::`, `return C::`) is never a header.
std::string outOfBlockKeywordBefore(const std::string& text, size_t pos);

// Inverse of a position->offset conversion (each LSP feature provider that
// needs one keeps its own local `toOffset`, e.g. signature_help.cpp): converts
// a flat 0-based byte offset into `text` back to a 0-based (line, character)
// LSP position. Used by signature_help.cpp to re-enter dotCompletionContext
// at a call's own name (see resolveChain's own doc comment below) starting
// from a byte offset (`findEnclosingParen`'s own coordinate system) rather
// than a (line, character) pair. Clamps to the last valid position if
// `offset` is beyond `text`'s end, rather than asserting -- callers here
// always derive `offset` from a position already known to be valid, but
// there is no reason to crash on a hypothetical off-by-one instead of
// degrading gracefully.
lsp::Position positionForOffset(const std::string& text, size_t offset);

// positionForOffset's forward direction: the byte offset of a 0-based
// (line, character) position, or std::nullopt past the end of `text`.
std::optional<size_t> offsetForPosition(const std::string& text, unsigned line,
                                        unsigned character);

// Peels `depth` container-dimension layers off the front of a layered
// `detail` string (plan.md §6.15) -- see completion.cpp's original
// doc comment (unchanged, only relocated here in plan.md §6.27 so
// signature_help.cpp's dotted-call resolution can share it too) for the
// full rationale. depth <= 0 is a no-op.
std::string peelDimensionLayers(const std::string& detail, int depth);

// A function/task argument's (Port row's) value type in Signal's layered
// detail form (plan.md §6.15), so it can be a dot receiver: direction
// dropped, `#(...)` dropped, string/event mapped to their tags, and the
// unpacked dimensions recorded after PARAM_DEFAULT_VALUE_SEP turned into
// container tags, outermost first ("ref C\x1F[$]" -> "$queue:C"). A `[...]`
// whose content starts with a built-in type keyword (or is `*`) is an
// associative array; any other sized one is fixed-size, the way the
// grammar itself reads `[N]`.
std::string portValueType(const std::string& detail);

// A row's detail for display (hover, completion, document symbols): a
// Port's PARAM_DEFAULT_VALUE_SEP removed ("int = 8", "ref C[$]"); any other
// row's detail unchanged.
std::string displayDetail(const SymbolRow& row);

// plan.md §6.73: a function declared without a return type, or with only
// signing and packed dimensions (`function f`, `function [7:0] f`,
// `function signed [3:0] f`), returns `logic` with them (LRM 13.4). Its
// stored detail is what was written ("", "[7:0]", "signed[3:0]");
// displayDetail shows the type. Never a constructor.
bool isImplicitReturnType(const SymbolRow& row);
// "logic", "logic [7:0]", "logic signed [3:0]" for such a detail.
std::string implicitReturnType(const std::string& detail);

// A function/task argument's (Port row's) label: "<direction> <type>
// <name>[<unpacked dims>][ = <default>]" ("int width = 8", "ref C q[$]"),
// from the detail's PARAM_DEFAULT_VALUE_SEP split (see enterTf_port_item,
// sv_tree_walker.cpp). A module/interface/program port's detail has no
// separator and reads "<direction> <name>".
std::string portLabel(const SymbolRow& port);

// A Function/Task's signature, in parts (plan.md §6.46 S1): `ret` the
// displayed return type (empty for a task, a constructor or an implicit
// one; a `void` function keeps `void`) and `params` its arguments'
// portLabels. A caller may map `ret` and `params` (substituteFormals) before
// formatting.
struct CallableSignature {
    std::string              name;
    std::string              ret;
    std::vector<std::string> params;
    bool                     isTask = false;
};

// `row` (a Function or Task) and its ports as SymbolDatabase::portsOf
// returns them, in order.
CallableSignature callableSignature(const SymbolRow& row, const std::vector<SymbolRow>& ports);

// "(int a, int b)"; "()" with no arguments.
std::string paramList(const CallableSignature& sig);

// "int f(int a, int b)", "task run(uvm_phase phase)", "new(string name)".
// Without `taskKeyword` a task reads "run(uvm_phase phase)" (hover, whose
// header names the kind already).
std::string signatureLine(const CallableSignature& sig, bool taskKeyword = true);

// signatureLine laid out one argument per line, for a signature too long
// for one (hover past 80 characters):
//   void f(
//       int a,
//       int b)
std::string signatureBlock(const CallableSignature& sig);

// A scope chain for display (hover, workspace symbols): unnamed block
// segments ("@<line>.<col>", plan.md §6.30) removed, so "m::f::@12.4" reads
// "m::f"; a named block's label stays.
std::string displayScope(const std::string& scope);

// A layered detail split into its layers, outermost first, on single ':'
// only ("$queue:p::C" -> {"$queue", "p::C"}); "" gives {""}.
std::vector<std::string> splitLayers(const std::string& detail);

// The member names a Modport / Clocking row's detail lists
// ("input data, import drive, clocking cb" -> data, drive, cb), in order.
std::vector<std::string> viewMemberNames(const std::string& detail);

// True for a container-dimension layer tag ($queue, $assoc_array,
// $dynamic_array, $fixed_array).
bool isContainerDimensionTag(const std::string& layer);

// The outermost layer of a (possibly layered) detail string -- what
// container/element-tag dispatch (builtinMethodsFor) keys off. Splits on a
// single ':' only, so a `pkg::`-qualified type name (plan.md §6.30 step A)
// is one layer. A single-layer detail is returned unchanged.
std::string firstTypeLayer(const std::string& detail);

// True when a receiver's type text (ReceiverType::builtin) is a language
// type -- a `$` container/type tag, a built-in class (mailbox, semaphore,
// process) or a scalar/string/event keyword -- rather than a type name that
// resolved to nothing. Its members come from the built-in tables, so a
// member name on it is never looked for among the project's declarations
// (plan.md §6.76 S2).
bool isBuiltinType(const std::string& typeText);

// A lexical hit for a whole-identifier text search (findIdentifierOccurrences
// below) -- 0-based LSP line/character of the occurrence's first character.
struct TextOccurrence {
    int line;
    int character;
};

// Every whole-identifier occurrence of `name` in `text` -- used by
// ReferencesProvider/RenameProvider (there is no reference-tracking table,
// only declarations, so both fall back to this). A lexical scan only: skips
// `//` and `/* */` comments and `"..."` string literals (same in-string
// escape handling as the preprocessor's own macro-argument scanning) so a
// same-named identifier inside one of those is never reported, but it is
// NOT scope-aware -- two unrelated declarations sharing a name (e.g. two
// classes both named `Packet` in different files) are indistinguishable
// from here and both match. `name` must be a plain identifier (no `::`/`.`);
// an empty `name` returns {}.
std::vector<TextOccurrence> findIdentifierOccurrences(
    const std::string& text, const std::string& name);

// True if the '(' at `parenPos` opens a named port/parameter connection's
// own parens (`.name(` where the '.' starts a fresh argument, i.e. follows
// '(' or ',' or the start of text), as opposed to a nested call like
// `obj.get(`. Moved here from signature_help.cpp for plan.md §6.30's
// resolver, which needs the same distinction.
bool isNamedConnectionParen(const std::string& text, size_t parenPos);

// The enclosing '(' of the argument list `offset` sits inside, walking
// backward with a paren-depth counter and skipping named connections' own
// parens (see isNamedConnectionParen). Not comment/string-aware.
std::optional<size_t> findEnclosingParen(const std::string& text, size_t offset);

// `text` with every comment and string-literal body replaced by spaces
// (newlines and the quotes themselves kept), so offsets are unchanged.
std::string blankCommentsAndStrings(const std::string& text);

// True when a cursor at `offset` (between text[offset-1] and text[offset])
// is inside a comment or a string literal -- same scanner as
// blankCommentsAndStrings.
bool insideCommentOrString(const std::string& text, size_t offset);

// A symbol's doc comment (plan.md §6.31). An extern method's prototype and
// its out-of-class body are one method: whichever of the two is documented
// supplies the doc for both.
std::string symbolDoc(SymbolDatabase& db, const SymbolRow& row);

// `doc` as markdown with its line breaks kept (each one a hard break).
std::string docMarkdown(const std::string& doc);
