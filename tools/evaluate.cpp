// Measures matching accuracy on stripped binaries using the unstripped builds as ground truth.
//
//   cfgdiff-eval old-stripped new-stripped old-with-symbols new-with-symbols
//
// Stripping does not move code, so the symbol at an address in the unstripped file names the
// function at the same address in the stripped one. Two functions are a true pair when their
// names are equal (and unique in each binary).
#include <cstdio>
#include <cstdlib>
#include <map>
#include <string>

#include "cfgdiff/matcher.hpp"

using namespace cfgdiff;

int main(int argc, char** argv) {
    if (argc != 5) {
        std::fputs("usage: cfgdiff-eval <old-stripped> <new-stripped> <old-symbols> <new-symbols>\n", stderr);
        return 2;
    }
    const Program a = Program::load(argv[1]);
    const Program b = Program::load(argv[2]);
    const auto ea = x64dis::ElfFile::load(argv[3]);
    const auto eb = x64dis::ElfFile::load(argv[4]);

    auto truth = [](const Program& p, const x64dis::ElfFile& e) {
        std::map<std::size_t, std::string> names;
        std::map<std::string, int> count;
        for (std::size_t i = 0; i < p.functions.size(); ++i)
            if (auto s = e.function_at(p.functions[i].addr)) {
                // GCC clone suffixes (.part.N, .isra.N, .constprop.N, .cold) name the same
                // source function differently between builds
                std::string n = s->name;
                if (auto dot = n.find('.'); dot != std::string::npos) n.resize(dot);
                names[i] = n;
                ++count[n];
            }
        for (auto it = names.begin(); it != names.end();) it = count[it->second] > 1 ? names.erase(it) : std::next(it);
        return names;
    };
    const auto na = truth(a, ea), nb = truth(b, eb);
    std::map<std::string, std::size_t> b_by_name;
    for (const auto& [j, n] : nb) b_by_name[n] = j;

    std::size_t pairs_in_truth = 0;
    for (const auto& [i, n] : na) pairs_in_truth += b_by_name.count(n);

    MatchOptions opt;
    opt.use_names = false;
    const DiffResult r = match(a, b, opt);

    struct Stat { std::size_t total = 0, correct = 0, judged = 0; };
    std::map<std::string, Stat> by_method;
    Stat all;
    std::size_t identical_ok = 0, changed_ok = 0, changed_total = 0;
    for (const auto& m : r.matches) {
        auto ia = na.find(m.primary);
        auto ib = nb.find(m.secondary);
        Stat& s = by_method[m.method];
        ++s.total;
        ++all.total;
        if (ia == na.end() || ib == nb.end()) continue;   // no ground truth for this pair
        ++s.judged;
        ++all.judged;
        if (ia->second != ib->second && std::getenv("CFGDIFF_EVAL_VERBOSE"))
            std::printf("wrong: %-28s -> %-28s sim %.3f  %s  (%zu insns -> %zu)\n", ia->second.c_str(), ib->second.c_str(),
                        m.similarity, m.method.c_str(), a.functions[m.primary].insns, b.functions[m.secondary].insns);
        if (ia->second == ib->second) {
            ++s.correct;
            ++all.correct;
            if (m.identical) ++identical_ok;
            else ++changed_ok;
        }
        if (!m.identical) ++changed_total;
    }
    std::printf("functions: %zu (old), %zu (new); %zu true pairs by name\n", a.functions.size(), b.functions.size(), pairs_in_truth);
    std::printf("matched:   %zu pairs, %zu with ground truth\n\n", all.total, all.judged);
    std::printf("%-28s %8s %8s %10s\n", "method", "matches", "judged", "precision");
    for (const auto& [m, s] : by_method)
        std::printf("%-28s %8zu %8zu %9.2f%%\n", m.c_str(), s.total, s.judged, s.judged ? 100.0 * s.correct / s.judged : 0.0);
    std::printf("\nprecision: %.2f%%  (%zu of %zu judged pairs are correct)\n", 100.0 * all.correct / std::max<std::size_t>(1, all.judged), all.correct, all.judged);
    std::printf("recall:    %.2f%%  (%zu of %zu true pairs found)\n", 100.0 * all.correct / std::max<std::size_t>(1, pairs_in_truth), all.correct, pairs_in_truth);
    std::printf("correct identical: %zu, correct changed: %zu (of %zu changed-pair matches)\n", identical_ok, changed_ok, changed_total);
    return 0;
}
