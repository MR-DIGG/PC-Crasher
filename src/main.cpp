// PC Crasher: finds which piece of Chrome's startup takes the PC down.
// One launch = one test. See README.md.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <objbase.h>
#include <tlhelp32.h>
#include <conio.h>
#include <cstdio>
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

// Returns false if the test could not be run as intended.
static bool RunChrome(const std::string& key) {
    bool clean = key.rfind("chrome:clean:", 0) == 0; std::string name = key.substr(key.rfind(':') + 1), flags;
    for (auto& v : ChromeVariants()) if (name == v.name) flags = v.flags;
    std::wstring exe = FindChrome();
    if (exe.empty()) { Step("chrome", "Google Chrome was not found"); return false; }
    // An already-running Chrome would take over the launch and ignore the switches.
    if (!clean && ChromeRunning()) { Step("chrome", "Chrome is already running in the background, so this would not be a fresh start"); return false; }
    std::wstring cmd = L"\"" + exe + L"\" --no-first-run --no-default-browser-check " + std::wstring(flags.begin(), flags.end());
    if (clean) cmd += L" --user-data-dir=\"" + g_dir + L"\\chrome-test-profile\"";
    Step("chrome", "starting real Chrome, " + std::string(clean ? "empty profile " : "your profile ") + (flags.empty() ? "no changes" : flags));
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
    fprintf(f, "PC Crasher report\r\n\r\n%s\r\n\r\nTests so far:\r\n", d.test.empty() ? d.verdict.c_str() : "Still narrowing it down.");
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

static int Finish(int code, bool wait) {
    if (wait) { printf("\nPress any key to close."); _getch(); }
    return code;
}

int main(int argc, char** argv) {
    bool wait = true, anyTime = false; std::string only;
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        if (a == "--child") return ChildMain();
        if (a == "--no-wait") wait = false;
        if (a == "--any-time") anyTime = true;
        if (a == "--test" && i + 1 < argc) only = argv[++i];
    }
    wchar_t exe[MAX_PATH]; GetModuleFileNameW(nullptr, exe, MAX_PATH);
    g_dir = exe; g_dir = g_dir.substr(0, g_dir.rfind(L'\\')) + L"\\results"; CreateDirectoryW(g_dir.c_str(), nullptr);
    HANDLE once = CreateMutexW(nullptr, TRUE, L"PCCrasherRunning");
    if (once && GetLastError() == ERROR_ALREADY_EXISTS) { printf("PC Crasher is already running.\n"); return Finish(1, wait); }
    g_journal = CreateFileW((g_dir + L"\\journal.txt").c_str(), FILE_APPEND_DATA, FILE_SHARE_READ, nullptr, OPEN_ALWAYS, FILE_FLAG_WRITE_THROUGH, nullptr);
    if (g_journal == INVALID_HANDLE_VALUE) { printf("Cannot write next to the program. Move its folder to your Desktop or Documents.\n"); return Finish(1, wait); }
    Write("");  // finishes any line that a power cut left half-written

    Past past = ReadJournal();
    ULONGLONG tick = GetTickCount64(), now = NowMs(), bootedAt = now - tick; long long signIn = SinceSignIn();
    if (!past.latest.id.empty()) {
        bool rebooted = tick < past.latest.tick || bootedAt > past.latest.wall;
        if (!past.latest.ended) {
            Write("END\t" + past.latest.id + (rebooted ? "\tcrashed" : "\tinterrupted"));
            if (rebooted) printf("Last time the PC went down during:\n  %s\n  last step: %s\n\n", past.latest.test.c_str(), past.latest.last.c_str());
            past = ReadJournal();
        }
        bool sameSession = !rebooted && (signIn < 0 || (long long)(now - past.latest.wall) < signIn);
        if (sameSession && !anyTime) {
            Decision d = Next(past.history); Report(past, d);
            if (d.test.empty()) printf("%s\n", d.verdict.c_str());
            else printf("A test already ran since you signed in. Shut down, start the PC, and open this first.\n");
            return Finish(0, wait);
        }
    }

    Decision d = Next(past.history);
    if (!only.empty()) d = {only, ""};
    if (d.test.empty()) { Report(past, d); printf("%s\n\nDetails are in results\\report.txt.\n", d.verdict.c_str()); return Finish(0, wait); }

    g_id = std::to_string(now);
    Write("START\t" + g_id + "\t" + d.test + "\t" + std::to_string(now) + "\t" + std::to_string(tick) + "\t" + std::to_string(signIn));
    printf("Testing: %s\n", d.test.c_str());
    SetUnhandledExceptionFilter(OnFault);
    std::thread([] {  // a stuck driver call must not leave the test open forever
        Sleep(90000); std::string at; { std::lock_guard<std::mutex> l(g_lock); at = g_step; }
        Write("STEP\t" + g_id + "\t0\tprogram\tstuck for 90 seconds at " + at); Write("END\t" + g_id + "\tsurvived");
        printf("\nThis test got stuck, which is recorded. Restart the PC and open this again.\n"); ExitProcess(4);
    }).detach();

    bool valid = true;
    if (d.test.rfind("mimic:", 0) == 0) RunMimic(Split(d.test.substr(6))); else valid = RunChrome(d.test);
    // The crash only happens right after start-up, so a late pass proves nothing.
    bool late = signIn > 120000 && !anyTime;
    Write("END\t" + g_id + (!valid ? "\tnot-run" : late ? "\tlate" : "\tsurvived"));
    if (!valid) printf("\nThis test could not run. The reason is above.\n");
    else if (late) printf("\nNo crash, but this was opened %lld seconds after sign-in, so it does not count.\nOpen it within 2 minutes of signing in.\n", signIn / 1000);
    else printf("\nThe PC survived this one.\n");
    past = ReadJournal(); d = Next(past.history); Report(past, d);
    if (d.test.empty()) printf("\n%s\n\nDetails are in results\\report.txt.\n", d.verdict.c_str());
    else printf("Next: shut down, start the PC, and open this first.\n");
    fflush(stdout); return Finish(0, wait);
}
