#include <svfront/sv_parse.h>
#include <svfront/keywords.h>
#include "SvLexer.h"
#include "SvParser.h"
#include <antlr4-runtime.h>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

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

// The keyword a token type is, by its literal ("'logic'" -> logic); empty
// for a type that isn't a word (operators, IDENTIFIER, numbers ...).
const std::vector<std::string>& keywordOfType()
{
    static const std::vector<std::string> table = [] {
        antlr4::ANTLRInputStream empty("");
        SvLexer lexer(&empty);
        const antlr4::dfa::Vocabulary& vocab = lexer.getVocabulary();
        std::vector<std::string> t(vocab.getMaxTokenType() + 1);
        for (size_t type = 1; type < t.size(); ++type) {
            const std::string lit(vocab.getLiteralName(type));
            if (lit.size() < 3 || lit.front() != '\'' || lit.back() != '\'') continue;
            const std::string word = lit.substr(1, lit.size() - 2);
            if (isKeyword(word)) t[type] = word;
        }
        return t;
    }();
    return table;
}

// Before the parse, the tokens get what the LRM says a name is, which the
// lexer alone can't know (plan.md §6.77):
// - an escaped identifier whose text after the backslash is a simple name
//   is that name (5.6.1: `\cpu3` is cpu3) -- its text, start and column
//   move past the backslash, so every name, range and lookup sees cpu3;
// - `std` is a name (5.6.2: not a keyword), except in `std::randomize`,
//   which the grammar spells with a 'std' token. Deciding it here, not with
//   a predicate in the grammar, keeps it out of every prediction of a
//   primary that starts with a name (a predicate there cost 9% of SLL on
//   UVM);
// - inside `begin_keywords "<version>" ... `end_keywords (22.14), a word
//   that version doesn't reserve is an identifier;
// - the configuration words (`cell`, `design`, `instance`, `liblist`,
//   `library`, `use`, ...) are identifiers outside a `config` block: they
//   mean something only there (33.4), and designs use `instance` as a
//   name. A `config` token starts a block when `name ;` follows it.
void retypeTokens(antlr4::CommonTokenStream& tokens)
{
    tokens.fill();
    const auto& kw = keywordOfType();
    static const size_t stdType = [] {
        antlr4::ANTLRInputStream empty("");
        SvLexer lexer(&empty);
        const auto& vocab = lexer.getVocabulary();
        for (size_t type = 1; type <= vocab.getMaxTokenType(); ++type)
            if (vocab.getLiteralName(type) == "'std'") return type;
        return size_t{0};
    }();
    std::vector<KeywordVersion> versions; // the open `begin_keywords regions
    bool inConfig = false;
    const size_t n = tokens.size();
    auto nextDefault = [&](size_t i) -> antlr4::Token* {
        for (size_t j = i + 1; j < n; ++j)
            if (auto* t = tokens.get(j); t->getChannel() == antlr4::Token::DEFAULT_CHANNEL) return t;
        return nullptr;
    };
    for (size_t i = 0; i < n; ++i) {
        antlr4::Token* tok = tokens.get(i);
        const size_t type = tok->getType();
        if (type == SvLexer::KEYWORDS_DIRECTIVE) {
            const std::string text = tok->getText();
            if (text.rfind("`begin_keywords", 0) == 0) {
                std::string_view v(text);
                v.remove_prefix(sizeof("`begin_keywords") - 1);
                if (const size_t c = v.find("//"); c != std::string_view::npos) v = v.substr(0, c);
                const size_t b = v.find_first_not_of(" \t");
                const size_t e = v.find_last_not_of(" \t\r");
                v = b == std::string_view::npos ? std::string_view{} : v.substr(b, e - b + 1);
                // An unknown version is the preprocessor's error; the
                // region keeps the default keywords.
                versions.push_back(parseKeywordVersion(v).value_or(KeywordVersion::V1800_2023));
            } else if (!versions.empty()) {
                versions.pop_back();
            }
            continue;
        }
        if (type == SvLexer::IDENTIFIER) {
            const std::string text = tok->getText();
            if (text.size() > 1 && text[0] == '\\') {
                const std::string_view plain = plainEscapedName(text);
                if (!plain.empty()) {
                    auto* ct = dynamic_cast<antlr4::CommonToken*>(tok);
                    if (ct) {
                        ct->setText(std::string(plain));
                        ct->setStartIndex(ct->getStartIndex() + 1);
                        ct->setCharPositionInLine(ct->getCharPositionInLine() + 1);
                    }
                }
            }
            continue;
        }
        if (type == stdType && stdType != 0) {
            auto* scope = nextDefault(i);
            auto* name = scope && scope->getText() == "::" ? nextDefault(scope->getTokenIndex()) : nullptr;
            if (!(name && name->getText() == "randomize"))
                if (auto* ct = dynamic_cast<antlr4::CommonToken*>(tok)) ct->setType(SvLexer::IDENTIFIER);
            continue;
        }
        if (type >= kw.size() || kw[type].empty()) continue;
        const std::string& word = kw[type];
        bool name = !versions.empty() && !isKeyword(word, versions.back());
        if (!name && isConfigWord(word)) {
            if (word == "config" && !inConfig) {
                auto* id = nextDefault(i);
                auto* semi = id ? nextDefault(id->getTokenIndex()) : nullptr;
                if (id && id->getType() == SvLexer::IDENTIFIER && semi && semi->getText() == ";")
                    inConfig = true;
                else
                    name = true;
            } else if (word == "endconfig" && inConfig) {
                inConfig = false;
            } else if (!inConfig) {
                name = true;
            }
        }
        if (name)
            if (auto* ct = dynamic_cast<antlr4::CommonToken*>(tok)) ct->setType(SvLexer::IDENTIFIER);
    }
    tokens.seek(0);
}

