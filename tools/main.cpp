// cfgdiff: compare two builds of an x86-64 ELF program function by function.
#include <cstdio>
#include <cstring>
#include <string>

#include <unistd.h>

#include "cfgdiff/matcher.hpp"

using namespace cfgdiff;

namespace {

void usage() {
    std::fputs(
        "usage: cfgdiff [options] <old-binary> <new-binary>\n"
        "\n"
        "options:\n"
        "  --no-names        ignore symbols: match on code structure only (as for stripped binaries)\n"
        "  --diff FUNC       instruction-level diff of FUNC (name or 0xaddr in the old binary)\n"
        "  --diff-top N      instruction-level diffs of the N most changed functions\n"
        "  --all             also list identical functions\n"
        "  --json            machine-readable output\n",
        stderr);
}

std::string hex(std::uint64_t v) {
    char b[24];
    std::snprintf(b, sizeof b, "0x%llx", static_cast<unsigned long long>(v));
    return b;
}

std::string json_str(const std::string& s) {
    std::string o = "\"";
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') { o += '\\'; o += static_cast<char>(c); }
        else if (c < 0x20) { char b[8]; std::snprintf(b, sizeof b, "\\u%04x", c); o += b; }
        else o += static_cast<char>(c);
    }
    return o + "\"";
}

void print_diff(const Program& a, const FunctionInfo& fa, const Program& b, const FunctionInfo& fb) {
    std::printf("\n--- %s %s\n+++ %s %s\n", fa.name.c_str(), hex(fa.addr).c_str(), fb.name.c_str(), hex(fb.addr).c_str());
    const auto lines = diff_function(a, fa, b, fb);
    // show changes with two lines of context
    std::vector<bool> keep(lines.size(), false);
    for (std::size_t i = 0; i < lines.size(); ++i)
        if (lines[i][0] != ' ')
            for (std::size_t k = i >= 2 ? i - 2 : 0; k < std::min(lines.size(), i + 3); ++k) keep[k] = true;
    bool gap = false;
    for (std::size_t i = 0; i < lines.size(); ++i) {
        if (!keep[i]) { gap = true; continue; }
        if (gap) std::puts("  ...");
        gap = false;
        const char* color = lines[i][0] == '+' ? "\033[32m" : lines[i][0] == '-' ? "\033[31m" : "";
        const bool tty = ::isatty(1);
        std::printf("%s%s%s\n", tty ? color : "", lines[i].c_str(), tty && *color ? "\033[0m" : "");
    }
}

}  // namespace


