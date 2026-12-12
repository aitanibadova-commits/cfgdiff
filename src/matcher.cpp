#include "cfgdiff/matcher.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <map>
#include <unordered_map>

namespace cfgdiff {

namespace {

double ratio(double x, double y) {
    if (x == 0 && y == 0) return 1.0;
    return std::min(x, y) / std::max(x, y);
}

double weighted_jaccard(const std::unordered_map<std::uint32_t, std::uint16_t>& a,
                        const std::unordered_map<std::uint32_t, std::uint16_t>& b) {
    if (a.empty() && b.empty()) return 1.0;
    double inter = 0, uni = 0;
    for (const auto& [k, va] : a) {
        auto it = b.find(k);
        const double vb = it == b.end() ? 0 : it->second;
        inter += std::min<double>(va, vb);
        uni += std::max<double>(va, vb);
    }
    for (const auto& [k, vb] : b)
        if (!a.count(k)) uni += vb;
    return uni == 0 ? 1.0 : inter / uni;
}

template <typename T>
double set_jaccard(const std::set<T>& a, const std::set<T>& b) {
    if (a.empty() && b.empty()) return 1.0;
    std::size_t inter = 0;
    for (const auto& x : a) inter += b.count(x);
    return static_cast<double>(inter) / static_cast<double>(a.size() + b.size() - inter);
}

struct State {
    const Program& a;
    const Program& b;
    const MatchOptions& opt;
    std::vector<long> a_to_b, b_to_a;
    std::vector<Match> matches;

    State(const Program& pa, const Program& pb, const MatchOptions& o)
        : a(pa), b(pb), opt(o), a_to_b(pa.functions.size(), -1), b_to_a(pb.functions.size(), -1) {}

    bool free_a(std::size_t i) const { return a_to_b[i] < 0; }
    bool free_b(std::size_t j) const { return b_to_a[j] < 0; }

    void accept(std::size_t i, std::size_t j, const std::string& method, double confidence) {
        if (!free_a(i) || !free_b(j)) return;
        a_to_b[i] = static_cast<long>(j);
        b_to_a[j] = static_cast<long>(i);
        const auto& fa = a.functions[i];
        const auto& fb = b.functions[j];
        const bool same = fa.exact_hash == fb.exact_hash;
        matches.push_back({i, j, same ? 1.0 : similarity(fa, fb), confidence, method, same});
    }

    // Pair up functions whose key is unique among the unmatched functions of both programs.
    template <typename KeyFn>
    std::size_t unique_key_step(const std::string& method, double confidence, KeyFn key) {
        std::map<std::string, std::vector<std::size_t>> ka, kb;
        for (std::size_t i = 0; i < a.functions.size(); ++i)
            if (free_a(i))
                if (auto k = key(a.functions[i]); !k.empty()) ka[k].push_back(i);
        for (std::size_t j = 0; j < b.functions.size(); ++j)
            if (free_b(j))
                if (auto k = key(b.functions[j]); !k.empty()) kb[k].push_back(j);
        std::size_t n = 0;
        for (const auto& [k, va] : ka) {
            auto it = kb.find(k);
            if (va.size() == 1 && it != kb.end() && it->second.size() == 1) {
                accept(va[0], it->second[0], method, confidence);
                ++n;
            }
        }
        return n;
    }

