#pragma once
// The members of a covergroup's, coverpoint's and cross's built-in
// `option` and `type_option` (IEEE 1800-2017 19.7, Tables 19-1 to 19-4;
// plan.md §6.72). One table drives completion, hover and the walker's
// `coverage` diagnostics.

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

// The syntactic level an option is set at (Tables 19-2 and 19-4).
enum CoverageLevel : uint8_t {
    COV_COVERGROUP = 1,
    COV_COVERPOINT = 2,
    COV_CROSS      = 4,
    COV_ANY        = COV_COVERGROUP | COV_COVERPOINT | COV_CROSS,
};

struct CoverageOption {
    std::string_view name;
    std::string_view type;          // as hover shows it
    std::string_view defaultValue;
    uint8_t          levels;        // CoverageLevel bits it may be set at
    // Only in the covergroup definition, never procedurally (19.7, 19.7.1).
    bool             definitionOnly;
    std::string_view description;   // the LRM's, shortened
};

// Table 19-1 (instance options, `option.<m> = expression`), levels from
// Table 19-2.
inline constexpr CoverageOption COVERAGE_INSTANCE_OPTIONS[] = {
    {"name", "string", "unique name", COV_COVERGROUP, false,
     "A name for the covergroup instance. If unspecified, the tool generates a unique name "
     "for each instance."},
    {"weight", "int", "1", COV_ANY, false,
     "At the covergroup level, the weight of this instance in the overall instance coverage "
     "of the simulation; at a coverpoint or cross, its weight in the instance coverage of "
     "the enclosing covergroup. A non-negative integral value."},
    {"goal", "int", "100", COV_ANY, false,
     "The target goal for a covergroup instance, or for a coverpoint or cross of an "
     "instance."},
    {"comment", "string", "\"\"", COV_ANY, false,
     "A comment saved in the coverage database and included in the coverage report, with "
     "the covergroup instance or its coverpoint or cross."},
    {"at_least", "int", "1", COV_ANY, false,
     "Minimum number of hits for each bin: a bin hit fewer times is not covered. At the "
     "covergroup level, the default for its coverpoints and crosses."},
    {"auto_bin_max", "int", "64", COV_COVERGROUP | COV_COVERPOINT, true,
     "Maximum number of automatically created bins when a coverpoint defines no bins. At "
     "the covergroup level, the default for its coverpoints."},
    {"cross_num_print_missing", "int", "0", COV_COVERGROUP | COV_CROSS, false,
     "Number of missing (not covered) cross product bins saved to the coverage database "
     "and printed in the coverage report. At the covergroup level, the default for its "
     "crosses."},
    {"detect_overlap", "bit", "0", COV_COVERGROUP | COV_COVERPOINT, true,
     "When true, a warning is issued if the range lists (or transition lists) of two bins "
     "of a coverpoint overlap. At the covergroup level, the default for its coverpoints."},
    {"per_instance", "bit", "0", COV_COVERGROUP, true,
     "When true, this instance's coverage is saved in the coverage database and included "
     "in the coverage report, besides its contribution to the covergroup type's."},
    {"get_inst_coverage", "bit", "0", COV_COVERGROUP, true,
     "Only with the merge_instances type option: enables per-instance tracking by "
     "get_inst_coverage(). When false, get_inst_coverage() returns get_coverage()'s "
     "value."},
};

// Table 19-3 (type options, `type_option.<m> = constant_expression`),
// levels from Table 19-4.
inline constexpr CoverageOption COVERAGE_TYPE_OPTIONS[] = {
    {"weight", "int", "1", COV_ANY, false,
     "At the covergroup level, the weight of this covergroup in the overall cumulative "
     "(type) coverage of the saved database; at a coverpoint or cross, its weight in the "
     "cumulative coverage of the enclosing covergroup. A non-negative integral constant."},
    {"goal", "int", "100", COV_ANY, false,
     "The target goal for a covergroup type, or for a coverpoint or cross of a covergroup "
     "type."},
    {"comment", "string", "\"\"", COV_ANY, false,
     "A comment saved in the coverage database and included in the coverage report, with "
     "the covergroup type or its coverpoint or cross."},
    {"strobe", "bit", "0", COV_COVERGROUP, true,
     "When true, all samples happen at the end of the time slot, like the $strobe system "
     "task."},
    {"merge_instances", "bit", "0", COV_COVERGROUP, false,
     "When true, type coverage is the union of all instances' coverage; when false, the "
     "weighted average of the instances'."},
    {"distribute_first", "bit", "0", COV_COVERGROUP, false,
     "When true, values are distributed to the bins before the with_covergroup_expression "
     "is applied."},
};

// `option` (false) or `type_option` (true)'s members.
inline std::span<const CoverageOption> coverageOptions(bool typeOption)
{
    if (typeOption) return COVERAGE_TYPE_OPTIONS;
    return COVERAGE_INSTANCE_OPTIONS;
}

inline const CoverageOption* findCoverageOption(bool typeOption, std::string_view name)
{
    for (const auto& o : coverageOptions(typeOption))
        if (o.name == name) return &o;
    return nullptr;
}

// "covergroup", "coverpoint" or "cross" for one level bit.
inline std::string_view coverageLevelName(CoverageLevel level)
{
    switch (level) {
    case COV_COVERPOINT: return "coverpoint";
    case COV_CROSS:      return "cross";
    default:             return "covergroup";
    }
}

// A resolver-only receiver tag for an `option` / `type_option` value
// (plan.md §6.72 S3): "$cov_option/<level>/<d|p>" or
// "$cov_type_option/...". `procedural` (p) is a use outside the
// covergroup definition, where the definition-only members are not offered.
struct CoverageOptionTag {
    bool          typeOption = false;
    CoverageLevel level      = COV_COVERGROUP;
    bool          procedural = false;
};

inline std::string coverageOptionTag(const CoverageOptionTag& t)
{
    std::string s = t.typeOption ? "$cov_type_option/" : "$cov_option/";
    s += static_cast<char>('0' + t.level);
    s += t.procedural ? "/p" : "/d";
    return s;
}

inline std::optional<CoverageOptionTag> parseCoverageOptionTag(std::string_view s)
{
    CoverageOptionTag t;
    if (s.rfind("$cov_type_option/", 0) == 0) {
        t.typeOption = true;
        s.remove_prefix(17);
    } else if (s.rfind("$cov_option/", 0) == 0) {
        s.remove_prefix(12);
    } else {
        return std::nullopt;
    }
    if (s.size() != 3 || s[1] != '/') return std::nullopt;
    const int level = s[0] - '0';
    if (level != COV_COVERGROUP && level != COV_COVERPOINT && level != COV_CROSS)
        return std::nullopt;
    t.level      = static_cast<CoverageLevel>(level);
    t.procedural = s[2] == 'p';
    return t;
}

// `option` or `type_option`.
inline bool isCoverageOptionHead(std::string_view name)
{
    return name == "option" || name == "type_option";
}
