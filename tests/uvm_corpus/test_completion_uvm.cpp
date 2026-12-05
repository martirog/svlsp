#include <catch2/catch_test_macros.hpp>
#include "lsp/completion.h"
#include "lsp/fuzzy_match.h"
#include "uvm_corpus_fixture.h"
#include <algorithm>

// textDocument/completion against the real, full UVM corpus DB. First cut --
// this feature wasn't part of session 3's already-validated manual query
// set, so coverage here started intentionally lighter than hover/definition/
// documentSymbol/workspaceSymbol: 2 scenarios, both anchored on real,
// well-known top-level UVM classes rather than an exhaustive sweep.
//
// Broadened (handoff.md "Not yet done" #8): the original 2 scenarios only
// ever exercised exact/contiguous-prefix filtering. Neither the empty-prefix
// path (`rows.empty()` early return, unranked full candidate list) nor true
// fuzzy/skip-tolerant scoring (fuzzy_match.h's actual reason for existing)
// had ever been run against real, full-corpus-scale data (~14k+ symbols) --
// only tiny synthetic DBs (test_completion.cpp) or a single small fixture
// file (tests/integration/fixtures/fuzzy_completion.sv). Both gaps are
// concrete (a correctness or perf/ordering issue specific to real scale
// wouldn't show up in either of those), so 2 more scenarios below close
// them; still not an exhaustive sweep.

namespace {

lsp::CompletionParams makeParams(const std::string& relPath, unsigned line, unsigned col) {
    lsp::CompletionParams p;
    p.textDocument.uri   = uriForRelPath(relPath);
    p.position.line      = line;
    p.position.character = col;
    return p;
}

bool hasItem(const lsp::Array<lsp::CompletionItem>& items, std::string_view name) {
    return std::any_of(items.begin(), items.end(),
                       [&](const auto& i){ return i.label == name; });
}

} // namespace

TEST_CASE("completion: cursor on a fully-typed real class name includes that class",
          "[uvm_corpus][completion]") {
    const std::string text = readCorpusFile("base/uvm_component.svh");
    // Line 59 (1-based) -> 0-based 58; end of "uvm_component" is column 27
    // (starts at 14, 13 characters long).
    auto result = CompletionProvider::getCompletion(makeParams("base/uvm_component.svh", 58, 27), uvmCorpusDb(), text);
    REQUIRE_FALSE(result.isNull());
    auto& items = result.get<lsp::Array<lsp::CompletionItem>>();
    CHECK(hasItem(items, "uvm_component"));
}

TEST_CASE("completion: a real known file + a synthetic partial prefix filters to matching real symbols",
          "[uvm_corpus][completion]") {
    // path/line are a real, DB-known position (so findSymbolsVisibleAt has a
    // real scope chain to work from); docText is a synthetic string
    // simulating the user mid-typing "uvm_comp" -- CompletionProvider
    // doesn't cross-validate docText against what's actually in the DB for
    // that path (matching how tests/unit/lsp/test_completion.cpp's own
    // existing cases work), only uses it to extract the typed prefix.
    // wordAtPosition indexes into docText by (line, col), so docText needs
    // 58 lines before the one actually being tested to line up with the
    // real line=58 used for the scope lookup below.
    const std::string text = std::string(58, '\n') + "  uvm_comp";
    auto result = CompletionProvider::getCompletion(makeParams("base/uvm_component.svh", 58, 10), uvmCorpusDb(), text);
    REQUIRE_FALSE(result.isNull());
    auto& items = result.get<lsp::Array<lsp::CompletionItem>>();
    CHECK(hasItem(items, "uvm_component"));
    // Completion fuzzy-filters (a case-insensitive subsequence match), so
    // besides the true prefix matches it offers non-prefix matches from the
    // rest of uvm_pkg, visible here since the include context (plan.md
    // §6.30, "Follow-up: include context") -- only those declared before
    // this line in the package's include order, though: not
    // uvm_port_component (base/uvm_port_base.svh, included later, with no
    // forward typedef before this file; plan.md §6.30, "Follow-up: forward
    // typedefs and declare-before-use"). Every item must match, and every
    // prefix match must rank ahead of every other match.
    CHECK_FALSE(hasItem(items, "uvm_port_component"));
    std::string lastPrefixSort, firstOtherSort;
    for (const auto& item : items) {
        const std::string label(item.label);
        CHECK(fuzzyScore(label, "uvm_comp").has_value());
        const std::string sort = item.sortText.value_or("");
        if (label.rfind("uvm_comp", 0) == 0)
            lastPrefixSort = std::max(lastPrefixSort, sort);
        else if (firstOtherSort.empty() || sort < firstOtherSort)
            firstOtherSort = sort;
    }
    REQUIRE_FALSE(lastPrefixSort.empty());
    REQUIRE_FALSE(firstOtherSort.empty());
    CHECK(lastPrefixSort < firstOtherSort);
}