// The LL stage's recovery (plan.md §6.78 S1): ANTLR's, except that a `;`
// is never deleted to repair the input. It ends the statement or
// declaration the error is in; deleting it (`x = y + ;` -> "extraneous
// input ';'") ran the expression on into the next, correct line, which got
// an error of its own and lost its declaration.
//
// Its messages say what is wrong (§6.78 S2). ANTLR lists every token that
// could have come next -- a few hundred where an expression or a name may
// start. A short list stays as ANTLR words it ("missing ')' at ';'"); a long
// one is named by what it starts: an expression, a type or a name.
class SvErrorStrategy : public antlr4::DefaultErrorStrategy {
protected:
    antlr4::Token* singleTokenDeletion(antlr4::Parser* recognizer) override {
        if (recognizer->getCurrentToken()->getText() == ";") return nullptr;
        return DefaultErrorStrategy::singleTokenDeletion(recognizer);
    }

    void reportNoViableAlternative(antlr4::Parser* recognizer,
                                   const antlr4::NoViableAltException& e) override {
        // ANTLR's "no viable alternative at input 'module bad {'" quotes the
        // whole decision's input; the error's column already points at the
        // token where no alternative fits.
        recognizer->notifyErrorListeners(e.getOffendingToken(),
                                         "syntax error at " + quoted(e.getOffendingToken()),
                                         std::make_exception_ptr(e));
    }

    void reportInputMismatch(antlr4::Parser* recognizer,
                             const antlr4::InputMismatchException& e) override {
        const auto expected = e.getExpectedTokens();
        const std::string what = category(expected);
        const std::string msg = what.empty()
                                    ? "mismatched input " + quoted(e.getOffendingToken()) +
                                          " expecting " + expected.toString(vocabulary(recognizer))
                                    : "expected " + what + " before " + quoted(e.getOffendingToken());
        recognizer->notifyErrorListeners(e.getOffendingToken(), msg, std::make_exception_ptr(e));
    }

    void reportUnwantedToken(antlr4::Parser* recognizer) override {
        if (inErrorRecoveryMode(recognizer)) return;
        beginErrorCondition(recognizer);
        antlr4::Token* t = recognizer->getCurrentToken();
        const auto expected = getExpectedTokens(recognizer);
        const std::string what = category(expected);
        const std::string msg = what.empty()
                                    ? "extraneous input " + quoted(t) + " expecting " +
                                          expected.toString(vocabulary(recognizer))
                                    : "unexpected " + quoted(t) + ": expected " + what;
        recognizer->notifyErrorListeners(t, msg, nullptr);
    }

    void reportMissingToken(antlr4::Parser* recognizer) override {
        if (inErrorRecoveryMode(recognizer)) return;
        beginErrorCondition(recognizer);
        antlr4::Token* t = recognizer->getCurrentToken();
        const auto expected = getExpectedTokens(recognizer);
        const std::string what = category(expected);
        const std::string msg = "missing " +
                                (what.empty() ? expected.toString(vocabulary(recognizer)) : what) +
                                " at " + quoted(t);
        recognizer->notifyErrorListeners(t, msg, nullptr);
    }

private:
    static const antlr4::dfa::Vocabulary& vocabulary(antlr4::Parser* recognizer) {
        return recognizer->getVocabulary();
    }

    static std::string quoted(antlr4::Token* t) {
        if (!t || t->getType() == antlr4::Token::EOF) return "end of file";
        return "'" + t->getText() + "'";
    }

    // What a long expected set starts; "" for a short one, which ANTLR's
    // list says best.
    static std::string category(const antlr4::misc::IntervalSet& expected) {
        if (expected.size() <= 8) return "";
        static const size_t logicType = [] {
            antlr4::ANTLRInputStream empty("");
            SvLexer lexer(&empty);
            const auto& vocab = lexer.getVocabulary();
            for (size_t type = 1; type <= vocab.getMaxTokenType(); ++type)
                if (vocab.getLiteralName(type) == "'logic'") return type;
            return size_t{0};
        }();
        const bool name = expected.contains(static_cast<size_t>(SvLexer::IDENTIFIER));
        // Only an expression starts with a literal; a cast (`logic'(x)`) puts
        // the type keywords in its set too, so this goes first.
        if (expected.contains(static_cast<size_t>(SvLexer::DECIMAL_NUMBER)) ||
            expected.contains(static_cast<size_t>(SvLexer::STRING_LITERAL)))
            return "an expression";
        if (name && logicType && expected.contains(logicType)) return "a type or a name";
        if (name) return "a name";
        return "";
    }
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
    retypeTokens(*out.tokens); // lexes the whole source: its errors are reported here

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
        }
    }
    if (!tree) {
        parser.setErrorHandler(std::make_shared<SvErrorStrategy>());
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
