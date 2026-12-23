// Plays imaginary PCs with a known trigger that crashes 9 times in 10.
#include "../src/planner.h"
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <random>

static std::mt19937 rng(1);
static bool Chance(double p) { return std::uniform_real_distribution<>()(rng) < p; }
static void Expect(bool ok, const char* what) { if (!ok) { printf("FAIL %s\n", what); exit(1); } }

static std::string Run(const std::function<bool(const std::string&)>& trigger, double reliability, int& boots) {
    History h;
    for (boots = 0; boots < 300; boots++) {
        Decision d = Next(h);
        if (d.test.empty()) return d.verdict;
        if (trigger(d.test) && Chance(reliability)) h[d.test].crashed++; else h[d.test].survived++;
    }
    return "NEVER FINISHED";
}
static void Score(const char* name, const std::vector<unsigned>& culprits, int repeats, double need) {
    int right = 0, total = 0, sum = 0, worst = 0, n;
    for (unsigned c : culprits) for (int r = 0; r < repeats; r++) {
        std::string want = "is: ";
        for (size_t i = 0, k = 0; i < AllParts().size(); i++) if (c >> i & 1) want += (k++ ? " + " : "") + std::string(AllParts()[i].title);
        auto v = Run([&](const std::string& t) { return IsMimic(t) && (WithNeeds(MaskOf(t)) & c) == c; }, 0.9, n);
        right += v.find(want + " (") != std::string::npos; total++; sum += n; worst = std::max(worst, n);
    }
    printf("%s: right %.1f%%, average %.1f start-ups, worst %d\n", name, 100.0 * right / total, (double)sum / total, worst);
    Expect(right >= need * total, name);
}
int main() {
    std::vector<unsigned> one, two;
    for (size_t i = 0; i < AllParts().size(); i++) {
        one.push_back(1u << i);
        for (size_t j = i + 1; j < AllParts().size(); j++) {
            unsigned m = 1u << i | 1u << j;
            // A part and something it always needs cannot be told from the part alone.
            if (WithNeeds(1u << i) != (WithNeeds(1u << i) | m) && WithNeeds(1u << j) != (WithNeeds(1u << j) | m)) two.push_back(m);
        }
    }
    Score("one trigger", one, 100, 0.9);
    Score("two together", two, 20, 0.8);

    History h; h[MimicKey(FullMask())].survived = 1;
    Expect(Next(h).test == MimicKey(FullMask()), "one pass must not clear anything");
    for (double s : Suspicion(h)) Expect(s > 0.05, "one pass must not rule a part out");
    h[MimicKey(FullMask())].survived = 2;
    Expect(Next(h).test == "chrome:clean:plain", "two passes move on to real Chrome");

    int n; auto v = Run([](const std::string& t) { return t.rfind("chrome:normal:", 0) == 0 && t.find("nodcomp") == std::string::npos; }, 1, n);
    Expect(v.find("stopped the crash, twice each:\n  - DirectComposition") != std::string::npos && v.find("decoder") == std::string::npos, "Chrome phase");
    printf("real Chrome route: %d start-ups\n", n);
    puts("planner ok");
}