    // Within a small candidate set on each side, accept mutually best pairs above a threshold.
    std::size_t best_pairs(const std::vector<std::size_t>& ca, const std::vector<std::size_t>& cb, const std::string& method,
                           double threshold) {
        std::vector<std::size_t> fa, fb;
        for (auto i : ca) if (free_a(i)) fa.push_back(i);
        for (auto j : cb) if (free_b(j)) fb.push_back(j);
        if (fa.empty() || fb.empty()) return 0;
        std::vector<std::vector<double>> s(fa.size(), std::vector<double>(fb.size()));
        for (std::size_t x = 0; x < fa.size(); ++x)
            for (std::size_t y = 0; y < fb.size(); ++y) s[x][y] = score(fa[x], fb[y]);
        std::size_t n = 0;
        for (std::size_t x = 0; x < fa.size(); ++x) {
            std::size_t by = 0;
            for (std::size_t y = 1; y < fb.size(); ++y)
                if (s[x][y] > s[x][by]) by = y;
            if (s[x][by] < threshold) continue;
            if (similarity(a.functions[fa[x]], b.functions[fb[by]]) < 0.38) continue;   // context alone is not enough
            bool mutual = true;
            for (std::size_t x2 = 0; x2 < fa.size(); ++x2)
                if (x2 != x && s[x2][by] >= s[x][by]) mutual = false;
            if (mutual && free_a(fa[x]) && free_b(fb[by]) && globally_best(fa[x], fb[by], s[x][by])) {
                accept(fa[x], fb[by], method, s[x][by]);
                ++n;
            }
        }
        return n;
    }

    // Feature similarity plus call-graph consistency: the share of already matched callees and
    // callers of i whose partners are callees / callers of j. Look-alike functions with
    // different neighbours are separated by this term.
    double score(std::size_t i, std::size_t j) const {
        const auto& fa = a.functions[i];
        const auto& fb = b.functions[j];
        double s = similarity(fa, fb);
        auto consistency = [&](const std::vector<std::size_t>& na, const std::vector<std::size_t>& nb) -> double {
            std::size_t matched = 0, agree = 0;
            for (auto x : na) {
                if (a_to_b[x] < 0) continue;
                ++matched;
                if (std::find(nb.begin(), nb.end(), static_cast<std::size_t>(a_to_b[x])) != nb.end()) ++agree;
            }
            std::size_t matched_b = 0;
            for (auto y : nb) matched_b += b_to_a[y] >= 0;
            const std::size_t denom = std::max(matched, matched_b);
            return denom ? static_cast<double>(agree) / static_cast<double>(denom) : -1.0;
        };
        const double callees = consistency(fa.callees, fb.callees);
        const double callers = consistency(fa.callers, fb.callers);
        double ctx = 0, w = 0;
        if (callees >= 0) { ctx += callees; w += 1; }
        if (callers >= 0) { ctx += callers; w += 1; }
        if (w > 0) s = 0.75 * s + 0.25 * (ctx / w);
        return s;
    }

    // A locally mutual-best pair can still be wrong when the real partner lies outside the local
    // candidate set: require that no free function of similar size on either side scores higher.
    bool globally_best(std::size_t i, std::size_t j, double s_ij) const {
        const auto& fa = a.functions[i];
        const auto& fb = b.functions[j];
        auto near_size = [](const FunctionInfo& x, const FunctionInfo& y) {
            return y.insns * 2 + 2 >= x.insns && x.insns * 2 + 2 >= y.insns;
        };
        for (std::size_t j2 = 0; j2 < b.functions.size(); ++j2)
            if (j2 != j && free_b(j2) && near_size(fa, b.functions[j2]) && score(i, j2) > s_ij) return false;
        for (std::size_t i2 = 0; i2 < a.functions.size(); ++i2)
            if (i2 != i && free_a(i2) && near_size(a.functions[i2], fb) && score(i2, j) > s_ij) return false;
        return true;
    }

    // Matched pairs vouch for their neighbours: callees and callers of a matched pair are
    // compared only with each other, which disambiguates small look-alike functions.
    std::size_t propagate() {
        std::size_t total = 0, n;
        do {
            n = 0;
            const std::size_t count = matches.size();
            for (std::size_t m = 0; m < count; ++m) {
                const auto& fa = a.functions[matches[m].primary];
                const auto& fb = b.functions[matches[m].secondary];
                n += best_pairs(fa.callees, fb.callees, "call graph (callees)", opt.min_similarity);
                n += best_pairs(fa.callers, fb.callers, "call graph (callers)", opt.min_similarity);
            }
            total += n;
        } while (n);
        return total;
    }

