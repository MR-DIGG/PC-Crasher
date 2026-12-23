// PC Crasher: finds which piece of Chrome's startup takes the PC down.
// Nothing runs until you pick a test, read what it does and type GO. See README.md.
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

struct Start { std::string id, test; ULONGLONG wall = 0, tick = 0; bool ended = false; std::string last; };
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
        else if (c[0] == "STEP" && c.size() >= 5) p.latest.last = c[3] + ": " + c[4];
        else if (c[0] == "END") {
            p.latest.ended = true;
            if (c[2] == "survived") p.history[p.latest.test].survived++;
            if (c[2] == "crashed") { p.history[p.latest.test].crashed++; p.crashes.push_back(p.latest.test + "\n      last step reached: " + p.latest.last); }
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

static void RunMimic(const Parts& parts) {
    auto one = [](const std::string& p) {
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        Step(p, "begin"); RunPart(p, [&](const std::string& s) { Step(p, s); }); Step(p, "done");
    };
    std::vector<std::thread> bg;  // Chrome does these while its graphics start up
    for (auto& p : parts) if (RunsInBackground(p)) bg.emplace_back(one, p);
    for (auto& p : parts) if (!RunsInBackground(p)) one(p);
    for (auto& t : bg) t.join();
    Step("hold", "everything ran, waiting 5 seconds"); Sleep(5000);
}

static bool IsClean(const std::string& key) { return key.rfind("chrome:clean:", 0) == 0; }
static const Variant* FindVariant(const std::string& key) {
    for (auto& v : ChromeVariants()) if (key.substr(key.rfind(':') + 1) == v.name) return &v;
    return nullptr;
}
// The exact command, used both for the preview on screen and for the run itself.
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
    if (!clean && ChromeRunning()) { Step("chrome", "Chrome is already running in the background, so this would not be a fresh start"); return false; }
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

static void Report(const Past& p, const Decision& d) {
    std::wstring path = g_dir + L"\\report.txt"; FILE* f = _wfopen(path.c_str(), L"wb"); if (!f) return;
    fprintf(f, "PC Crasher report\r\n\r\n%s\r\n\r\nTests so far:\r\n", d.test.empty() ? d.verdict.c_str() : "No conclusion yet.");
    for (auto& h : p.history) fprintf(f, "  crashed %d, survived %d   %s\r\n", h.second.crashed, h.second.survived, h.first.c_str());
    fprintf(f, "\r\nEach crash:\r\n"); for (auto& c : p.crashes) fprintf(f, "  %s\r\n", c.c_str());
    fprintf(f, "\r\nWindows' own crash records, last 7 days (41 = lost power or reset without shutting down, 1001 = blue screen, WHEA = hardware error, 4101 = graphics driver reset):\r\n\r\n");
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

// ---- the menu ----

struct Info { const char* name; const char* title; const char* does; };
static const Info kInfo[] = {
    {"processes", "Start 12 programs at once", "Starts 12 hidden copies of this program. Each uses 64 MB of memory and one processor thread for under a second, then closes itself."},
    {"cpu", "Processor jump", "Takes every processor thread from idle to full load for 2.5 seconds. Heavier than Chrome itself."},
    {"disk", "Read big files", "Reads Chrome's large files from the drive, or Windows' own if Chrome is missing. It only reads them."},
    {"network", "Secure connection", "Opens one connection to www.google.com/generate_204, the address Chrome uses to check it is online. Sends nothing about you or this PC."},
    {"devices", "List devices", "Counts your audio devices, monitors and connected hardware. Changes none of them."},
    {"gpu_enum", "List graphics cards", "Reads each graphics card's name, memory and driver version, and each screen's modes."},
    {"d3d11", "Open Direct3D 11", "Opens the graphics system Chrome normally draws with, on each graphics card. Draws nothing."},
    {"d3d12", "Open Direct3D 12", "Opens the newer graphics system on each graphics card and sends it one empty job."},
    {"directml", "Open DirectML", "Opens Windows' machine-learning layer on the graphics card. Runs no model."},
    {"shaders", "Build shaders", "Compiles 40 small graphics programs and hands them to the driver."},
    {"window", "Show a window", "Shows a plain colored window for about 2 seconds, put on screen the way Chrome does it."},
    {"render", "Graphics card jump", "Takes the graphics card from idle to four rising loads of 0.7 seconds each. Probably heavier than Chrome itself."},
    {"video", "Video hardware", "Opens each video decoder, then resizes 90 blank video frames."},
    {"overlay", "Ask about overlays", "Asks each screen whether it supports hardware overlays and HDR. Changes no settings."},
};
static const Info& Describe(const std::string& name) {
    for (auto& i : kInfo) if (name == i.name) return i;
    return kInfo[0];
}

static std::string Ask(const char* prompt) {
    printf("%s", prompt); fflush(stdout); std::string s;
    if (!std::getline(std::cin, s)) return "q";
    while (!s.empty() && isspace((unsigned char)s.back())) s.pop_back();
    while (!s.empty() && isspace((unsigned char)s.front())) s.erase(0, 1);
    for (auto& c : s) c = (char)tolower((unsigned char)c);
    return s;
}

static std::string Utf8(const std::wstring& w) {
    std::string s(w.size() * 3 + 1, 0); s.resize(WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), &s[0], (int)s.size(), nullptr, nullptr)); return s;
}

