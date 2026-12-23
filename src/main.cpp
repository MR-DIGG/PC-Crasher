// PC Crasher: finds which piece of Chrome's startup takes the PC down.
// Opening it runs the next test straight away. See README.md.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <objbase.h>
#include <tlhelp32.h>
#include <atomic>
#include <cstdio>
#include <iostream>
#include <mutex>
#include <sstream>
#include <thread>
#include "parts.h"
#include "planner.h"

static std::wstring g_dir;       // <exe folder>\results
static HANDLE g_journal;
static std::mutex g_lock;
static std::string g_id;         // id of the running test
static std::string g_step = "starting";
static std::atomic<bool> g_done{false};

static ULONGLONG FileTimeMs(FILETIME f) { return ((ULONGLONG)f.dwHighDateTime << 32 | f.dwLowDateTime) / 10000; }
static ULONGLONG NowMs() { FILETIME f; GetSystemTimeAsFileTime(&f); return FileTimeMs(f); }

// Written through every cache and flushed, so it is on the drive before the next step.
static void Write(const std::string& line) {
    std::lock_guard<std::mutex> l(g_lock);
    std::string s = line + "\r\n"; DWORD n;
    WriteFile(g_journal, s.data(), (DWORD)s.size(), &n, nullptr); FlushFileBuffers(g_journal);
}
static void Step(const std::string& part, const std::string& text) {
    { std::lock_guard<std::mutex> l(g_lock); g_step = part + ": " + text; }
    Write("STEP\t" + g_id + "\t" + std::to_string(GetTickCount64()) + "\t" + part + "\t" + text);
    printf("  [%s] %s\n", part.c_str(), text.c_str());
}

static bool IsClean(const std::string& key) { return key.rfind("chrome:clean:", 0) == 0; }
static const Variant* FindVariant(const std::string& key) {
    for (auto& v : ChromeVariants()) if (key.substr(key.rfind(':') + 1) == v.name) return &v;
    return nullptr;
}
static std::string FriendlyName(const std::string& test) {
    if (!IsMimic(test)) {
        const Variant* v = FindVariant(test);
        return std::string("Real Chrome, ") + (IsClean(test) ? "empty profile" : "your profile") + (v ? std::string(", taking away: ") + v->meaning : ", nothing taken away");
    }
    unsigned m = MaskOf(test); if (m == FullMask()) return "All graphics parts together";
    std::string s; for (size_t i = 0; i < AllParts().size(); i++) if (m >> i & 1) s += (s.empty() ? "" : " + ") + std::string(AllParts()[i].title); return s;
}

struct Start { std::string id, test; ULONGLONG wall = 0, tick = 0; bool ended = false; std::string last; unsigned begun = 0; };
struct Past { History history; Start latest; std::vector<std::string> crashes; };
static Past ReadJournal() {
    Past p; std::string all; char b[65536]; DWORD n;
    HANDLE f = CreateFileW((g_dir + L"\\journal.txt").c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f != INVALID_HANDLE_VALUE) { while (ReadFile(f, b, sizeof b, &n, nullptr) && n) all.append(b, n); CloseHandle(f); }
    std::istringstream in(all); std::string line;
    while (std::getline(in, line)) {
        while (!line.empty() && line.back() == '\r') line.pop_back();
        std::vector<std::string> c; std::istringstream ls(line); std::string x; while (std::getline(ls, x, '\t')) c.push_back(x);
        if (c.size() < 3) continue;
        if (c[0] == "START" && c.size() >= 5) { p.latest = {}; p.latest.id = c[1]; p.latest.test = c[2]; p.latest.wall = strtoull(c[3].c_str(), nullptr, 10); p.latest.tick = strtoull(c[4].c_str(), nullptr, 10); }
        else if (c[1] != p.latest.id) continue;  // damaged or foreign line
        else if (c[0] == "STEP" && c.size() >= 5) { p.latest.last = c[3] + ": " + c[4]; p.latest.begun |= MaskOf(":" + c[3]); }
        else if (c[0] == "END") {
            p.latest.ended = true;
            // Parts run one after another, so only those that had begun can be blamed or cleared.
            std::string key = IsMimic(p.latest.test) ? MimicKey(p.latest.begun) : p.latest.test;
            if (IsMimic(p.latest.test) && !p.latest.begun) continue;
            if (c[2] == "survived") p.history[key].survived++;
            if (c[2] == "crashed") { p.history[key].crashed++; p.crashes.push_back(FriendlyName(p.latest.test) + "\n      last step reached: " + p.latest.last); }
        }
    }
    return p;
}