    // Last resort: global mutual-best matching among remaining functions of similar size.
    void global_similarity() {
        std::vector<std::size_t> ra, rb;
        for (std::size_t i = 0; i < a.functions.size(); ++i) if (free_a(i)) ra.push_back(i);
        for (std::size_t j = 0; j < b.functions.size(); ++j) if (free_b(j)) rb.push_back(j);
        if (ra.empty() || rb.empty()) return;
        // candidate pairs: within a factor of two in instruction count
        struct Cand { double s; std::size_t i, j; };
        std::vector<Cand> cands;
        std::sort(rb.begin(), rb.end(), [&](auto x, auto y) { return b.functions[x].insns < b.functions[y].insns; });
        for (auto i : ra) {
            const double n = static_cast<double>(a.functions[i].insns);
            auto lo = std::lower_bound(rb.begin(), rb.end(), n / 2, [&](std::size_t j, double v) { return static_cast<double>(b.functions[j].insns) < v; });
            for (auto it = lo; it != rb.end() && static_cast<double>(b.functions[*it].insns) <= n * 2 + 2; ++it) {
                const double s = score(i, *it);
                if (s >= opt.min_similarity + 0.15) cands.push_back({s, i, *it});
            }
        }
        std::sort(cands.begin(), cands.end(), [](const Cand& x, const Cand& y) { return x.s > y.s; });
        for (const auto& c : cands)
            if (free_a(c.i) && free_b(c.j)) accept(c.i, c.j, "global similarity", c.s * 0.8);
    }
};

std::string hex_key(std::uint64_t v) {
    char b[24];
    std::snprintf(b, sizeof b, "%016llx", static_cast<unsigned long long>(v));
    return b;
}

template <typename T>
std::string join_set(const std::set<T>& s) {
    std::string k;
    for (const auto& x : s) {
        if constexpr (std::is_same_v<T, std::string>) k += x;
        else k += std::to_string(x);
        k += '\x1f';
    }
    return k;
}

}  // namespace

double similarity(const FunctionInfo& a, const FunctionInfo& b) {
    if (a.exact_hash == b.exact_hash) return 1.0;
    const double grams = weighted_jaccard(a.trigrams, b.trigrams);
    const double size = 0.5 * ratio(static_cast<double>(a.blocks), static_cast<double>(b.blocks)) +
                        0.5 * ratio(static_cast<double>(a.insns), static_cast<double>(b.insns));
    const double edges = ratio(static_cast<double>(a.edges), static_cast<double>(b.edges));
    const double md = 1.0 / (1.0 + 4.0 * std::fabs(a.md_index - b.md_index));
    double s = 0.45 * grams + 0.2 * size + 0.1 * edges + 0.15 * md;
    // shared references are strong evidence when present
    double refs = 0, w = 0;
    if (!a.strings.empty() || !b.strings.empty()) { refs += set_jaccard(a.strings, b.strings); w += 1; }
    if (!a.imports.empty() || !b.imports.empty()) { refs += set_jaccard(a.imports, b.imports); w += 1; }
    if (!a.constants.empty() || !b.constants.empty()) { refs += set_jaccard(a.constants, b.constants); w += 1; }
    s += w > 0 ? 0.1 * refs / w : 0.1 * grams;
    return std::min(s, 0.999);   // 1.0 is reserved for identical code
}

DiffResult match(const Program& a, const Program& b, const MatchOptions& opt) {
    State st(a, b, opt);
    if (opt.use_names) {
        st.unique_key_step("symbol name", 1.0, [](const FunctionInfo& f) { return f.has_symbol ? f.name : std::string(); });
        // GCC clones (.isra.N, .part.N, .constprop.N, .cold) of the same source function
        st.unique_key_step("symbol base name", 0.95, [](const FunctionInfo& f) {
            if (!f.has_symbol) return std::string();
            return f.name.substr(0, f.name.find('.'));
        });
    }
    st.unique_key_step("identical code", 1.0, [](const FunctionInfo& f) { return f.insns >= 4 ? hex_key(f.exact_hash) : std::string(); });
    st.unique_key_step("identical shape and CFG", 0.95, [](const FunctionInfo& f) {
        if (f.insns < 6) return std::string();
        char key[64];
        std::snprintf(key, sizeof key, "%016llx/%.9f", static_cast<unsigned long long>(f.shape_hash), f.md_index);
        return std::string(key);
    });
    st.unique_key_step("string references", 0.9, [](const FunctionInfo& f) { return f.strings.empty() ? std::string() : join_set(f.strings); });
    st.unique_key_step("prime signature and CFG", 0.85, [](const FunctionInfo& f) {
        if (f.insns < 10) return std::string();
        char key[64];
        std::snprintf(key, sizeof key, "%016llx/%zu/%zu", static_cast<unsigned long long>(f.prime_sig), f.blocks, f.edges);
        return std::string(key);
    });
    st.unique_key_step("imports and constants", 0.8, [](const FunctionInfo& f) {
        if (f.imports.empty() && f.constants.size() < 2) return std::string();
        return join_set(f.imports) + "|" + join_set(f.constants);
    });
    st.propagate();
    st.unique_key_step("small identical code", 0.7, [](const FunctionInfo& f) { return hex_key(f.exact_hash); });
    st.global_similarity();
    st.propagate();

    DiffResult r;
    r.matches = std::move(st.matches);
    for (std::size_t i = 0; i < a.functions.size(); ++i) if (st.free_a(i)) r.unmatched_primary.push_back(i);
    for (std::size_t j = 0; j < b.functions.size(); ++j) if (st.free_b(j)) r.unmatched_secondary.push_back(j);
    std::sort(r.matches.begin(), r.matches.end(), [](const Match& x, const Match& y) {
        if (x.identical != y.identical) return !x.identical;
        return x.similarity < y.similarity;
    });
    return r;
}

std::vector<std::string> diff_function(const Program& pa, const FunctionInfo& a, const Program& pb, const FunctionInfo& b) {
    auto lines = [](const Program& p, const FunctionInfo& f) {
        std::vector<std::pair<std::string, std::string>> v;   // (normalized, display)
        for (std::size_t k = 0; k < f.block_order.size(); ++k) {
            const auto& blk = f.cfg.blocks.at(f.block_order[k]);
            v.push_back({"block" + std::to_string(k) + ":", "block" + std::to_string(k) + ":"});
            for (const auto& insn : blk.insns) {
                char addr[24];
                std::snprintf(addr, sizeof addr, "%8llx  ", static_cast<unsigned long long>(insn.address));
                const std::string t = normalized_text(insn, f, p);
                v.push_back({t, std::string(addr) + t});
            }
        }
        return v;
    };
    const auto la = lines(pa, a), lb = lines(pb, b);
    const std::size_t n = la.size(), m = lb.size();
    std::vector<std::string> out;
    if (n * m > 25'000'000) {
        out.push_back("(function too large for an instruction-level diff)");
        return out;
    }
    // LCS table
    std::vector<std::vector<std::uint32_t>> d(n + 1, std::vector<std::uint32_t>(m + 1, 0));
    for (std::size_t i = n; i-- > 0;)
        for (std::size_t j = m; j-- > 0;)
            d[i][j] = la[i].first == lb[j].first ? d[i + 1][j + 1] + 1 : std::max(d[i + 1][j], d[i][j + 1]);
    std::size_t i = 0, j = 0;
    while (i < n || j < m) {
        if (i < n && j < m && la[i].first == lb[j].first) {
            out.push_back("  " + la[i].second);
            ++i;
            ++j;
        } else if (j < m && (i == n || d[i][j + 1] >= d[i + 1][j])) {
            out.push_back("+ " + lb[j].second);
            ++j;
        } else {
            out.push_back("- " + la[i].second);
            ++i;
        }
    }
    return out;
}

}  // namespace cfgdiff
