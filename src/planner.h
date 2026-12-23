// Decides which test to run next, allowing for a trigger that only crashes the
// PC about 9 times in 10. Pure logic with no Windows calls, re-derived from past
// results on every launch, so a crash can never leave it half-updated.
#pragma once
#include <algorithm>
#include <cmath>
#include <map>
#include <string>
#include <vector>

using Parts = std::vector<std::string>;
struct Tally { int crashed = 0, survived = 0; };
using History = std::map<std::string, Tally>;  // test key -> outcomes

constexpr double kTriggerCrashes = 0.9;   // Ian: Chrome is just fine 1 time in 10
constexpr double kOtherCrashes = 0.02;    // a crash that has nothing to do with the test
constexpr double kSure = 0.95;

// Chrome's graphics startup, in roughly the order Chrome reaches it. `needs` are
// parts that cannot be avoided when running this one.
struct Part { const char* name; const char* title; unsigned needs; };
inline const std::vector<Part>& AllParts() {
    enum { Enum = 1, D11 = 2, D12 = 4, Shaders = 16 };
    static const std::vector<Part> p = {
        {"gpu_enum", "Listing graphics cards and screens", 0},
        {"d3d11", "Opening Direct3D 11", Enum},
        {"d3d12", "Opening Direct3D 12", Enum},
        {"directml", "Opening DirectML", Enum | D12},
        {"shaders", "Building shaders", Enum | D11},
        {"window", "Showing a window through DirectComposition", Enum | D11},
        {"render", "Graphics card jumping from idle to load", Enum | D11 | Shaders},
        {"video", "Opening the video hardware", Enum | D11},
        {"overlay", "Checking screen overlays and HDR", Enum | D11},
    };
    return p;
}

// Real Chrome with one graphics feature switched off or swapped at a time.
struct Variant { const char* name; const char* flags; const char* meaning; };
inline const std::vector<Variant>& ChromeVariants() {
    static const std::vector<Variant> v = {
        {"nodcomp", "--disable-direct-composition", "DirectComposition and hardware overlays"},
        {"noraster", "--disable-gpu-rasterization", "Drawing page content on the graphics card"},
        {"novideo", "--disable-accelerated-video-decode", "The video decoder"},
        {"nographite", "--disable-features=SkiaGraphite", "Chrome's newer Graphite renderer"},
        {"opengl", "--use-angle=gl", "Direct3D 11 (OpenGL used instead)"},
    };
    return v;
}

inline std::string MimicKey(unsigned mask) {
    std::string s;
    for (size_t i = 0; i < AllParts().size(); i++) if (mask >> i & 1) s += (s.empty() ? "" : ",") + std::string(AllParts()[i].name);
    return "mimic:" + s;
}
inline bool IsMimic(const std::string& key) { return key.rfind("mimic:", 0) == 0; }
inline unsigned MaskOf(const std::string& key) {
    unsigned m = 0; std::string s = "," + key.substr(key.find(':') + 1) + ",";
    for (size_t i = 0; i < AllParts().size(); i++) if (s.find("," + std::string(AllParts()[i].name) + ",") != std::string::npos) m |= 1u << i;
    return m;
}
inline unsigned FullMask() { return (1u << AllParts().size()) - 1; }
inline unsigned WithNeeds(unsigned m) {
    unsigned out = m;
    for (size_t i = 0; i < AllParts().size(); i++) if (m >> i & 1) out |= AllParts()[i].needs;
    return out;
}

