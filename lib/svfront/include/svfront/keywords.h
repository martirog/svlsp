#pragma once
// SystemVerilog's reserved words by language version (IEEE 1800-2017
// Annex B and §22.14, plan.md §6.77).
#include <optional>
#include <string_view>

namespace svfront {

// The versions `begin_keywords names (§22.14), oldest first. 1800-2017 and
// 1800-2023 reserve the same words as 1800-2012.
enum class KeywordVersion {
    V1364_1995,
    V1364_2001_noconfig,
    V1364_2001,
    V1364_2005,
    V1800_2005,
    V1800_2009,
    V1800_2012,
    V1800_2017,
    V1800_2023,
};

// `"1800-2005"` (quotes optional) -> its version; nullopt for a name
// §22.14 doesn't list.
std::optional<KeywordVersion> parseKeywordVersion(std::string_view text);

// Whether `word` is a reserved word under `version`.
bool isKeyword(std::string_view word, KeywordVersion version = KeywordVersion::V1800_2017);

// The configuration words (`cell config design endconfig incdir include
// instance liblist library use`, §33): reserved since 1364-2001 but used
// only by a `config` block or a library map.
bool isConfigWord(std::string_view word);

// An escaped identifier's plain name (§5.6.1: `\cpu3` is cpu3): the text
// after the backslash when that is a simple identifier and not a keyword;
// empty otherwise -- `\a+b`, `\logic` and a non-escaped text have none, and
// keep their text as their name.
std::string_view plainEscapedName(std::string_view tokenText);

} // namespace svfront
