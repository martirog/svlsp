#pragma once
#include <svfront/source_map.h>
#include <memory>
#include <string>
#include <vector>

// The parse on its own (plan.md §6.47 S2): preprocessed SystemVerilog in,
// a parse tree and the syntax errors out, with no svlsp records. The tree
// walker (sv_tree_walker.h) is one user; the preprocessor/parser library
// split out of svlsp (svfront) offers this to others.

namespace antlr4 {
class ANTLRInputStream;
class CommonTokenStream;
namespace tree {
class ParseTree;
}
} // namespace antlr4
class SvLexer;
class SvParser;

namespace svfront {

// How ANTLR predicts (plan.md §6.33 C2). TwoStage, what svlsp uses: SLL,
// and if that finds a syntax error, a full LL parse from the start -- the
// grammar is SLL-clean, so a file without errors never pays for LL, and a
// file with errors gets LL's error recovery and messages. LL and SLL alone
// are for the grammar tools (tools/) and tests.
enum class ParsePrediction { TwoStage, LL, SLL };

// A parsed source: the ANTLR objects the tree lives in, and the errors.
// The tree's nodes belong to `parser`, and the token stream holds every
// token (hidden ones too), so all of it lives as long as this object.
// Move-only; moving it keeps `tree` valid (the objects are on the heap),
// and leaves the moved-from object empty (`tree` null).
struct ParsedSource {
    std::unique_ptr<antlr4::ANTLRInputStream>  input;
    std::unique_ptr<SvLexer>                   lexer;
    std::unique_ptr<antlr4::CommonTokenStream> tokens;
    std::unique_ptr<SvParser>                  parser;
    antlr4::tree::ParseTree*                   tree = nullptr; // `source_text`; null only when
                                                               // default-constructed or moved from
    // The lexer's and the parser's syntax errors, in original source
    // coordinates through the source map; `code` is "".
    std::vector<ParseError>                    parseErrors;

    ParsedSource();
    ParsedSource(ParsedSource&&) noexcept;
    ParsedSource& operator=(ParsedSource&&) noexcept;
    ParsedSource(const ParsedSource&) = delete;
    ParsedSource& operator=(const ParsedSource&) = delete;
    ~ParsedSource();
};

// Parses `source` (already through CompilerDirectiveStripper and
// SvPreprocessor) from `source_text`. `sourceMap` has one SourceLine per
// line of `source` (empty: positions are `source`'s own). A syntax error
// never stops the parse: the tree covers the whole source, with ANTLR's
// error recovery where it had to.
ParsedSource parseSource(const std::string& source,
                         const std::vector<SourceLine>& sourceMap = {},
                         ParsePrediction prediction = ParsePrediction::TwoStage);

} // namespace svfront