// Milliseconds since sign-in, from the age of the desktop. -1 if unknown.
static long long SinceSignIn() {
    DWORD pid = 0; GetWindowThreadProcessId(GetShellWindow(), &pid);
    HANDLE h = pid ? OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid) : nullptr;
    FILETIME c, e, k, u; long long ms = -1;
    if (h && GetProcessTimes(h, &c, &e, &k, &u)) ms = (long long)(NowMs() - FileTimeMs(c));
    if (h) CloseHandle(h);
    return ms;
}

static bool ChromeRunning() {
    bool found = false; PROCESSENTRY32W e{}; e.dwSize = sizeof e; HANDLE s = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    for (BOOL ok = Process32FirstW(s, &e); ok && !found; ok = Process32NextW(s, &e)) found = !_wcsicmp(e.szExeFile, L"chrome.exe");
    CloseHandle(s); return found;
}

static void RunMimic(unsigned mask) {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    for (size_t i = 0; i < AllParts().size(); i++) if (mask >> i & 1) {
        std::string p = AllParts()[i].name;
        Step(p, "begin"); RunPart(p, [&](const std::string& s) { Step(p, s); }); Step(p, "done");
    }
    Step("hold", "everything ran, waiting 5 seconds"); Sleep(5000);
}

static std::wstring ChromeCommand(const std::string& key, const std::wstring& exe) {
    std::string flags = FindVariant(key) ? std::string(" ") + FindVariant(key)->flags : "";
    std::wstring cmd = L"\"" + exe + L"\" --no-first-run --no-default-browser-check" + std::wstring(flags.begin(), flags.end());
    if (IsClean(key)) cmd += L" --user-data-dir=\"" + g_dir + L"\\chrome-test-profile\"";
    return cmd;
}

// Returns false if the test could not be run as intended.
static bool RunChrome(const std::string& key) {
    bool clean = IsClean(key);
    std::wstring exe = FindChrome();
    if (exe.empty()) { Step("chrome", "Google Chrome was not found"); return false; }
    // An already-running Chrome would take over the launch and ignore the switches.
    if (!clean && ChromeRunning()) { Step("chrome", "Chrome is already running in the background, so this would not be a fresh start. Close it from the icon by the clock, then open this again"); return false; }
    std::wstring cmd = ChromeCommand(key, exe);
    Step("chrome", "starting real Chrome, " + std::string(clean ? "empty profile, " : "your profile, ") + (FindVariant(key) ? FindVariant(key)->flags : "nothing changed"));
    HANDLE job = clean ? CreateJobObjectW(nullptr, nullptr) : nullptr;
    STARTUPINFOW si{}; si.cb = sizeof si; PROCESS_INFORMATION pi{};
    if (!CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, CREATE_SUSPENDED, nullptr, nullptr, &si, &pi)) { Step("chrome", "could not start"); return false; }
    if (job) AssignProcessToJobObject(job, pi.hProcess);
    ResumeThread(pi.hThread);
    for (int i = 1; i <= 15; i++) { Sleep(1000); Step("chrome", std::to_string(i) + " s and still up"); }
    if (job) { TerminateJobObject(job, 0); CloseHandle(job); }  // only the test copy; your own Chrome is left open
    CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
    return true;
}

