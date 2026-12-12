#pragma once

#include <string>
#include <vector>

#include "cfgdiff/program.hpp"

namespace cfgdiff {

struct Match {
    std::size_t primary, secondary;   // indices into the two programs' functions
    double similarity;                // 0..1, 1 = identical code
    double confidence;                // how trustworthy the matching step is
    std::string method;               // which step matched the pair
    bool identical;
};

struct MatchOptions {
    bool use_names = true;            // match by symbol name first when both sides have one
    double min_similarity = 0.45;     // for the fuzzy steps
};

struct DiffResult {
    std::vector<Match> matches;
    std::vector<std::size_t> unmatched_primary, unmatched_secondary;
};

// Matches functions of two versions of a program. Each step only accepts pairs that are
// unambiguous at that step, from the most reliable evidence to the least:
//   names, identical code, identical shape + CFG signature, unique string / import / constant
//   sets, call-graph neighbourhood of matched pairs, then best-pair feature similarity.
DiffResult match(const Program& a, const Program& b, const MatchOptions& opt = {});

// Feature similarity of two functions in [0, 1].
double similarity(const FunctionInfo& a, const FunctionInfo& b);

// Instruction-level diff of a matched pair: unified-diff style lines ("  ", "- ", "+ ").
std::vector<std::string> diff_function(const Program& pa, const FunctionInfo& a, const Program& pb, const FunctionInfo& b);

}  // namespace cfgdiff