// Everything a test will do, in plain words, before anything happens.
static void ShowPlan(const std::string& test) {
    printf("\n---------------- What this will do ----------------\n");
    if (test.rfind("mimic:", 0) == 0) {
        Parts p = Split(test.substr(6));
        for (auto& x : p) printf("\n* %s\n  %s\n", Describe(x).title, Describe(x).does);
        printf("\nThen it waits 5 seconds and stops.\n");
        if (p.size() > 1) printf("The processor, file and connection parts run alongside the others, as in Chrome.\n");
    } else {
        const Variant* v = FindVariant(test); std::wstring exe = FindChrome();
        printf("\n* Open the real Google Chrome with %s.\n", IsClean(test) ? "a new, empty profile" : "your own profile, tabs and extensions");
        if (v) printf("* Chrome's own switch %s takes away %s.\n  This applies to this one launch. No Chrome file is changed.\n", v->flags, v->meaning);
        else printf("* Nothing in Chrome is changed.\n");
        printf("* %s\n", IsClean(test) ? "After 15 seconds, close that test copy." : "Leave Chrome open for you.");
        if (exe.empty()) printf("\nChrome was not found on this PC, so this cannot run.\n");
        else printf("\nThe exact command:\n  %s\n", Utf8(ChromeCommand(test, exe)).c_str());
    }
    printf("\nIt writes only to the \"results\" folder next to this program.%s\n", IsClean(test) ? " Chrome's empty profile goes there too." : "");
    printf("If this part is the trigger, THE PC WILL CRASH. Save and close your work first.\n");
}

static std::string PickParts(const std::string& in) {
    if (in == "all") return MimicKey(AllParts());
    std::vector<bool> on(AllParts().size()); std::istringstream s(in); std::string w; bool any = false;
    while (s >> w) {
        size_t n = w.find_first_not_of("0123456789") == std::string::npos && w.size() < 4 ? strtoul(w.c_str(), nullptr, 10) : 0;
        if (n < 1 || n > on.size()) return "";
        on[n - 1] = any = true;
    }
    Parts p; for (size_t i = 0; i < on.size(); i++) if (on[i]) p.push_back(AllParts()[i]);
    return any ? MimicKey(p) : "";
}

static std::string PickChrome() {
    printf("\nThe real Chrome. Pick what to take away for one launch:\n\n   1  Nothing, plain Chrome\n");
    auto& v = ChromeVariants();
    for (size_t i = 0; i < v.size(); i++) printf("   %d  %s\n", (int)i + 2, v[i].meaning);
    size_t n = strtoul(Ask("\nNumber, or Enter to go back: ").c_str(), nullptr, 10);
    if (n < 1 || n > v.size() + 1) return "";
    std::string who = Ask("Type E for an empty profile or O for your own: ");
    if (who != "e" && who != "o") return "";
    return std::string(who == "e" ? "chrome:clean:" : "chrome:normal:") + (n == 1 ? "plain" : v[n - 2].name);
}