TEST_CASE("completion: empty prefix at real scope returns the full unranked candidate list",
          "[uvm_corpus][completion]") {
    // Line 60, the first line of uvm_component's body, with no typed
    // prefix -- exercises findSymbolsVisibleAt's real result set for this
    // one file at real corpus scale (base/uvm_component.svh alone declares
    // 100+ extern methods, each with an out-of-class `uvm_component::name`
    // body definition elsewhere in the same file -- see the note on
    // cross-file visibility below) flowing through completely unfiltered,
    // unlike every other scenario in this file.
    //
    // Until column-granular scopes (plan.md §6.30) this case sat on line 59,
    // the class header, at column 0: now that is before the class name, in
    // package uvm_pkg -- the package-level case below pins that position.
    //
    // docText is synthetic so the prefix is truly empty whatever the real
    // line holds (wordAtPosition walks left off an id char, see
    // symbol_utils.h).
    const std::string docText = std::string(59, '\n') + " ";
    auto result = CompletionProvider::getCompletion(makeParams("base/uvm_component.svh", 59, 0), uvmCorpusDb(), docText);
    REQUIRE_FALSE(result.isNull());
    auto& items = result.get<lsp::Array<lsp::CompletionItem>>();

    // Pinned (plan.md §6.30, "an ancestor's `local` members"): 331 -> 324,
    // the 7 `local` members of uvm_report_object (m_rh_set, m_rh_init) and
    // uvm_object (m_pack, m_unpack_pre, m_unpack_post, m_leaf_name,
    // m_inst_id) are no longer offered in uvm_component. Then 324 -> 325
    // (plan.md §6.32): the `class` keyword, legal in a class body (nested
    // classes). Then 325 -> 1042 (plan.md §6.30, "Follow-up: include
    // context"): every uvm_pkg member from every included file, not only
    // this file's -- the package-level case below minus the 7 keywords
    // not legal in a class body, plus the class's 254 own and inherited
    // members. Then 1042 -> 714 (plan.md §6.30, "Follow-up: forward
    // typedefs and declare-before-use"): the 328 uvm_pkg names declared
    // after this line in the package's include order, with no forward
    // typedef before it, are no longer offered -- each checked against the
    // corpus include_sites to come later.
    CHECK(items.size() == 714);
    CHECK_FALSE(hasItem(items, "endpackage"));
    CHECK(hasItem(items, "uvm_report_object"));       // an earlier included file
    CHECK_FALSE(hasItem(items, "uvm_port_component")); // a later one
    CHECK(hasItem(items, "class"));
    CHECK_FALSE(hasItem(items, "m_inst_id"));
    CHECK(hasItem(items, "m_inst_count")); // static protected: still offered
    CHECK(hasItem(items, "uvm_component"));
    // "get_children" is an extern method: prototype at line 117, body
    // `function void uvm_component::get_children(...)` at line 1847, after
    // `endclass`. Since plan.md §6.30 step D both rows are scoped
    // uvm_pkg::uvm_component (the body used to be recorded at uvm_pkg
    // level), and this anchor is in the class body -- so this checks the
    // class's members are visible here.
    CHECK(hasItem(items, "get_children"));
    // No typed prefix -> no ranking, so sortText must be left unset.
    for (const auto& item : items) {
        CHECK(item.sortText.value_or("").empty());
    }
}

TEST_CASE("completion: empty prefix in the package, before a class name, offers uvm_pkg but "
          "not the class's members",
          "[uvm_corpus][completion]") {
    // Line 59 at column 0: `virtual class uvm_component ...` -- the class
    // scope starts at its name (column 14), so this position is in package
    // uvm_pkg, the scope this file is `include'd in (plan.md §6.30,
    // "Follow-up: include context"). Every uvm_pkg member from every
    // included file is offered, none of uvm_component's.
    const std::string docText = std::string(58, '\n') + " ";
    auto result = CompletionProvider::getCompletion(makeParams("base/uvm_component.svh", 58, 0), uvmCorpusDb(), docText);
    REQUIRE_FALSE(result.isNull());
    auto& items = result.get<lsp::Array<lsp::CompletionItem>>();
    // 795 -> 467 (plan.md §6.30, "Follow-up: forward typedefs and
    // declare-before-use"): the same 328 later names as in the class body.
    CHECK(items.size() == 467);
    CHECK(hasItem(items, "endpackage"));
    CHECK(hasItem(items, "uvm_component"));
    CHECK(hasItem(items, "uvm_report_object"));        // an earlier included file
    CHECK_FALSE(hasItem(items, "uvm_port_component")); // a later one
    CHECK_FALSE(hasItem(items, "uvm_sequencer"));      // likewise
    CHECK_FALSE(hasItem(items, "get_children"));
    CHECK_FALSE(hasItem(items, "m_inst_count"));
}