// Where things stand, in plain words. Goes to the screen and the report.
static std::string Standing(const Past& p, const Decision& d) {
    std::string s; const History& h = p.history;
    if (ImitationMisses(h)) {
        s += "My imitation of Chrome doesn't set the crash off, so I'm testing real Chrome.\n\n"; std::string base = ChromeBase(h);
        if (base.empty()) s += "First I need to know if Chrome with an empty profile crashes too.\n";
        else for (auto& v : ChromeVariants()) {
            Tally t = Look(h, base + v.name);
            s += std::string(t.crashed ? "  RULED OUT   " : t.survived >= 2 ? "  FOUND       " : t.survived ? "  LIKELY      " : "  not tested  ") + v.meaning + "\n";
        }
    } else {
        auto sus = Suspicion(h); std::vector<size_t> order; char b[160];
        for (size_t i = 0; i < sus.size(); i++) order.push_back(i);
        std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t c) { return sus[a] > sus[c]; });
        for (size_t i : order) {
            snprintf(b, sizeof b, "  %-12s %3.0f%%  %s\n", sus[i] < 0.01 ? "RULED OUT" : sus[i] < 0.05 ? "unlikely" : "suspect", sus[i] * 100, AllParts()[i].title); s += b;
        }
        snprintf(b, sizeof b, "\nChance that none of these is it, because my imitation misses something: %.0f%%\n", Beliefs(h)[0].p * 100); s += b;
    }
    if (d.test.empty()) return s + "\n" + d.verdict + "\n";
    return s + "\nNext test: " + FriendlyName(d.test) + "\n";
}

static void Report(const Past& p, const std::string& standing) {
    std::wstring path = g_dir + L"\\report.txt"; FILE* f = _wfopen(path.c_str(), L"w"); if (!f) return;
    fprintf(f, "PC Crasher report\n\n%s\nTests so far:\n", standing.c_str());
    for (auto& h : p.history) fprintf(f, "  crashed %d, survived %d   %s\n", h.second.crashed, h.second.survived, FriendlyName(h.first).c_str());
    fprintf(f, "\nEach crash:\n"); for (auto& c : p.crashes) fprintf(f, "  %s\n", c.c_str());
    fprintf(f, "\nWindows' own crash records, last 7 days (41 = lost power or reset without shutting down, 1001 = blue screen, WHEA = hardware error, 4101 = graphics driver reset):\n\n");
    fclose(f);
    std::wstring cmd = L"wevtutil qe System /c:30 /rd:true /f:text /q:\"*[System[(EventID=41 or EventID=1001 or EventID=4101 or EventID=6008 or Provider[@Name='Microsoft-Windows-WHEA-Logger']) and TimeCreated[timediff(@SystemTime) <= 604800000]]]\" >> \"" + path + L"\" 2>&1";
    _wsystem(cmd.c_str());
}

static LONG WINAPI OnFault(EXCEPTION_POINTERS* e) {
    // The program failed but Windows did not, which counts as the PC surviving.
    char b[96]; sprintf(b, "this program stopped with error 0x%08lX, the PC did not", (unsigned long)e->ExceptionRecord->ExceptionCode);
    std::string s = "STEP\t" + g_id + "\t0\tprogram\t" + b + "\r\nEND\t" + g_id + "\tsurvived\r\n"; DWORD n;
    WriteFile(g_journal, s.data(), (DWORD)s.size(), &n, nullptr); FlushFileBuffers(g_journal);
    ExitProcess(3);
}

static int Finish(int code) { printf("\nPress Enter to close."); fflush(stdout); std::string s; std::getline(std::cin, s); return code; }

