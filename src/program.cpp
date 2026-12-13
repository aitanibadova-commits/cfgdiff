#include <algorithm>
#include <cmath>
#include <cstdio>
#include <deque>

#include "cfgdiff/program.hpp"

namespace cfgdiff {

using x64dis::Instruction;
using x64dis::OpKind;
using x64dis::RegClass;

namespace {

std::uint64_t fnv(std::string_view s, std::uint64_t h = 0xcbf29ce484222325ull) {
    for (unsigned char c : s) {
        h ^= c;
        h *= 0x100000001b3ull;
    }
    return h;
}

std::uint64_t mix(std::uint64_t h, std::uint64_t v) {
    h ^= v + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2);
    return h;
}

// a stable prime per mnemonic (the 2..1000th primes, chosen by hash)
std::uint64_t mnemonic_prime(std::string_view m) {
    static const std::vector<std::uint64_t> primes = [] {
        std::vector<std::uint64_t> p;
        for (std::uint64_t n = 3; p.size() < 1024; n += 2) {
            bool ok = true;
            for (std::uint64_t d = 3; d * d <= n; d += 2)
                if (n % d == 0) { ok = false; break; }
            if (ok) p.push_back(n);
        }
        return p;
    }();
    return primes[fnv(m) % primes.size()];
}

const char* reg_kind(RegClass c) {
    switch (c) {
        case RegClass::Gpr8: case RegClass::Gpr8High: return "r8";
        case RegClass::Gpr16: return "r16";
        case RegClass::Gpr32: return "r32";
        case RegClass::Gpr64: return "r64";
        case RegClass::Xmm: return "xmm";
        case RegClass::Ymm: return "ymm";
        case RegClass::Zmm: return "zmm";
        default: return "reg";
    }
}

// Shape text: mnemonic plus operand kinds only (registers by size, no immediates), so register
// allocation changes and constant tweaks do not change it.
std::string shape_text(const Instruction& insn) {
    std::string s(insn.mnemonic);
    for (int i = 0; i < insn.op_count; ++i) {
        const auto& o = insn.ops[i];
        s += i ? "," : " ";
        switch (o.kind) {
            case OpKind::Reg: s += o.reg.cls == RegClass::Gpr64 && o.reg.num == 4 ? "rsp" : reg_kind(o.reg.cls); break;
            case OpKind::Mem: s += o.mem.base.cls == RegClass::Rip ? "[rip]" : "[m" + std::to_string(o.size) + "]"; break;
            case OpKind::Imm: s += "imm"; break;
            case OpKind::Rel: s += "rel"; break;
            default: break;
        }
    }
    return s;
}

bool is_flow_end(const Instruction& i) {
    return i.flow == x64dis::Flow::Jump || i.flow == x64dis::Flow::CondJump || i.flow == x64dis::Flow::Ret;
}

}  // namespace

std::string normalized_text(const Instruction& insn, const FunctionInfo& fn, const Program& prog) {
    std::string s(insn.mnemonic);
    if (insn.rep) s = "rep " + s;
    if (insn.lock) s = "lock " + s;
    for (int i = 0; i < insn.op_count; ++i) {
        const auto& o = insn.ops[i];
        s += i ? ", " : " ";
        if (o.kind == OpKind::Rel) {
            auto it = std::find(fn.block_order.begin(), fn.block_order.end(), o.target);
            if (it != fn.block_order.end()) {
                s += "block" + std::to_string(it - fn.block_order.begin());
            } else if (auto f = prog.elf->function_at(o.target)) {
                s += f->name.starts_with("sub_") ? "func" : f->name;
            } else if (auto p = prog.by_addr.find(o.target); p != prog.by_addr.end()) {
                const auto& callee = prog.functions[p->second];
                s += callee.has_symbol ? callee.name : "func";
            } else {
                s += "loc";
            }
            continue;
        }
        if (o.kind == OpKind::Mem && (o.mem.base.cls == RegClass::Rip || o.mem.base.cls == RegClass::Eip)) {
            if (auto str = prog.elf->string_at(o.target, 64)) {
                s += "\"" + *str + "\"";
            } else if (auto f = prog.elf->function_at(o.target)) {
                s += "&" + (f->name.starts_with("sub_") ? std::string("func") : f->name);
            } else {
                s += "[data]";
            }
            continue;
        }
        if (o.kind == OpKind::Imm) {
            // immediates that look like addresses inside the image are relocations, not constants
            const auto v = static_cast<std::uint64_t>(o.imm);
            if (prog.elf->section_at(v) && v > 0x10000) { s += "addr"; continue; }
        }
        Instruction one = insn;
        one.op_count = 1;
        one.ops[0] = o;
        one.mask = {};
        one.lock = one.rep = one.repne = false;
        one.mnemonic = "";
        std::string t = x64dis::format(one);
        s += t.substr(1);
    }
    return s;
}