int main(int argc, char** argv) {
    MatchOptions opt;
    bool json = false, all = false;
    std::string diff_name;
    int diff_top = 0;
    std::vector<std::string> files;
    for (int i = 1; i < argc; ++i) {
        std::string s = argv[i];
        if (s == "--no-names") opt.use_names = false;
        else if (s == "--json") json = true;
        else if (s == "--all") all = true;
        else if (s == "--diff" && i + 1 < argc) diff_name = argv[++i];
        else if (s == "--diff-top" && i + 1 < argc) diff_top = std::atoi(argv[++i]);
        else if (s == "-h" || s == "--help") { usage(); return 0; }
        else files.push_back(s);
    }
    if (files.size() != 2) { usage(); return 2; }

    Program a, b;
    try {
        a = Program::load(files[0]);
        b = Program::load(files[1]);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "cfgdiff: %s\n", e.what());
        return 1;
    }
    const DiffResult r = match(a, b, opt);
    std::size_t identical = 0;
    for (const auto& m : r.matches) identical += m.identical;

    if (json) {
        std::printf("{\n  \"primary\": {\"path\": %s, \"functions\": %zu},\n", json_str(files[0]).c_str(), a.functions.size());
        std::printf("  \"secondary\": {\"path\": %s, \"functions\": %zu},\n", json_str(files[1]).c_str(), b.functions.size());
        std::printf("  \"identical\": %zu,\n  \"matches\": [", identical);
        bool first = true;
        for (const auto& m : r.matches) {
            if (m.identical && !all) continue;
            const auto& fa = a.functions[m.primary];
            const auto& fb = b.functions[m.secondary];
            std::printf("%s\n    {\"primary\": %s, \"primary_name\": %s, \"secondary\": %s, \"secondary_name\": %s, \"similarity\": %.4f, \"confidence\": %.3f, \"method\": %s, \"identical\": %s, \"blocks\": [%zu, %zu], \"instructions\": [%zu, %zu]}",
                        first ? "" : ",", json_str(hex(fa.addr)).c_str(), json_str(fa.name).c_str(), json_str(hex(fb.addr)).c_str(),
                        json_str(fb.name).c_str(), m.similarity, m.confidence, json_str(m.method).c_str(), m.identical ? "true" : "false",
                        fa.blocks, fb.blocks, fa.insns, fb.insns);
            first = false;
        }
        auto list = [&](const Program& p, const std::vector<std::size_t>& v) {
            std::string s = "[";
            for (std::size_t k = 0; k < v.size(); ++k)
                s += (k ? ", " : "") + std::string("{\"address\": ") + json_str(hex(p.functions[v[k]].addr)) + ", \"name\": " + json_str(p.functions[v[k]].name) + "}";
            return s + "]";
        };
        std::printf("%s],\n  \"only_in_primary\": %s,\n  \"only_in_secondary\": %s\n}\n", first ? "" : "\n  ",
                    list(a, r.unmatched_primary).c_str(), list(b, r.unmatched_secondary).c_str());
        return 0;
    }

    std::printf("primary:   %s (%zu functions)\nsecondary: %s (%zu functions)\n\n", files[0].c_str(), a.functions.size(),
                files[1].c_str(), b.functions.size());
    std::printf("matched %zu functions: %zu identical, %zu changed; %zu only in primary, %zu only in secondary\n",
                r.matches.size(), identical, r.matches.size() - identical, r.unmatched_primary.size(), r.unmatched_secondary.size());

    std::printf("\n%s functions (most different first):\n", all ? "matched" : "changed");
    std::printf("  %-6s %-5s %-34s %-34s %-11s %-11s %s\n", "sim", "conf", "primary", "secondary", "blocks", "insns", "matched by");
    for (const auto& m : r.matches) {
        if (m.identical && !all) continue;
        const auto& fa = a.functions[m.primary];
        const auto& fb = b.functions[m.secondary];
        std::string pa = hex(fa.addr) + " " + fa.name, pb = hex(fb.addr) + " " + fb.name;
        if (pa.size() > 33) pa = pa.substr(0, 32) + "~";
        if (pb.size() > 33) pb = pb.substr(0, 32) + "~";
        std::printf("  %-6.3f %-5.2f %-34s %-34s %4zu -> %-4zu %4zu -> %-4zu %s\n", m.similarity, m.confidence, pa.c_str(), pb.c_str(),
                    fa.blocks, fb.blocks, fa.insns, fb.insns, m.method.c_str());
    }
    if (!r.unmatched_primary.empty()) {
        std::printf("\nonly in primary (removed or not recognized):\n");
        for (auto i : r.unmatched_primary)
            std::printf("  %s %s (%zu insns)\n", hex(a.functions[i].addr).c_str(), a.functions[i].name.c_str(), a.functions[i].insns);
    }
    if (!r.unmatched_secondary.empty()) {
        std::printf("\nonly in secondary (added or not recognized):\n");
        for (auto j : r.unmatched_secondary)
            std::printf("  %s %s (%zu insns)\n", hex(b.functions[j].addr).c_str(), b.functions[j].name.c_str(), b.functions[j].insns);
    }

    int shown = 0;
    for (const auto& m : r.matches) {
        const auto& fa = a.functions[m.primary];
        const bool wanted = (!diff_name.empty() && (fa.name == diff_name || hex(fa.addr) == diff_name)) ||
                            (!m.identical && shown < diff_top);
        if (!wanted) continue;
        if (!m.identical) ++shown;
        print_diff(a, fa, b, b.functions[m.secondary]);
    }
    return 0;
}

