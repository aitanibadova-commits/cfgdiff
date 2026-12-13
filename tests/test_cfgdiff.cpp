#include <cmath>
#include <algorithm>
#include <map>
#include <string>

#include "cfgdiff/matcher.hpp"
#include "test.hpp"

using namespace cfgdiff;

namespace {

const std::string kFix = CFGDIFF_FIXTURES;

// Name of the function at the same address in the unstripped build (ground truth).
std::string truth(const x64dis::Image& elf, const FunctionInfo& f) {
    auto s = elf.function_at(f.addr);
    return s ? s->name.substr(0, s->name.find('.')) : std::string();   // drop GCC clone suffixes
}

struct Fixture {
    explicit Fixture(const std::string& ext = "")
        : a(Program::load(kFix + "/server_v1.stripped" + ext)), b(Program::load(kFix + "/server_v2.stripped" + ext)),
          ta(x64dis::Image::load(kFix + "/server_v1" + ext)), tb(x64dis::Image::load(kFix + "/server_v2" + ext)) {
        MatchOptions o;
        o.use_names = false;
        r = match(a, b, o);
    }
    Program a, b;
    x64dis::Image ta, tb;
    DiffResult r;
    const Match* find(const std::string& name) const {
        for (const auto& m : r.matches)
            if (truth(ta, a.functions[m.primary]) == name) return &m;
        return nullptr;
    }
};

}  // namespace

TEST(stripped_patch_diff_finds_the_fixed_function) {
    Fixture f;
    const Match* m = f.find("parse_header");
    CHECK(m != nullptr);
    if (!m) return;
    CHECK_EQ(truth(f.tb, f.b.functions[m->secondary]), std::string("parse_header"));
    CHECK(!m->identical);
    CHECK(m->similarity < 0.9);
    // the instruction diff shows the added bounds check against sizeof(host) - 1 = 31
    auto lines = diff_function(f.a, f.a.functions[m->primary], f.b, f.b.functions[m->secondary]);
    bool added_check = std::any_of(lines.begin(), lines.end(), [](const std::string& l) {
        return l.starts_with("+") && l.find("cmp") != std::string::npos && l.find("0x1f") != std::string::npos;
    });
    CHECK(added_check);
}

TEST(stripped_patch_diff_classifies_every_function) {
    Fixture f;
    for (const char* same : {"hash_path", "parse_method", "route", "log_request"}) {
        const Match* m = f.find(same);
        CHECK(m != nullptr);
        if (m) {
            CHECK(m->identical);
            CHECK_EQ(truth(f.tb, f.b.functions[m->secondary]), std::string(same));
        }
    }
    const Match* main_m = f.find("main");
    CHECK(main_m && !main_m->identical);   // the timeout constant changed
    // removed and added functions are reported as unmatched
    bool removed = false, added = false;
    for (auto i : f.r.unmatched_primary) removed |= truth(f.ta, f.a.functions[i]) == "legacy_auth";
    for (auto j : f.r.unmatched_secondary) added |= truth(f.tb, f.b.functions[j]) == "valid_header";
    CHECK(removed);
    CHECK(added);
    // every match with ground truth is correct
    for (const auto& m : f.r.matches) {
        const std::string x = truth(f.ta, f.a.functions[m.primary]), y = truth(f.tb, f.b.functions[m.secondary]);
        if (!x.empty() && !y.empty()) CHECK_EQ(x, y);
    }
}

TEST(named_mode_uses_symbols) {
    Program a = Program::load(kFix + "/server_v1");
    Program b = Program::load(kFix + "/server_v2");
    DiffResult r = match(a, b);
    std::size_t by_name = 0;
    for (const auto& m : r.matches) {
        if (m.method.starts_with("symbol")) ++by_name;
        const auto& x = a.functions[m.primary].name;
        const auto& y = b.functions[m.secondary].name;
        CHECK_EQ(x.substr(0, x.find('.')), y.substr(0, y.find('.')));
    }
    CHECK(by_name >= 8);
}

TEST(binary_against_itself_is_fully_identical) {
    Program a = Program::load(kFix + "/server_v2.stripped");
    Program b = Program::load(kFix + "/server_v2.stripped");
    MatchOptions o;
    o.use_names = false;
    DiffResult r = match(a, b, o);
    CHECK(r.unmatched_primary.empty());
    CHECK(r.unmatched_secondary.empty());
    for (const auto& m : r.matches) {
        CHECK(m.identical);
        CHECK_EQ(a.functions[m.primary].addr, b.functions[m.secondary].addr);
    }
}

TEST(similarity_properties) {
    Program a = Program::load(kFix + "/server_v1.stripped");
    Program b = Program::load(kFix + "/server_v2.stripped");
    for (const auto& x : a.functions) {
        CHECK_EQ(similarity(x, x), 1.0);
        for (const auto& y : b.functions) {
            const double s = similarity(x, y), t = similarity(y, x);
            CHECK(s >= 0.0 && s <= 1.0);
            CHECK(std::fabs(s - t) < 1e-12);
        }
    }
}

TEST(features_ignore_addresses) {
    // the same function at a different address must hash identically: hash_path moved
    Fixture f;
    const Match* m = f.find("hash_path");
    CHECK(m != nullptr);
    if (!m) return;
    const auto& x = f.a.functions[m->primary];
    const auto& y = f.b.functions[m->secondary];
    CHECK(x.addr != y.addr);
    CHECK_EQ(x.exact_hash, y.exact_hash);
    CHECK_EQ(x.md_index, y.md_index);
}

#ifdef CFGDIFF_PE
// The same patch diff on Windows executables built with MinGW-w64 and stripped.
TEST(stripped_pe_patch_diff) {
    Fixture f(".exe");
    const Match* m = f.find("parse_header");
    CHECK(m != nullptr);
    if (!m) return;
    CHECK_EQ(truth(f.tb, f.b.functions[m->secondary]), std::string("parse_header"));
    CHECK(!m->identical);
    for (const char* same : {"hash_path", "route", "log_request"}) {
        const Match* s = f.find(same);
        CHECK(s && s->identical);
    }
    for (const auto& mm : f.r.matches) {
        const std::string x = truth(f.ta, f.a.functions[mm.primary]), y = truth(f.tb, f.b.functions[mm.secondary]);
        if (!x.empty() && !y.empty()) CHECK_EQ(x, y);
    }
}
#endif