namespace {

void compute_features(FunctionInfo& f, const Program& prog) {
    const auto& cfg = f.cfg;
    f.blocks = cfg.blocks.size();
    f.edges = cfg.edge_count();
    f.insns = cfg.instruction_count();
    f.complexity = cfg.cyclomatic_complexity();

    // BFS order from the entry; successors in the order the builder recorded them
    // (fall-through / not-taken first for conditional branches) for a deterministic layout.
    std::map<std::uint64_t, int> level;
    std::deque<std::uint64_t> q;
    if (cfg.blocks.count(cfg.entry)) {
        q.push_back(cfg.entry);
        level[cfg.entry] = 0;
    }
    while (!q.empty()) {
        const std::uint64_t b = q.front();
        q.pop_front();
        f.block_order.push_back(b);
        const auto& blk = cfg.blocks.at(b);
        std::vector<std::uint64_t> succ = blk.successors;
        const auto& last = blk.insns.back();
        // put the fall-through successor first
        std::stable_sort(succ.begin(), succ.end(), [&](std::uint64_t a, std::uint64_t) { return a == blk.end; });
        (void)last;
        for (auto s : succ)
            if (!level.count(s)) {
                level[s] = level[b] + 1;
                q.push_back(s);
            }
    }
    for (const auto& [a, _] : cfg.blocks)   // unreachable blocks (jump-table quirks) at the end
        if (!level.count(a)) {
            level[a] = static_cast<int>(f.block_order.size());
            f.block_order.push_back(a);
        }

    // in-/out-degrees for the MD index
    std::map<std::uint64_t, int> indeg;
    for (const auto& [a, b] : cfg.blocks)
        for (auto s : b.successors) ++indeg[s];

    // MD index (Dullien & Rolles): every edge contributes 1/sqrt of a weighted sum of the BFS
    // level of its source and the degrees of both endpoints. Equal CFGs give equal values;
    // small changes move it a little.
    double md = 0;
    for (const auto& [a, b] : cfg.blocks) {
        for (auto s : b.successors) {
            const double t = level[a] + std::sqrt(2.0) * indeg[a] + std::sqrt(3.0) * static_cast<double>(b.successors.size()) +
                             std::sqrt(5.0) * indeg[s] + std::sqrt(7.0) * static_cast<double>(cfg.blocks.at(s).successors.size());
            md += 1.0 / std::sqrt(t + 1.0);
        }
    }
    f.md_index = md;

    std::uint64_t exact = 0, shape = 0, prime = 1;
    std::vector<std::uint32_t> mn;
    for (std::uint64_t start : f.block_order) {
        const auto& blk = cfg.blocks.at(start);
        std::uint64_t bh = 0xabcdefull;
        for (const auto& insn : blk.insns) {
            const std::string text = normalized_text(insn, f, prog);
            bh = fnv(text, bh);
            shape = fnv(shape_text(insn), shape);
            prime *= mnemonic_prime(insn.mnemonic);
            mn.push_back(static_cast<std::uint32_t>(fnv(insn.mnemonic)));
            for (int k = 0; k < insn.op_count; ++k) {
                const auto& o = insn.ops[k];
                // imported functions: direct calls to PLT / jmp stubs, or calls through an IAT slot
                const bool call_import = insn.flow == x64dis::Flow::Call &&
                                         (o.kind == OpKind::Rel || (o.kind == OpKind::Mem && o.mem.base.cls == RegClass::Rip));
                if (call_import)
                    if (auto sym = prog.elf->function_at(o.target); sym && x64dis::Image::is_import(sym->name))
                        f.imports.insert(x64dis::Image::import_name(sym->name));
                if (o.kind == OpKind::Mem && o.mem.base.cls == RegClass::Rip)
                    if (auto str = prog.elf->string_at(o.target, 120)) f.strings.insert(*str);
                if (o.kind == OpKind::Imm && !is_flow_end(insn)) {
                    const std::int64_t v = o.imm;
                    if ((v > 0xff || v < -0xff) && !prog.elf->section_at(static_cast<std::uint64_t>(v))) f.constants.insert(v);
                }
            }
        }
        f.block_hash[start] = bh;
        exact = mix(exact, bh);
        // block structure is part of the identity
        exact = mix(exact, blk.successors.size());
    }
    f.exact_hash = exact;
    f.shape_hash = mix(shape, f.blocks * 31 + f.edges);
    f.prime_sig = prime;
    for (std::size_t i = 0; i + 2 < mn.size(); ++i) {
        const std::uint32_t g = mn[i] * 31u * 31u + mn[i + 1] * 31u + mn[i + 2];
        ++f.trigrams[g];
    }
}

}  // namespace

Program Program::load(const std::string& path) {
    Program p;
    p.path = path;
    p.elf = std::make_unique<x64dis::Image>(x64dis::Image::load(path));
    auto cfgs = x64dis::discover_functions(*p.elf);
    for (auto& fn : cfgs) {
        if (fn.blocks.empty()) continue;
        // PLT stubs are import trampolines, not functions of the program
        if (const auto* sec = p.elf->section_at(fn.entry); sec && sec->name.starts_with(".plt")) continue;
        if (auto sym = p.elf->function_at(fn.entry); sym && x64dis::Image::is_import(sym->name)) continue;   // PE jmp stubs
        FunctionInfo f;
        f.addr = fn.entry;
        auto sym = p.elf->function_at(fn.entry);
        f.has_symbol = sym && !sym->name.empty();
        f.name = f.has_symbol ? sym->name : fn.name;
        if (f.name.empty()) {
            char b[32];
            std::snprintf(b, sizeof b, "sub_%llx", static_cast<unsigned long long>(fn.entry));
            f.name = b;
        }
        f.cfg = std::move(fn);
        p.by_addr[f.addr] = p.functions.size();
        p.functions.push_back(std::move(f));
    }
    for (auto& f : p.functions) compute_features(f, p);
    for (std::size_t i = 0; i < p.functions.size(); ++i) {
        for (auto c : p.functions[i].cfg.callees) {
            auto it = p.by_addr.find(c);
            if (it == p.by_addr.end() || it->second == i) continue;
            p.functions[i].callees.push_back(it->second);
            p.functions[it->second].callers.push_back(i);
        }
    }
    return p;
}

}  // namespace cfgdiff