static std::string FriendlyName(const std::string& test) {
    if (test.rfind("mimic:", 0)) {
        const Variant* v = FindVariant(test);
        return std::string("Real Chrome, ") + (IsClean(test) ? "empty profile" : "your profile") + (v ? std::string(", without ") + v->meaning : "");
    }
    Parts p = Split(test.substr(6)); if (p.size() == AllParts().size()) return "All 14 parts";
    std::string s; for (auto& x : p) s += (s.empty() ? "" : " + ") + std::string(Describe(x).title); return s;
}

// A choice kept for next time, so no typing eats into the first seconds after sign-in.
static std::wstring SavedPath() { return g_dir + L"\\next.txt"; }
static bool KnownTest(const std::string& t) {
    if (t.rfind("mimic:", 0) == 0) {
        Parts p = Split(t.substr(6));
        for (auto& x : p) if (std::find(AllParts().begin(), AllParts().end(), x) == AllParts().end()) return false;
        return !p.empty();
    }
    return (IsClean(t) || t.rfind("chrome:normal:", 0) == 0) && (FindVariant(t) || t.substr(t.rfind(':') + 1) == "plain");
}
static std::string LoadSaved() {
    char b[512] = ""; FILE* f = _wfopen(SavedPath().c_str(), L"rb"); if (!f) return "";
    b[fread(b, 1, sizeof b - 1, f)] = 0; fclose(f); return KnownTest(b) ? b : "";
}
static bool Save(const std::string& test) {
    FILE* f = _wfopen(SavedPath().c_str(), L"wb"); if (!f) return false;
    bool ok = fwrite(test.data(), 1, test.size(), f) == test.size(); return !fclose(f) && ok;
}

static void ShowResults(const Past& p) {
    if (p.history.empty()) { printf("\nNo tests have counted yet.\n"); return; }
    printf("\nResults so far:\n");
    for (auto& h : p.history) printf("  crashed %d, survived %d   %s\n", h.second.crashed, h.second.survived, FriendlyName(h.first).c_str());
}

// Returns the test to run, or an empty string to quit. Runs nothing itself.
static std::string Menu(const Past& past) {
    std::string test = LoadSaved();
    if (!test.empty()) {
        ShowPlan(test);
        printf("\nYou saved this test last time.\n");
        if (Ask("Type GO to start it, or press Enter for the menu: ") == "go") return test;
    }
    for (;;) {
        printf("\nPC Crasher. Nothing runs until you type GO.\n\n");
        for (size_t i = 0; i < AllParts().size(); i++) printf("  %2d  %s\n", (int)i + 1, Describe(AllParts()[i]).title);
        printf("\n  Numbers   pick one or more parts, for example: 7 12\n  ALL       every part together\n  C         the real Chrome, with one thing taken away\n"
               "  S         suggest the next test from the results so far\n  R         results so far\n  Q         quit\n");
        std::string in = Ask("\nYour choice: "); test.clear();
        if (in == "q") return "";
        if (in == "r") { ShowResults(past); continue; }
        if (in == "c") test = PickChrome();
        else if (in == "s") {
            Decision d = Next(past.history);
            if (d.test.empty()) { printf("\n%s\n", d.verdict.c_str()); continue; }
            test = d.test;
        } else test = PickParts(in);
        if (test.empty()) { printf("\nNothing picked.\n"); continue; }
        ShowPlan(test);
        std::string go = Ask("\nType GO to start now, SAVE to keep it ready for your next start-up,\nor press Enter to go back: ");
        if (go == "go") return test;
        if (go == "save") printf(Save(test) ? "\nSaved. Shut down, start the PC, open this and type GO.\n" : "\nCould not save.\n");
    }
}

static int Finish(int code) { Ask("\nPress Enter to close."); return code; }