TEST_CASE("completion: true fuzzy (skip-tolerant, non-prefix) pattern matches a real class name",
          "[uvm_corpus][completion]") {
    // "uvmcmpnt" is a subsequence of "uvm_component" (u-v-m-_-c-o-m-p-o-n-e-n-t,
    // skipping '_','o','o','e','n') but not a prefix of it -- only
    // fuzzyScore's actual skip-tolerant subsequence matching (not
    // exact/contiguous-prefix filtering, which is all the scenarios above
    // exercise) can find it.
    //
    // Reuses the same-file anchor as the scenarios above. uvm_pkg members
    // declared in other files are visible here too (the include context,
    // plan.md §6.30) -- the package-level empty-prefix case checks those.
    const std::string docText = std::string(58, '\n') + "  uvmcmpnt";
    auto result = CompletionProvider::getCompletion(makeParams("base/uvm_component.svh", 58, 10), uvmCorpusDb(), docText);
    REQUIRE_FALSE(result.isNull());
    auto& items = result.get<lsp::Array<lsp::CompletionItem>>();
    CHECK(hasItem(items, "uvm_component"));
}

TEST_CASE("completion: dot completion offers local/protected members only where the cursor's "
          "class may access them",
          "[uvm_corpus][completion][access]") {
    // `this.` inside uvm_component::m_set_full_name's out-of-class body
    // (line 1962): its own local members and uvm_object's protected
    // m_inst_count, but not uvm_object's local m_inst_id.
    {
        const std::string docText = std::string(1961, '\n') + "    this.";
        auto result = CompletionProvider::getCompletion(
            makeParams("base/uvm_component.svh", 1961, 9), uvmCorpusDb(), docText);
        REQUIRE_FALSE(result.isNull());
        auto& items = result.get<lsp::Array<lsp::CompletionItem>>();
        CHECK(hasItem(items, "m_tr_h"));
        CHECK(hasItem(items, "m_inst_count"));
        CHECK(hasItem(items, "get_name"));
        CHECK_FALSE(hasItem(items, "m_inst_id"));
    }
    // `comp.` on uvm_port_base::new's local `uvm_component comp` (line 300):
    // uvm_port_base isn't a uvm_object, so only public members.
    {
        const std::string docText = std::string(299, '\n') + "    comp.";
        auto result = CompletionProvider::getCompletion(
            makeParams("base/uvm_port_base.svh", 299, 9), uvmCorpusDb(), docText);
        REQUIRE_FALSE(result.isNull());
        auto& items = result.get<lsp::Array<lsp::CompletionItem>>();
        CHECK(hasItem(items, "get_name"));
        CHECK(hasItem(items, "get_children"));
        CHECK_FALSE(hasItem(items, "m_tr_h"));
        CHECK_FALSE(hasItem(items, "m_inst_count"));
        CHECK_FALSE(hasItem(items, "m_inst_id"));
    }
}

TEST_CASE("completion: a function argument is a dot receiver, its dimensions included",
          "[uvm_corpus][completion][port]") {
    // uvm_component::get_children(ref uvm_component children[$]) -- the
    // out-of-class body at line 1847; line 1850 is inside it.
    auto itemsAt = [](const std::string& probe) {
        const std::string docText = std::string(1849, '\n') + probe;
        auto result = CompletionProvider::getCompletion(
            makeParams("base/uvm_component.svh", 1849, static_cast<unsigned>(probe.size())),
            uvmCorpusDb(), docText);
        REQUIRE_FALSE(result.isNull());
        return result.get<lsp::Array<lsp::CompletionItem>>();
    };
    const auto queue = itemsAt("    children.");
    CHECK(hasItem(queue, "push_back"));
    CHECK_FALSE(hasItem(queue, "get_name"));
    const auto elem = itemsAt("    children[0].");
    CHECK(hasItem(elem, "get_name"));
    CHECK(hasItem(elem, "m_tr_h")); // uvm_component's own local: cursor is inside it
    CHECK_FALSE(hasItem(elem, "push_back"));
}

TEST_CASE("completion: a `uvm_do constraint argument offers the randomized sequence's members "
          "(plan.md §6.49 S2)",
          "[uvm_corpus][completion][s49]") {
    // uvm_reg_bit_bash_seq::body (line 260); line 262 is inside it. reg_seq
    // is a uvm_reg_single_bit_bash_seq, whose `rg` the constraint names.
    // `uvm_do(SEQ_OR_ITEM, SEQR, PRIORITY, CONSTRAINTS) -> `uvm_rand_send ->
    // SEQ_OR_ITEM.randomize() with CONSTRAINTS.
    auto itemsAt = [](const std::string& probe) {
        const size_t col = probe.find('|');
        const std::string text = std::string(261, '\n') + probe.substr(0, col) + probe.substr(col + 1);
        auto result = CompletionProvider::getCompletion(
            makeParams("reg/sequences/uvm_reg_bit_bash_seq.svh", 261, static_cast<unsigned>(col)),
            uvmCorpusDb(), text);
        REQUIRE_FALSE(result.isNull());
        return result.get<lsp::Array<lsp::CompletionItem>>();
    };
    const auto viaMacro = itemsAt("      `uvm_do(reg_seq,,, { r| })");
    CHECK(hasItem(viaMacro, "rg"));
    const auto inline_ = itemsAt("      void'(reg_seq.randomize() with { r| });");
    CHECK(hasItem(inline_, "rg"));
    const auto plain = itemsAt("      r|");
    CHECK_FALSE(hasItem(plain, "rg")); // not a member of the cursor's class
}
