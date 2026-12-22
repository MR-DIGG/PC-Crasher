// Decides which test to run next. Pure logic with no Windows calls, so it can
// be unit-tested anywhere. The whole plan is re-derived from past results on
// every launch, so a crash can never leave it in a half-updated state.
#pragma once
#include <algorithm>
#include <functional>
#include <map>
#include <string>
#include <vector>

using Parts = std::vector<std::string>;

struct Tally { int crashed = 0, survived = 0; };
using History = std::map<std::string, Tally>;  // test key -> outcomes

struct Decision {
    std::string test;     // test to run next; empty when finished
    std::string verdict;  // plain-language conclusion when finished
};

// The pieces of Chrome's startup, in roughly the order Chrome reaches them.
inline const Parts& AllParts() {
    static const Parts p = {
        "processes", "cpu", "disk", "network", "devices",
        "gpu_enum", "d3d11", "d3d12", "directml", "shaders",
        "window", "render", "video", "overlay"};
    return p;
}

// Real Chrome with one thing switched off or swapped at a time.
struct Variant { const char* name; const char* flags; const char* meaning; };
inline const std::vector<Variant>& ChromeVariants() {
    static const std::vector<Variant> v = {
        {"nogpu", "--disable-gpu", "all use of the graphics card"},
        {"warp", "--use-angle=warp", "drawing on the graphics card (Direct3D 11 hardware driver)"},
        {"opengl", "--use-angle=gl", "the Direct3D 11 path (OpenGL used instead)"},
        {"nodcomp", "--disable-direct-composition", "DirectComposition and hardware overlays (how the window reaches the screen)"},
        {"novideo", "--disable-accelerated-video-decode", "the video decoder"},
        {"noraster", "--disable-gpu-rasterization", "drawing page content on the graphics card"},
        {"nographite", "--disable-features=SkiaGraphite", "Chrome's newer Graphite renderer"},
    };
    return v;
}

inline std::string Join(const Parts& p) {
    std::string s;
    for (auto& x : p) s += (s.empty() ? "" : ",") + x;
    return s;
}
inline Parts Split(const std::string& s) {
    Parts out;
    for (size_t i = 0; i < s.size();) {
        size_t j = s.find(',', i);
        if (j == std::string::npos) j = s.size();
        if (j > i) out.push_back(s.substr(i, j - i));
        i = j + 1;
    }
    return out;
}
inline std::string MimicKey(const Parts& p) { return "mimic:" + Join(p); }

enum class Outcome { Unknown, Crash, Survive };
// One crash is proof. `need` survivals are required before we believe a pass.
inline Outcome Look(const History& h, const std::string& key, int need) {
    auto it = h.find(key);
    if (it == h.end()) return Outcome::Unknown;
    if (it->second.crashed) return Outcome::Crash;
    return it->second.survived >= need ? Outcome::Survive : Outcome::Unknown;
}

// Delta debugging (Zeller & Hildebrandt, 2002): shrink a crashing set to one
// where removing any single remaining part stops the crash.
inline Decision Shrink(const History& h, Parts c) {
    size_t n = 2;
    while (c.size() > 1) {
        n = std::min(n, c.size());
        std::vector<Parts> chunks(n);
        for (size_t i = 0; i < c.size(); i++) chunks[i * n / c.size()].push_back(c[i]);
        bool reduced = false;
        for (int complement = 0; complement < 2 && !reduced; complement++) {
            if (complement && n == 2) break;  // same sets as the chunks
            for (size_t k = 0; k < n; k++) {
                Parts t;
                if (!complement) t = chunks[k];
                else for (size_t m = 0; m < n; m++)
                    if (m != k) t.insert(t.end(), chunks[m].begin(), chunks[m].end());
                Outcome o = Look(h, MimicKey(t), 1);
                if (o == Outcome::Unknown) return {MimicKey(t), ""};
                if (o == Outcome::Crash) {
                    n = complement ? std::max<size_t>(n - 1, 2) : 2;
                    c = t;
                    reduced = true;
                    break;
                }
            }
        }
        if (!reduced) {
            if (n >= c.size()) break;
            n *= 2;
        }
    }
    // Repeat the final set, so one unlucky crash is not mistaken for the cause.
    auto it = h.find(MimicKey(c));
    int crashes = it->second.crashed, runs = crashes + it->second.survived;
    if (crashes < 2 && runs < 4) return {MimicKey(c), ""};
    std::string v = c.size() == 1
        ? "The smallest thing that crashes this PC is: " + c[0]
        : "The crash needs these parts together: " + Join(c);
    v += " (crashed " + std::to_string(crashes) + " of " + std::to_string(runs) + " runs).";
    if (crashes < 2) v += " It did not repeat, so treat this as a lead and not an answer.";
    return {"", v};
}

inline Decision ChromePhase(const History& h) {
    std::string base;
    for (const char* b : {"chrome:clean:", "chrome:normal:"}) {
        Outcome o = Look(h, std::string(b) + "plain", 2);
        if (o == Outcome::Unknown) return {std::string(b) + "plain", ""};
        if (o == Outcome::Crash) { base = b; break; }
    }
    if (base.empty())
        return {"", "Neither the imitation nor real Chrome crashed the PC, twice each. "
                    "The crash depends on something these tests did not recreate, such as timing or a cold power-on."};
    std::string helped, still;
    for (auto& v : ChromeVariants()) {
        Outcome o = Look(h, base + v.name, 1);
        if (o == Outcome::Unknown) return {base + v.name, ""};
        std::string& list = o == Outcome::Survive ? helped : still;
        list += std::string("\n  - ") + v.meaning;
        if (std::string(v.name) == "nogpu" && o == Outcome::Crash)
            return {"", "Chrome crashes the PC even with the graphics card switched off, so look at "
                        "processor, memory, power or storage before the graphics card."};
    }
    std::string s = base == "chrome:normal:"
        ? "Chrome only crashes the PC with your own profile (its tabs or extensions), not with an empty one.\n" : "";
    s += "Taking these away from Chrome STOPPED the crash:" + (helped.empty() ? "\n  - nothing" : helped);
    s += "\nTaking these away made NO difference:" + (still.empty() ? "\n  - nothing" : still);
    s += "\nEach was tried once, so repeat the ones that matter before buying parts.";
    return {"", s};
}

inline Decision Next(const History& h) {
    std::string full = MimicKey(AllParts());
    switch (Look(h, full, 2)) {
        case Outcome::Unknown: return {full, ""};
        case Outcome::Crash: return Shrink(h, AllParts());
        default: return ChromePhase(h);
    }
}