int main(int argc, char** argv) {
    bool anyTime = false;
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        if (a == "--child") return ChildMain();
        if (a == "--any-time") anyTime = true;
    }
    SetConsoleOutputCP(CP_UTF8);
    wchar_t exe[MAX_PATH]; GetModuleFileNameW(nullptr, exe, MAX_PATH);
    g_dir = exe; g_dir = g_dir.substr(0, g_dir.rfind(L'\\')) + L"\\results"; CreateDirectoryW(g_dir.c_str(), nullptr);
    HANDLE once = CreateMutexW(nullptr, TRUE, L"PCCrasherRunning");
    if (once && GetLastError() == ERROR_ALREADY_EXISTS) { printf("PC Crasher is already open.\n"); return Finish(1); }
    g_journal = CreateFileW((g_dir + L"\\journal.txt").c_str(), FILE_APPEND_DATA, FILE_SHARE_READ, nullptr, OPEN_ALWAYS, FILE_FLAG_WRITE_THROUGH, nullptr);
    if (g_journal == INVALID_HANDLE_VALUE) { printf("Cannot write next to the program. Move its folder to your Desktop or Documents.\n"); return Finish(1); }
    Write("");  // finishes any line that a power cut left half-written

    Past past = ReadJournal(); bool ranAlready = false;
    if (!past.latest.id.empty()) {
        ULONGLONG tick = GetTickCount64(), now = NowMs(); long long signIn = SinceSignIn();
        bool rebooted = tick < past.latest.tick || now - tick > past.latest.wall;
        if (!past.latest.ended) {
            Write("END\t" + past.latest.id + (rebooted ? "\tcrashed" : "\tinterrupted"));
            if (rebooted) printf("Last time the PC went down during:\n  %s\n  last step: %s\n", FriendlyName(past.latest.test).c_str(), past.latest.last.c_str());
            past = ReadJournal();
        }
        ranAlready = !rebooted && (signIn < 0 || (long long)(now - past.latest.wall) < signIn);
    }

    std::string test = Menu(past);
    if (test.empty()) return 0;
    DeleteFileW(SavedPath().c_str());  // a saved choice is used once and never repeats by itself

    ULONGLONG now = NowMs(); long long signIn = SinceSignIn(); g_id = std::to_string(now);
    Write("START\t" + g_id + "\t" + test + "\t" + std::to_string(now) + "\t" + std::to_string(GetTickCount64()) + "\t" + std::to_string(signIn));
    printf("\nRunning.\n");
    SetUnhandledExceptionFilter(OnFault);
    std::thread([] {  // a stuck driver call must not leave the test open forever
        Sleep(90000); if (g_done) return; std::string at; { std::lock_guard<std::mutex> l(g_lock); at = g_step; }
        Write("STEP\t" + g_id + "\t0\tprogram\tstuck for 90 seconds at " + at); Write("END\t" + g_id + "\tsurvived");
        printf("\nThis test got stuck, which is recorded. Restart the PC before the next one.\n"); fflush(stdout); ExitProcess(4);
    }).detach();

    bool valid = true;
    if (test.rfind("mimic:", 0) == 0) RunMimic(Split(test.substr(6))); else valid = RunChrome(test);
    // The crash only happens right after start-up, so a later pass proves nothing.
    bool late = !anyTime && (ranAlready || signIn > 120000);
    Write("END\t" + g_id + (!valid ? "\tnot-run" : late ? "\tlate" : "\tsurvived"));
    g_done = true;
    if (!valid) printf("\nThis test could not run. The reason is above.\n");
    else if (late) printf("\nNo crash, but this pass doesn't count: %s.\nA pass only counts as the first test within 2 minutes of signing in.\n", ranAlready ? "another test already ran since you signed in" : "it started too long after sign-in");
    else printf("\nThe PC survived this one.\n");
    past = ReadJournal(); Report(past, Next(past.history)); ShowResults(past);
    printf("\nA copy, with Windows' own crash records, is in results\\report.txt.\n");
    return Finish(0);
}
