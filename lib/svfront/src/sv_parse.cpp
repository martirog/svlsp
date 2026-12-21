#include <svfront/sv_parse.h>
#include "SvLexer.h"
#include "SvParser.h"
#include <antlr4-runtime.h>
#include <utility>

namespace svfront {

namespace {

// Collects ANTLR4 syntax errors into ParseError[], through the source map.
class SvErrorListener : public antlr4::BaseErrorListener {
public:
    explicit SvErrorListener(const std::vector<SourceLine>& sourceMap)
        : m_sourceMap(sourceMap) {}

    void syntaxError(antlr4::Recognizer* /*recognizer*/,
                     antlr4::Token* /*offendingSymbol*/,
                     size_t line, size_t charPositionInLine,
                     const std::string& msg,
                     std::exception_ptr /*e*/) override {
        auto [file, origLine] = translateLine(static_cast<int>(line), m_sourceMap);
        int origCol = translateColumn(static_cast<int>(line),
                                      static_cast<int>(charPositionInLine), m_sourceMap);
        m_errors.push_back({origLine, origCol, msg, file});
    }

    std::vector<ParseError> take() { return std::move(m_errors); }

private:
    const std::vector<SourceLine>& m_sourceMap;
    std::vector<ParseError> m_errors;
};

} // namespace

ParsedSource::ParsedSource() = default;

ParsedSource::ParsedSource(ParsedSource&& other) noexcept
    : input(std::move(other.input)), lexer(std::move(other.lexer)),
      tokens(std::move(other.tokens)), parser(std::move(other.parser)),
      tree(std::exchange(other.tree, nullptr)), parseErrors(std::move(other.parseErrors))
{}

// Not the defaulted one: that moves members in declaration order, freeing
// this object's old input while its old lexer, tokens and parser still
// point at it. Drop the old objects in reverse first, as the destructor does.
ParsedSource& ParsedSource::operator=(ParsedSource&& other) noexcept
{
    if (this == &other) return *this;
    tree = nullptr;
    parser.reset();
    tokens.reset();
    lexer.reset();
    input.reset();
    input = std::move(other.input);
    lexer = std::move(other.lexer);
    tokens = std::move(other.tokens);
    parser = std::move(other.parser);
    tree = std::exchange(other.tree, nullptr);
    parseErrors = std::move(other.parseErrors);
    return *this;
}

ParsedSource::~ParsedSource() = default;

ParsedSource parseSource(const std::string& source,
                         const std::vector<SourceLine>& sourceMap,
                         ParsePrediction prediction)
{
    ParsedSource out;
    out.input = std::make_unique<antlr4::ANTLRInputStream>(source);
    out.lexer = std::make_unique<SvLexer>(out.input.get());
    out.tokens = std::make_unique<antlr4::CommonTokenStream>(out.lexer.get());
    out.parser = std::make_unique<SvParser>(out.tokens.get());
    SvLexer& lexer = *out.lexer;
    SvParser& parser = *out.parser;
    auto* simulator = parser.getInterpreter<antlr4::atn::ParserATNSimulator>();

    SvErrorListener errListener(sourceMap);
    lexer.removeErrorListeners();
    lexer.addErrorListener(&errListener);
    parser.removeErrorListeners();

    antlr4::tree::ParseTree* tree = nullptr;
    if (prediction == ParsePrediction::TwoStage) {
        // The first syntax error cancels the SLL parse (it is not reported:
        // the generated rules report before the strategy's recover throws,
        // hence no parser listener yet); the lexer's errors are reported
        // once, as each token is lexed only once.
        simulator->setPredictionMode(antlr4::atn::PredictionMode::SLL);
        parser.setErrorHandler(std::make_shared<antlr4::BailErrorStrategy>());
        try {
            tree = parser.source_text();
        } catch (const antlr4::ParseCancellationException&) {
            parser.reset();
            parser.setErrorHandler(std::make_shared<antlr4::DefaultErrorStrategy>());
        }
    }
    if (!tree) {
        simulator->setPredictionMode(prediction == ParsePrediction::SLL
                                         ? antlr4::atn::PredictionMode::SLL
                                         : antlr4::atn::PredictionMode::LL);
        parser.addErrorListener(&errListener);
        tree = parser.source_text();
    }
    // The listener dies here: nothing may report to it afterwards. The parse
    // ran to EOF, so the token stream already holds every token.
    lexer.removeErrorListeners();
    parser.removeErrorListeners();

    out.tree = tree;
    out.parseErrors = errListener.take();
    return out;
}

} // namespace svfront
