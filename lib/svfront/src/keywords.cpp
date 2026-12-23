#include <svfront/keywords.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <string>
#include <unordered_map>

namespace svfront {

namespace {

using K = KeywordVersion;

// Every reserved word of IEEE 1800-2017 Annex B, with the first version of
// §22.14's list that reserves it. 1364-2001 is 1364-2001-noconfig plus the
// ten configuration words; 1800-2017 and 1800-2023 add none to 1800-2012.
const std::unordered_map<std::string_view, KeywordVersion>& firstVersions()
{
    static const std::unordered_map<std::string_view, KeywordVersion> table = {
        {"accept_on", K::V1800_2009},
        {"alias", K::V1800_2005},
        {"always", K::V1364_1995},
        {"always_comb", K::V1800_2005},
        {"always_ff", K::V1800_2005},
        {"always_latch", K::V1800_2005},
        {"and", K::V1364_1995},
        {"assert", K::V1800_2005},
        {"assign", K::V1364_1995},
        {"assume", K::V1800_2005},
        {"automatic", K::V1364_2001_noconfig},
        {"before", K::V1800_2005},
        {"begin", K::V1364_1995},
        {"bind", K::V1800_2005},
        {"bins", K::V1800_2005},
        {"binsof", K::V1800_2005},
        {"bit", K::V1800_2005},
        {"break", K::V1800_2005},
        {"buf", K::V1364_1995},
        {"bufif0", K::V1364_1995},
        {"bufif1", K::V1364_1995},
        {"byte", K::V1800_2005},
        {"case", K::V1364_1995},
        {"casex", K::V1364_1995},
        {"casez", K::V1364_1995},
        {"cell", K::V1364_2001},
        {"chandle", K::V1800_2005},
        {"checker", K::V1800_2009},
        {"class", K::V1800_2005},
        {"clocking", K::V1800_2005},
        {"cmos", K::V1364_1995},
        {"config", K::V1364_2001},
        {"const", K::V1800_2005},
        {"constraint", K::V1800_2005},
        {"context", K::V1800_2005},
        {"continue", K::V1800_2005},
        {"cover", K::V1800_2005},
        {"covergroup", K::V1800_2005},
        {"coverpoint", K::V1800_2005},
        {"cross", K::V1800_2005},
        {"deassign", K::V1364_1995},
        {"default", K::V1364_1995},
        {"defparam", K::V1364_1995},
        {"design", K::V1364_2001},
        {"disable", K::V1364_1995},
        {"dist", K::V1800_2005},
        {"do", K::V1800_2005},
        {"edge", K::V1364_1995},
        {"else", K::V1364_1995},
        {"end", K::V1364_1995},
        {"endcase", K::V1364_1995},
        {"endchecker", K::V1800_2009},
        {"endclass", K::V1800_2005},
        {"endclocking", K::V1800_2005},
        {"endconfig", K::V1364_2001},
        {"endfunction", K::V1364_1995},
        {"endgenerate", K::V1364_2001_noconfig},
        {"endgroup", K::V1800_2005},
        {"endinterface", K::V1800_2005},
        {"endmodule", K::V1364_1995},
        {"endpackage", K::V1800_2005},
        {"endprimitive", K::V1364_1995},
        {"endprogram", K::V1800_2005},
        {"endproperty", K::V1800_2005},
        {"endsequence", K::V1800_2005},
        {"endspecify", K::V1364_1995},
        {"endtable", K::V1364_1995},
        {"endtask", K::V1364_1995},
        {"enum", K::V1800_2005},
        {"event", K::V1364_1995},
        {"eventually", K::V1800_2009},
        {"expect", K::V1800_2005},
        {"export", K::V1800_2005},
        {"extends", K::V1800_2005},
        {"extern", K::V1800_2005},
        {"final", K::V1800_2005},
        {"first_match", K::V1800_2005},
        {"for", K::V1364_1995},
        {"force", K::V1364_1995},
        {"foreach", K::V1800_2005},
        {"forever", K::V1364_1995},
        {"fork", K::V1364_1995},
        {"forkjoin", K::V1800_2005},
        {"function", K::V1364_1995},
        {"generate", K::V1364_2001_noconfig},
        {"genvar", K::V1364_2001_noconfig},
        {"global", K::V1800_2009},
        {"highz0", K::V1364_1995},
        {"highz1", K::V1364_1995},
        {"if", K::V1364_1995},
        {"iff", K::V1800_2005},
        {"ifnone", K::V1364_1995},
        {"ignore_bins", K::V1800_2005},
        {"illegal_bins", K::V1800_2005},
        {"implements", K::V1800_2012},
        {"implies", K::V1800_2009},
        {"import", K::V1800_2005},
        {"incdir", K::V1364_2001},
        {"include", K::V1364_2001},
        {"initial", K::V1364_1995},
        {"inout", K::V1364_1995},
        {"input", K::V1364_1995},
        {"inside", K::V1800_2005},
        {"instance", K::V1364_2001},
        {"int", K::V1800_2005},
        {"integer", K::V1364_1995},
        {"interconnect", K::V1800_2012},
        {"interface", K::V1800_2005},
        {"intersect", K::V1800_2005},
        {"join", K::V1364_1995},
        {"join_any", K::V1800_2005},
        {"join_none", K::V1800_2005},
        {"large", K::V1364_1995},
        {"let", K::V1800_2009},
        {"liblist", K::V1364_2001},
        {"library", K::V1364_2001},
        {"local", K::V1800_2005},
        {"localparam", K::V1364_2001_noconfig},
        {"logic", K::V1800_2005},
        {"longint", K::V1800_2005},
        {"macromodule", K::V1364_1995},
        {"matches", K::V1800_2005},
        {"medium", K::V1364_1995},
        {"modport", K::V1800_2005},
        {"module", K::V1364_1995},
        {"nand", K::V1364_1995},
        {"negedge", K::V1364_1995},
        {"nettype", K::V1800_2012},
        {"new", K::V1800_2005},
        {"nexttime", K::V1800_2009},
        {"nmos", K::V1364_1995},
        {"nor", K::V1364_1995},
        {"noshowcancelled", K::V1364_2001_noconfig},
        {"not", K::V1364_1995},
        {"notif0", K::V1364_1995},
        {"notif1", K::V1364_1995},
        {"null", K::V1800_2005},
        {"or", K::V1364_1995},
        {"output", K::V1364_1995},
        {"package", K::V1800_2005},
        {"packed", K::V1800_2005},
        {"parameter", K::V1364_1995},
        {"pmos", K::V1364_1995},
        {"posedge", K::V1364_1995},
        {"primitive", K::V1364_1995},
        {"priority", K::V1800_2005},
        {"program", K::V1800_2005},
        {"property", K::V1800_2005},
        {"protected", K::V1800_2005},
        {"pull0", K::V1364_1995},
        {"pull1", K::V1364_1995},
        {"pulldown", K::V1364_1995},
        {"pullup", K::V1364_1995},
        {"pulsestyle_ondetect", K::V1364_2001_noconfig},
        {"pulsestyle_onevent", K::V1364_2001_noconfig},
        {"pure", K::V1800_2005},
        {"rand", K::V1800_2005},
        {"randc", K::V1800_2005},
        {"randcase", K::V1800_2005},
        {"randsequence", K::V1800_2005},
        {"rcmos", K::V1364_1995},
        {"real", K::V1364_1995},
        {"realtime", K::V1364_1995},
        {"ref", K::V1800_2005},
        {"reg", K::V1364_1995},
        {"reject_on", K::V1800_2009},
        {"release", K::V1364_1995},
        {"repeat", K::V1364_1995},
        {"restrict", K::V1800_2009},
        {"return", K::V1800_2005},
        {"rnmos", K::V1364_1995},
        {"rpmos", K::V1364_1995},
        {"rtran", K::V1364_1995},
        {"rtranif0", K::V1364_1995},
        {"rtranif1", K::V1364_1995},
        {"s_always", K::V1800_2009},
        {"s_eventually", K::V1800_2009},
        {"s_nexttime", K::V1800_2009},
        {"s_until", K::V1800_2009},
        {"s_until_with", K::V1800_2009},
        {"scalared", K::V1364_1995},
        {"sequence", K::V1800_2005},
        {"shortint", K::V1800_2005},
        {"shortreal", K::V1800_2005},
        {"showcancelled", K::V1364_2001_noconfig},
        {"signed", K::V1364_2001_noconfig},
        {"small", K::V1364_1995},
        {"soft", K::V1800_2012},
        {"solve", K::V1800_2005},
        {"specify", K::V1364_1995},
        {"specparam", K::V1364_1995},
        {"static", K::V1800_2005},
        {"string", K::V1800_2005},
        {"strong", K::V1800_2009},
        {"strong0", K::V1364_1995},
        {"strong1", K::V1364_1995},
        {"struct", K::V1800_2005},
        {"super", K::V1800_2005},
        {"supply0", K::V1364_1995},
        {"supply1", K::V1364_1995},
        {"sync_accept_on", K::V1800_2009},
        {"sync_reject_on", K::V1800_2009},
        {"table", K::V1364_1995},
        {"tagged", K::V1800_2005},
        {"task", K::V1364_1995},
        {"this", K::V1800_2005},
        {"throughout", K::V1800_2005},
        {"time", K::V1364_1995},
        {"timeprecision", K::V1800_2005},
        {"timeunit", K::V1800_2005},
        {"tran", K::V1364_1995},
        {"tranif0", K::V1364_1995},
        {"tranif1", K::V1364_1995},
        {"tri", K::V1364_1995},
        {"tri0", K::V1364_1995},
        {"tri1", K::V1364_1995},
        {"triand", K::V1364_1995},
        {"trior", K::V1364_1995},
        {"trireg", K::V1364_1995},
        {"type", K::V1800_2005},
        {"typedef", K::V1800_2005},
        {"union", K::V1800_2005},
        {"unique", K::V1800_2005},
        {"unique0", K::V1800_2009},
        {"unsigned", K::V1364_2001_noconfig},
        {"until", K::V1800_2009},
        {"until_with", K::V1800_2009},
        {"untyped", K::V1800_2009},
        {"use", K::V1364_2001},
        {"uwire", K::V1364_2005},
        {"var", K::V1800_2005},
        {"vectored", K::V1364_1995},
        {"virtual", K::V1800_2005},
        {"void", K::V1800_2005},
        {"wait", K::V1364_1995},
        {"wait_order", K::V1800_2005},
        {"wand", K::V1364_1995},
        {"weak", K::V1800_2009},
        {"weak0", K::V1364_1995},
        {"weak1", K::V1364_1995},
        {"while", K::V1364_1995},
        {"wildcard", K::V1800_2005},
        {"wire", K::V1364_1995},
        {"with", K::V1800_2005},
        {"within", K::V1800_2005},
        {"wor", K::V1364_1995},
        {"xnor", K::V1364_1995},
        {"xor", K::V1364_1995}
    };
    return table;
}

// The 1364-2001 words that only a configuration or a library map uses
// (§33): not reserved by "1364-2001-noconfig".
bool isConfigOnly(std::string_view w)
{
    static const std::array<std::string_view, 10> words = {
        "cell", "config", "design", "endconfig", "incdir",
        "include", "instance", "liblist", "library", "use"};
    return std::find(words.begin(), words.end(), w) != words.end();
}

bool isSimpleIdentifier(std::string_view s)
{
    if (s.empty() || !(std::isalpha(static_cast<unsigned char>(s[0])) || s[0] == '_')) return false;
    return std::all_of(s.begin() + 1, s.end(), [](char c) {
        return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '$';
    });
}

} // namespace

std::optional<KeywordVersion> parseKeywordVersion(std::string_view text)
{
    // The directive's argument, quotes included or not.
    if (text.size() >= 2 && text.front() == '"' && text.back() == '"')
        text = text.substr(1, text.size() - 2);
    static const std::pair<std::string_view, KeywordVersion> names[] = {
        {"1364-1995", K::V1364_1995},          {"1364-2001", K::V1364_2001},
        {"1364-2001-noconfig", K::V1364_2001_noconfig}, {"1364-2005", K::V1364_2005},
        {"1800-2005", K::V1800_2005},          {"1800-2009", K::V1800_2009},
        {"1800-2012", K::V1800_2012},          {"1800-2017", K::V1800_2017},
        {"1800-2023", K::V1800_2023}};
    for (const auto& [name, version] : names)
        if (text == name) return version;
    return std::nullopt;
}

bool isKeyword(std::string_view word, KeywordVersion version)
{
    const auto& table = firstVersions();
    const auto it = table.find(word);
    if (it == table.end()) return false;
    if (version == K::V1364_2001_noconfig && isConfigOnly(word)) return false;
    // 1364-2001-noconfig sits before 1364-2001 in the enum; a later version
    // than noconfig reserves the config words again.
    return static_cast<int>(it->second) <= static_cast<int>(version);
}

bool isConfigWord(std::string_view word) { return isConfigOnly(word); }

std::string_view plainEscapedName(std::string_view tokenText)
{
    if (tokenText.size() < 2 || tokenText[0] != '\\') return {};
    const std::string_view rest = tokenText.substr(1);
    if (!isSimpleIdentifier(rest) || isKeyword(rest)) return {};
    return rest;
}

} // namespace svfront