// Every explanation still on the table: one part, two parts together, or
// (mask 0) the imitation never does whatever Chrome does.
struct Belief { unsigned mask; double p; };
inline std::vector<Belief> Beliefs(const History& h) {
    const size_t n = AllParts().size();
    std::vector<Belief> b{{0, 0.3}};
    for (size_t i = 0; i < n; i++) {
        b.push_back({1u << i, 0.6 / n});
        for (size_t j = i + 1; j < n; j++) {
            unsigned both = WithNeeds(1u << i | 1u << j);
            // A part plus something it always needs behaves exactly like the part alone.
            if (both != WithNeeds(1u << i) && both != WithNeeds(1u << j)) b.push_back({1u << i | 1u << j, 0.005});
        }
    }
    double sum = 0;
    for (auto& x : b) {
        for (auto& t : h) if (IsMimic(t.first)) {
            unsigned ran = WithNeeds(MaskOf(t.first));
            double c = x.mask && (x.mask & ran) == x.mask ? kTriggerCrashes : kOtherCrashes;
            x.p *= std::pow(c, t.second.crashed) * std::pow(1 - c, t.second.survived);
        }
        sum += x.p;
    }
    for (auto& x : b) x.p /= sum;
    return b;
}
// How suspect each part is, supposing the imitation can set off the crash at all.
inline std::vector<double> Suspicion(const History& h) {
    std::vector<double> s(AllParts().size()); auto b = Beliefs(h);
    for (size_t i = 0; i < s.size(); i++) for (auto& x : b) if (x.mask >> i & 1) s[i] += x.p / (1 - b[0].p);
    return s;
}

inline double Doubt(double p) { return p <= 0 || p >= 1 ? 0 : -p * std::log2(p) - (1 - p) * std::log2(1 - p); }

// The set of parts whose outcome is expected to teach the most.
inline unsigned MostInformative(const std::vector<Belief>& b) {
    unsigned best = FullMask(); double most = -1;
    for (unsigned m = 1; m <= FullMask(); m++) {
        unsigned ran = WithNeeds(m); double hit = 0;
        if (ran != m) continue;  // always name everything that really runs
        for (auto& x : b) if (x.mask && (x.mask & ran) == x.mask) hit += x.p;
        double gain = Doubt(hit * kTriggerCrashes + (1 - hit) * kOtherCrashes) - hit * Doubt(kTriggerCrashes) - (1 - hit) * Doubt(kOtherCrashes);
        if (gain > most + 1e-12) { most = gain; best = m; }
    }
    return best;
}

struct Decision {
    std::string test;     // test to run next; empty when finished
    std::string verdict;  // plain-language conclusion when finished
};

inline Tally Look(const History& h, const std::string& key) { auto i = h.find(key); return i == h.end() ? Tally{} : i->second; }

// Which Chrome profile the switches are tried on: an empty one if that crashes too,
// otherwise Ian's own, which is known to crash. Empty string: not known yet.
inline std::string ChromeBase(const History& h) {
    Tally t = Look(h, "chrome:clean:plain");
    return t.crashed ? "chrome:clean:" : t.survived >= 2 ? "chrome:normal:" : "";
}
inline Decision ChromePhase(const History& h) {
    std::string base = ChromeBase(h);
    if (base.empty()) return {"chrome:clean:plain", ""};
    std::string helped;
    for (auto& v : ChromeVariants()) {
        Tally t = Look(h, base + v.name);
        if (t.crashed) continue;                       // it still crashes, so this is not it
        if (t.survived < 2) return {base + v.name, ""};  // one pass can be luck
        helped += std::string("\n  - ") + v.meaning;
    }
    if (helped.empty()) return {"", "Real Chrome still crashed the PC with each of these graphics features taken away one at a time."};
    return {"", "Taking this away from real Chrome stopped the crash, twice each:" + helped};
}

inline bool ImitationMisses(const History& h) { return Beliefs(h)[0].p >= kSure; }
inline Decision Next(const History& h) {
    auto b = Beliefs(h);
    auto top = *std::max_element(b.begin(), b.end(), [](const Belief& x, const Belief& y) { return x.p < y.p; });
    if (top.p >= kSure) {
        if (!top.mask) return ChromePhase(h);
        std::string s;
        for (size_t i = 0; i < AllParts().size(); i++) if (top.mask >> i & 1) s += (s.empty() ? "" : " + ") + std::string(AllParts()[i].title);
        return {"", "Found it. What crashes the PC is: " + s + " (" + std::to_string((int)(top.p * 100)) + "% sure)."};
    }
    // Everything together comes first, until it has crashed the PC once.
    bool onlyFull = true;
    for (auto& t : h) if (IsMimic(t.first) && (WithNeeds(MaskOf(t.first)) != FullMask() || t.second.crashed)) onlyFull = false;
    return {MimicKey(onlyFull ? FullMask() : MostInformative(b)), ""};
}
