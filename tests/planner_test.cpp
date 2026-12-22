// Plays an imaginary PC with a known weak point against the planner.
#include "../src/planner.h"
#include <cstdio>
#include <cstdlib>

static std::string Run(const std::function<bool(const std::string&)>& crashes, int& boots) {
    History h;
    for (boots = 0; boots < 200; boots++) {
        Decision d = Next(h);
        if (d.test.empty()) return d.verdict;
        crashes(d.test) ? h[d.test].crashed++ : h[d.test].survived++;
    }
    return "NEVER FINISHED";
}
static bool Has(const std::string& test, const std::string& part) {
    if (test.rfind("mimic:", 0)) return false;
    for (auto& p : Split(test.substr(6))) if (p == part) return true;
    return false;
}
static void Expect(bool ok, const std::string& what, const std::string& got) {
    if (!ok) { printf("FAIL %s: %s\n", what.c_str(), got.c_str()); exit(1); }
}
int main() {
    int n, worst = 0;
    for (auto& a : AllParts()) {
        auto v = Run([&](const std::string& t) { return Has(t, a); }, n);
        Expect(v.find("is: " + a + " ") != std::string::npos, a, v);
        worst = std::max(worst, n);
        for (auto& b : AllParts()) {
            if (&a >= &b) continue;
            auto v2 = Run([&](const std::string& t) { return Has(t, a) && Has(t, b); }, n);
            Expect(v2.find("together: " + a + "," + b + " ") != std::string::npos, a + "+" + b, v2);
        }
    }
    printf("single culprit: at most %d boots\n", worst);
    auto v = Run([](const std::string&) { return false; }, n);
    Expect(v.find("Neither") == 0, "never crashes", v);
    v = Run([](const std::string& t) { return t.rfind("chrome:", 0) == 0; }, n);
    Expect(v.find("even with the graphics card switched off") != std::string::npos, "not gpu", v);
    v = Run([](const std::string& t) { return t == "chrome:normal:plain" || t == "chrome:normal:novideo"; }, n);
    Expect(v.find("your own profile") != std::string::npos && v.find("difference:\n  - the video decoder\n") != std::string::npos, "profile", v);
    // One fluke crash that never repeats must be reported as weak.
    bool first = true;
    v = Run([&](const std::string& t) { bool c = first && Split(t.substr(6)).size() == 1; if (c) first = false; return c || Split(t.substr(6)).size() > 1; }, n);
    Expect(v.find("did not repeat") != std::string::npos, "fluke", v);
    puts("planner ok");
}
