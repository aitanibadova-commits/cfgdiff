#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

#include "x64dis/cfg.hpp"
#include "x64dis/image.hpp"

namespace cfgdiff {

// Everything the matcher knows about one function. All features are independent of the
// function's address, so they survive relinking, reordering and ASLR-style shifts.
struct FunctionInfo {
    std::uint64_t addr = 0;
    std::string name;                 // symbol name, or sub_<addr> when stripped
    bool has_symbol = false;
    x64dis::Function cfg;

    std::size_t blocks = 0, edges = 0, insns = 0;
    int complexity = 0;
    double md_index = 0;              // structural CFG signature (see features.cpp)
    std::uint64_t exact_hash = 0;     // instructions with addresses abstracted: "identical"
    std::uint64_t shape_hash = 0;     // also registers and immediates abstracted
    std::uint64_t prime_sig = 0;      // product of a prime per mnemonic (order-free)
    std::vector<std::uint64_t> block_order;                       // block starts, BFS order
    std::unordered_map<std::uint64_t, std::uint64_t> block_hash;  // exact hash per block
    std::unordered_map<std::uint32_t, std::uint16_t> trigrams;    // mnemonic 3-gram counts
    std::set<std::string> strings;    // referenced string literals
    std::set<std::string> imports;    // called PLT functions
    std::set<std::int64_t> constants; // distinctive immediates
    std::vector<std::size_t> callees, callers;   // indices into Program::functions
};

struct Program {
    std::string path;
    std::unique_ptr<x64dis::Image> elf;   // ELF or PE
    std::vector<FunctionInfo> functions;
    std::map<std::uint64_t, std::size_t> by_addr;

    static Program load(const std::string& path);
};

// Text of one instruction with addresses replaced by what they refer to (callee name, string,
// "block N"), so the same code at different addresses prints the same.
std::string normalized_text(const x64dis::Instruction& insn, const FunctionInfo& fn, const Program& prog);

}  // namespace cfgdiff