int main(int argc, char** argv) {
    bool anyTime = argc > 1 && std::string(argv[1]) == "--any-time";  // for testing this program
    SetConsoleOutputCP(CP_UTF8);
    wchar_t exe[MAX_PATH]; GetModuleFileNameW(nullptr, exe, MAX_PATH);
    g_dir = exe; g_dir = g_dir.substr(0, g_dir.rfind(L'\\')) + L"\\results"; CreateDirectoryW(g_dir.c_str(), nullptr);
    HANDLE once = CreateMutexW(nullptr, TRUE, L"PCCrasherRunning");
    if (once && GetLastError() == ERROR_ALREADY_EXISTS) { printf("PC Crasher is already open.\n"); return Finish(1); }
    g_journal = CreateFileW((g_dir + L"\\journal.txt").c_str(), FILE_APPEND_DATA, FILE_SHARE_READ, nullptr, OPEN_ALWAYS, FILE_FLAG_WRITE_THROUGH, nullptr);
    if (g_journal == INVALID_HANDLE_VALUE) { printf("Cannot write next to the program. Move its folder to your Desktop or Documents.\n"); return Finish(1); }
    Write("");  // finishes any line that a power cut left half-written

    Past past = ReadJournal(); bool ranAlready = false;
    ULONGLONG tick = GetTickCount64(), now = NowMs(); long long signIn = SinceSignIn();
    if (!past.latest.id.empty()) {
        bool rebooted = tick < past.latest.tick || now - tick > past.latest.wall;
        if (!past.latest.ended) {
            Write("END\t" + past.latest.id + (rebooted ? "\tcrashed" : "\tinterrupted"));
            if (rebooted) printf("GOT IT: the PC crashed last time, during:\n  %s\n  last step: %s\n\n", FriendlyName(past.latest.test).c_str(), past.latest.last.c_str());
            past = ReadJournal();
        }
        ranAlready = !rebooted && (signIn < 0 || (long long)(now - past.latest.wall) < signIn);
    }

    Decision d = Next(past.history);
    if (d.test.empty()) {
        std::string s = Standing(past, d); Report(past, s);
        printf("%s\nA copy is in results\\report.txt. To start over, delete the results folder.\n", s.c_str());
        return Finish(0);
    }

    g_id = std::to_string(now);
    Write("START\t" + g_id + "\t" + d.test + "\t" + std::to_string(now) + "\t" + std::to_string(tick) + "\t" + std::to_string(signIn));
    printf("Trying to crash the PC with: %s\n", FriendlyName(d.test).c_str());
    SetUnhandledExceptionFilter(OnFault);
    std::thread([] {  // a stuck driver call must not leave the test open forever
        Sleep(90000); if (g_done) return; std::string at; { std::lock_guard<std::mutex> l(g_lock); at = g_step; }
        Write("STEP\t" + g_id + "\t0\tprogram\tstuck for 90 seconds at " + at); Write("END\t" + g_id + "\tsurvived");
        printf("\nThis test got stuck, which is recorded. Restart the PC and open this again.\n"); fflush(stdout); ExitProcess(4);
    }).detach();

    bool valid = true;
    if (IsMimic(d.test)) RunMimic(MaskOf(d.test)); else valid = RunChrome(d.test);
    // The crash only happens right after start-up, so a later pass proves nothing.
    bool late = !anyTime && (ranAlready || signIn > 120000);
    Write("END\t" + g_id + (!valid ? "\tnot-run" : late ? "\tlate" : "\tsurvived"));
    g_done = true;
    past = ReadJournal(); std::string s = Standing(past, Next(past.history)); Report(past, s);
    printf("\n====================================================\n");
    if (!valid) printf("This test could not run. The reason is just above.\n");
    else printf("Cool, it didn't crash.\n");
    if (valid && late) printf("This one doesn't count, though: %s.\n", ranAlready ? "a test already ran since you signed in" : "it started more than 2 minutes after sign-in");
    printf("\nHere's where we are at eliminating options:\n\n%s\n", s.c_str());
    printf("Even the real trigger is fine about 1 time in 10, so one pass alone doesn't\nrule anything out.\n\n"
           "To run the next test, shut down, start the PC, and open this first.\nA copy of this is in results\\report.txt.\n");
    return Finish(0);
}
