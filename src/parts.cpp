// Each function imitates one thing Chrome does in its first seconds. Only
// ordinary documented Windows calls are used: the same kind any program makes.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "parts.h"
#include <windows.h>
#include <d3d11_1.h>
#include <d3d12.h>
#include <d3dcompiler.h>
#include <dcomp.h>
#include <dxgi1_6.h>
#include <immintrin.h>
#include <mmdeviceapi.h>
#include <setupapi.h>
#include <winhttp.h>
#include <wrl/client.h>
#include <atomic>
#include <cmath>
#include <map>
#include <thread>
#include <vector>
using Microsoft::WRL::ComPtr;

static std::string Hex(HRESULT hr) { char b[16]; sprintf(b, "0x%08lX", (unsigned long)hr); return b; }
static std::string Narrow(const wchar_t* w) {
    char b[512] = ""; WideCharToMultiByte(CP_UTF8, 0, w, -1, b, sizeof b, nullptr, nullptr); return b;
}
template <class T> static T Proc(const wchar_t* dll, const char* fn) {
    HMODULE m = LoadLibraryW(dll);
    return m ? reinterpret_cast<T>(reinterpret_cast<void*>(GetProcAddress(m, fn))) : nullptr;
}

// ---- processor, memory, storage, network, devices ----

__attribute__((target("avx2,fma"))) static float BurnAvx(ULONGLONG until) {
    __m256 a[8]; for (int i = 0; i < 8; i++) a[i] = _mm256_set1_ps(1.0f + i);
    const __m256 m = _mm256_set1_ps(0.999f), c = _mm256_set1_ps(0.001f);
    while (GetTickCount64() < until)
        for (int n = 0; n < 100000; n++) for (auto& x : a) x = _mm256_fmadd_ps(x, m, c);
    float out[8], s = 0; for (auto& x : a) { _mm256_storeu_ps(out, x); s += out[0]; } return s;
}
static float Burn(int ms) {
    ULONGLONG until = GetTickCount64() + ms;
    if (__builtin_cpu_supports("avx2") && __builtin_cpu_supports("fma")) return BurnAvx(until);
    volatile float x = 1; while (GetTickCount64() < until) for (int n = 0; n < 100000; n++) x = x * 0.999f + 0.001f;
    return x;
}

int ChildMain() {
    // A new Chrome process loads libraries, touches fresh memory, then runs script.
    for (auto d : {L"user32.dll", L"dxgi.dll", L"d3d11.dll", L"dwrite.dll", L"winhttp.dll"}) LoadLibraryW(d);
    const size_t size = 64 << 20;
    auto p = (volatile char*)VirtualAlloc(nullptr, size, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (p) for (size_t i = 0; i < size; i += 4096) p[i] = 1;
    Burn(700);
    return 0;
}

static void Processes(const Log& log) {
    wchar_t self[MAX_PATH]; GetModuleFileNameW(nullptr, self, MAX_PATH);
    std::vector<HANDLE> kids;
    for (int i = 0; i < 12; i++) {
        std::wstring cmd = L"\"" + std::wstring(self) + L"\" --child";
        STARTUPINFOW si{}; si.cb = sizeof si; PROCESS_INFORMATION pi{};
        if (CreateProcessW(self, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
            CloseHandle(pi.hThread); kids.push_back(pi.hProcess);
        }
    }
    log("started " + std::to_string(kids.size()) + " processes at once");
    for (HANDLE h : kids) { WaitForSingleObject(h, 20000); CloseHandle(h); }
}

static void Cpu(const Log& log) {
    unsigned n = std::max(1u, std::thread::hardware_concurrency());
    log("jumping from idle to full load on " + std::to_string(n) + " threads");
    std::vector<std::thread> t;
    for (unsigned i = 0; i < n; i++) t.emplace_back([] { volatile float x = Burn(2500); (void)x; });
    for (auto& x : t) x.join();
}

std::wstring FindChrome() {
    for (HKEY root : {HKEY_LOCAL_MACHINE, HKEY_CURRENT_USER}) {
        wchar_t b[MAX_PATH]; DWORD n = sizeof b;
        if (!RegGetValueW(root, L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\App Paths\\chrome.exe", nullptr, RRF_RT_REG_SZ, nullptr, b, &n)
            && GetFileAttributesW(b) != INVALID_FILE_ATTRIBUTES) return b;
    }
    return L"";
}

static ULONGLONG ReadUncached(const std::wstring& path) {
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_NO_BUFFERING, nullptr);
    if (f == INVALID_HANDLE_VALUE) return 0;
    const DWORD chunk = 4 << 20; ULONGLONG total = 0; DWORD got;
    void* buf = VirtualAlloc(nullptr, chunk, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    while (buf && ReadFile(f, buf, chunk, &got, nullptr) && got) total += got;
    if (buf) VirtualFree(buf, 0, MEM_RELEASE);
    CloseHandle(f); return total;
}

static void Disk(const Log& log) {
    // Chrome's own files if present, otherwise large Windows libraries.
    std::vector<std::wstring> dirs; std::wstring exe = FindChrome();
    if (!exe.empty()) {
        std::wstring app = exe.substr(0, exe.rfind(L'\\') + 1); WIN32_FIND_DATAW d;
        HANDLE h = FindFirstFileW((app + L"*").c_str(), &d);
        if (h != INVALID_HANDLE_VALUE) {
            do if ((d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && iswdigit(d.cFileName[0])) dirs.push_back(app + d.cFileName + L"\\");
            while (FindNextFileW(h, &d)); FindClose(h);
        }
    }
    ULONGLONG total = 0;
    for (auto& d : dirs) for (auto f : {L"chrome.dll", L"resources.pak", L"icudtl.dat", L"libGLESv2.dll", L"dxcompiler.dll"}) total += ReadUncached(d + f);
    if (!total) {
        wchar_t sys[MAX_PATH]; GetSystemDirectoryW(sys, MAX_PATH);
        for (auto f : {L"\\shell32.dll", L"\\d3d10warp.dll", L"\\mshtml.dll", L"\\d3dcompiler_47.dll"}) total += ReadUncached(std::wstring(sys) + f);
    }
    log("read " + std::to_string(total >> 20) + " MB straight from the drive");
}

static void Network(const Log& log) {
    // The connectivity check address Chrome itself uses. Sends nothing about this PC.
    DWORD status = 0, n = sizeof status;
    HINTERNET s = WinHttpOpen(L"Mozilla/5.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, nullptr, nullptr, 0);
    if (s) WinHttpSetTimeouts(s, 4000, 4000, 4000, 4000);
    HINTERNET c = s ? WinHttpConnect(s, L"www.google.com", INTERNET_DEFAULT_HTTPS_PORT, 0) : nullptr;
    HINTERNET r = c ? WinHttpOpenRequest(c, L"GET", L"/generate_204", nullptr, nullptr, nullptr, WINHTTP_FLAG_SECURE) : nullptr;
    if (r && WinHttpSendRequest(r, nullptr, 0, nullptr, 0, 0, 0) && WinHttpReceiveResponse(r, nullptr))
        WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &status, &n, nullptr);
    log("HTTPS status " + std::to_string(status));
    for (HINTERNET h : {r, c, s}) if (h) WinHttpCloseHandle(h);
}

static void Devices(const Log& log) {
    ComPtr<IMMDeviceEnumerator> e; ComPtr<IMMDeviceCollection> list; UINT audio = 0;
    if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&e))) &&
        SUCCEEDED(e->EnumAudioEndpoints(eAll, DEVICE_STATE_ACTIVE, &list))) list->GetCount(&audio);
    log("audio endpoints: " + std::to_string(audio));
    HDEVINFO d = SetupDiGetClassDevsW(nullptr, nullptr, nullptr, DIGCF_ALLCLASSES | DIGCF_PRESENT);
    DWORD i = 0; SP_DEVINFO_DATA info{}; info.cbSize = sizeof info;
    if (d != INVALID_HANDLE_VALUE) { while (SetupDiEnumDeviceInfo(d, i, &info)) i++; SetupDiDestroyDeviceInfoList(d); }
    log("devices present: " + std::to_string(i) + ", monitors: " + std::to_string(GetSystemMetrics(SM_CMONITORS)));
}

// ---- graphics ----

struct Gpu { ComPtr<ID3D11Device> dev; ComPtr<ID3D11DeviceContext> ctx; };
static Gpu g_gpu;  // the adapter Chrome would pick; kept open like Chrome keeps it

static std::vector<ComPtr<IDXGIAdapter1>> Adapters() {
    std::vector<ComPtr<IDXGIAdapter1>> out; ComPtr<IDXGIFactory1> f; ComPtr<IDXGIAdapter1> a;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&f)))) return out;
    for (UINT i = 0; f->EnumAdapters1(i, a.ReleaseAndGetAddressOf()) == S_OK; i++) out.push_back(a);
    return out;
}
static std::string Name(IDXGIAdapter1* a) { DXGI_ADAPTER_DESC1 d{}; a->GetDesc1(&d); return Narrow(d.Description); }

static void GpuEnum(const Log& log) {
    for (auto& a : Adapters()) {
        DXGI_ADAPTER_DESC1 d{}; a->GetDesc1(&d);
        LARGE_INTEGER v{}; a->CheckInterfaceSupport(__uuidof(IDXGIDevice), &v);
        char ver[64]; sprintf(ver, "%u.%u.%u.%u", HIWORD(v.HighPart), LOWORD(v.HighPart), HIWORD(v.LowPart), LOWORD(v.LowPart));
        log("adapter: " + Name(a.Get()) + ", " + std::to_string(d.DedicatedVideoMemory >> 20) + " MB, driver " + ver);
        ComPtr<IDXGIOutput> o;
        for (UINT i = 0; a->EnumOutputs(i, o.ReleaseAndGetAddressOf()) == S_OK; i++) {
            DXGI_OUTPUT_DESC od{}; o->GetDesc(&od); UINT n = 0;
            o->GetDisplayModeList(DXGI_FORMAT_B8G8R8A8_UNORM, 0, &n, nullptr);
            log("  screen " + std::to_string(od.DesktopCoordinates.right - od.DesktopCoordinates.left) + "x" +
                std::to_string(od.DesktopCoordinates.bottom - od.DesktopCoordinates.top) + ", " + std::to_string(n) + " modes");
        }
    }
}

static HRESULT MakeD3D11(IDXGIAdapter* a, D3D_DRIVER_TYPE type, Gpu& g) {
    D3D_FEATURE_LEVEL want[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0};
    return D3D11CreateDevice(a, type, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, want, 4, D3D11_SDK_VERSION, &g.dev, nullptr, &g.ctx);
}
static bool NeedGpu(const Log& log) {
    if (g_gpu.dev) return true;
    log("opening Direct3D 11 (needed by this part)");
    HRESULT hr = MakeD3D11(nullptr, D3D_DRIVER_TYPE_HARDWARE, g_gpu);
    if (FAILED(hr)) { log("no hardware device " + Hex(hr) + ", using software"); hr = MakeD3D11(nullptr, D3D_DRIVER_TYPE_WARP, g_gpu); }
    if (FAILED(hr)) log("Direct3D 11 unavailable " + Hex(hr));
    return SUCCEEDED(hr);
}
static void D3D11Part(const Log& log) {
    for (auto& a : Adapters()) {
        log("opening Direct3D 11 on " + Name(a.Get()));
        Gpu g; HRESULT hr = MakeD3D11(a.Get(), D3D_DRIVER_TYPE_UNKNOWN, g); log("result " + Hex(hr));
        if (SUCCEEDED(hr) && !g_gpu.dev) g_gpu = g;
    }
}

static ComPtr<ID3D12Device> MakeD3D12(IDXGIAdapter1* a) {
    ComPtr<ID3D12Device> d;
    auto create = Proc<PFN_D3D12_CREATE_DEVICE>(L"d3d12.dll", "D3D12CreateDevice");
    if (create) for (int fl : {0xc200, 0xc100, 0xc000, 0xb100, 0xb000})
        if (SUCCEEDED(create(a, (D3D_FEATURE_LEVEL)fl, IID_PPV_ARGS(&d)))) break;
    return d;
}
static void D3D12Part(const Log& log) {
    for (auto& a : Adapters()) {
        log("opening Direct3D 12 on " + Name(a.Get()));
        auto d = MakeD3D12(a.Get()); if (!d) { log("not available"); continue; }
        D3D12_COMMAND_QUEUE_DESC q{}; ComPtr<ID3D12CommandQueue> queue; ComPtr<ID3D12Fence> fence;
        d->CreateCommandQueue(&q, IID_PPV_ARGS(&queue)); d->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence));
        if (queue && fence) { queue->Signal(fence.Get(), 1); for (int i = 0; i < 200 && fence->GetCompletedValue() < 1; i++) Sleep(5); }
        log("queue ran");
    }
}
static void DirectMl(const Log& log) {
    using Fn = HRESULT(WINAPI*)(ID3D12Device*, UINT, UINT, REFIID, void**);
    static const GUID iid = {0x6dbd6437, 0x96fd, 0x423f, {0xa9, 0x8c, 0xae, 0x5e, 0x7c, 0x2a, 0x57, 0x3f}};
    auto create = Proc<Fn>(L"directml.dll", "DMLCreateDevice1"); auto all = Adapters();
    if (!create || all.empty()) { log("DirectML not present"); return; }
    log("opening DirectML on " + Name(all[0].Get()));
    auto d = MakeD3D12(all[0].Get()); ComPtr<IUnknown> ml;
    if (d) log("result " + Hex(create(d.Get(), 0, 0x1000, iid, (void**)ml.GetAddressOf())));
}

static const char kShader[] = R"(
cbuffer C : register(b0) { float seed; float steps; float2 pad; };
float4 vs(uint i : SV_VertexID) : SV_Position { return float4(i == 1 ? 3 : -1, i == 2 ? 3 : -1, 0, 1); }
float4 ps(float4 p : SV_Position) : SV_Target {
  float2 z = p.xy * 0.001 + seed; float s = 0;
  [loop] for (int i = 0; i < (int)steps; i++) { z = float2(z.x * z.x - z.y * z.y, 2 * z.x * z.y) * 0.5 + sin(z.yx + VARIANT); s += dot(z, z); }
  return float4(frac(s), frac(z), 1); })";

struct Shaders { ComPtr<ID3D11VertexShader> vs; ComPtr<ID3D11PixelShader> ps; };
static bool Compile(int variant, Shaders& s, const Log& log) {
    auto compile = Proc<pD3DCompile>(L"d3dcompiler_47.dll", "D3DCompile");
    if (!compile) { log("shader compiler missing"); return false; }
    std::string n = std::to_string(variant); D3D_SHADER_MACRO m[] = {{"VARIANT", n.c_str()}, {nullptr, nullptr}};
    ComPtr<ID3DBlob> v, p, err;
    HRESULT hr = compile(kShader, sizeof kShader - 1, nullptr, m, nullptr, "vs", "vs_4_0", 0, 0, &v, &err);
    if (SUCCEEDED(hr)) hr = compile(kShader, sizeof kShader - 1, nullptr, m, nullptr, "ps", "ps_4_0", 0, 0, &p, &err);
    if (SUCCEEDED(hr)) hr = g_gpu.dev->CreateVertexShader(v->GetBufferPointer(), v->GetBufferSize(), nullptr, &s.vs);
    if (SUCCEEDED(hr)) hr = g_gpu.dev->CreatePixelShader(p->GetBufferPointer(), p->GetBufferSize(), nullptr, &s.ps);
    if (FAILED(hr)) log("shader failed " + Hex(hr));
    return SUCCEEDED(hr);
}
static void ShaderPart(const Log& log) {
    if (!NeedGpu(log)) return;
    int ok = 0; for (int i = 0; i < 40; i++) { Shaders s; if (!Compile(i, s, log)) break; ok++; }
    log("built " + std::to_string(ok) + " shaders");
}

static void WaitGpu() {
    ComPtr<ID3D11Query> q; D3D11_QUERY_DESC d{D3D11_QUERY_EVENT, 0};
    if (FAILED(g_gpu.dev->CreateQuery(&d, &q))) return;
    g_gpu.ctx->End(q.Get()); g_gpu.ctx->Flush();
    for (ULONGLONG t = GetTickCount64(); g_gpu.ctx->GetData(q.Get(), nullptr, 0, 0) == S_FALSE && GetTickCount64() - t < 3000;) Sleep(0);
}
static void CheckLost(const Log& log) {
    HRESULT hr = g_gpu.dev->GetDeviceRemovedReason();
    if (FAILED(hr)) { log("GRAPHICS DRIVER RESET " + Hex(hr)); g_gpu = {}; }
}

static void Window(const Log& log) {
    if (!NeedGpu(log)) return;
    WNDCLASSW wc{}; wc.lpfnWndProc = DefWindowProcW; wc.hInstance = GetModuleHandleW(nullptr); wc.lpszClassName = L"PCCrasher"; RegisterClassW(&wc);
    HWND w = CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP, wc.lpszClassName, L"PC Crasher test window", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 80, 80, 1280, 800, nullptr, nullptr, wc.hInstance, nullptr);
    log(w ? "window open" : "window failed");
    ComPtr<IDXGIDevice> dx; ComPtr<IDXGIAdapter> a; ComPtr<IDXGIFactory2> f; ComPtr<IDXGISwapChain1> sc;
    g_gpu.dev.As(&dx); dx->GetAdapter(&a); a->GetParent(IID_PPV_ARGS(&f));
    DXGI_SWAP_CHAIN_DESC1 d{}; d.Width = 1264; d.Height = 761; d.Format = DXGI_FORMAT_B8G8R8A8_UNORM; d.SampleDesc.Count = 1;
    d.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT; d.BufferCount = 2; d.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL; d.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;
    using Fn = HRESULT(WINAPI*)(IDXGIDevice*, REFIID, void**);
    auto create = Proc<Fn>(L"dcomp.dll", "DCompositionCreateDevice");
    ComPtr<IDCompositionDevice> dc; ComPtr<IDCompositionTarget> target; ComPtr<IDCompositionVisual> visual;
    HRESULT hr = f ? f->CreateSwapChainForComposition(g_gpu.dev.Get(), &d, nullptr, &sc) : E_FAIL;
    log("composition swap chain " + Hex(hr));
    if (SUCCEEDED(hr) && create) hr = create(dx.Get(), __uuidof(IDCompositionDevice), (void**)dc.GetAddressOf());
    if (SUCCEEDED(hr) && dc) hr = dc->CreateTargetForHwnd(w, TRUE, &target);
    if (SUCCEEDED(hr) && dc) hr = dc->CreateVisual(&visual);
    if (SUCCEEDED(hr) && visual) { visual->SetContent(sc.Get()); target->SetRoot(visual.Get()); hr = dc->Commit(); }
    log("DirectComposition " + Hex(hr));
    if (sc) for (int i = 0; i < 120; i++) {
        MSG m; while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&m);
        ComPtr<ID3D11Texture2D> t; ComPtr<ID3D11RenderTargetView> v;
        if (FAILED(sc->GetBuffer(0, IID_PPV_ARGS(&t))) || FAILED(g_gpu.dev->CreateRenderTargetView(t.Get(), nullptr, &v))) break;
        float c[] = {0.1f, 0.3f + 0.3f * (float)sin(i * 0.1), 0.6f, 1}; g_gpu.ctx->ClearRenderTargetView(v.Get(), c);
        if (i == 0) log("showing first frame");
        if (FAILED(sc->Present(1, 0))) { log("present failed"); break; }
    }
    if (w) DestroyWindow(w);
    CheckLost(log);
}

static void Render(const Log& log) {
    Shaders s; if (!NeedGpu(log) || !Compile(0, s, log)) return;
    D3D11_TEXTURE2D_DESC td{1920, 1080, 1, 1, DXGI_FORMAT_B8G8R8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0};
    D3D11_BUFFER_DESC bd{16, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
    ComPtr<ID3D11Texture2D> t; ComPtr<ID3D11RenderTargetView> v; ComPtr<ID3D11Buffer> cb;
    if (FAILED(g_gpu.dev->CreateTexture2D(&td, nullptr, &t)) || FAILED(g_gpu.dev->CreateRenderTargetView(t.Get(), nullptr, &v)) || FAILED(g_gpu.dev->CreateBuffer(&bd, nullptr, &cb))) { log("setup failed"); return; }
    auto c = g_gpu.ctx; D3D11_VIEWPORT vp{0, 0, 1920, 1080, 0, 1};
    c->OMSetRenderTargets(1, v.GetAddressOf(), nullptr); c->RSSetViewports(1, &vp); c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    c->VSSetShader(s.vs.Get(), nullptr, 0); c->PSSetShader(s.ps.Get(), nullptr, 0); c->PSSetConstantBuffers(0, 1, cb.GetAddressOf());
    // Rising load, with an idle gap before each level: a jump from idle is what
    // stresses the power supply. Frames stay short so Windows sees no hang.
    for (float steps : {2.f, 16.f, 64.f, 128.f}) {
        Sleep(200); log("graphics load level " + std::to_string((int)steps)); int frames = 0;
        for (ULONGLONG end = GetTickCount64() + 700; GetTickCount64() < end; frames++) {
            float k[] = {frames * 0.01f, steps, 0, 0}; c->UpdateSubresource(cb.Get(), 0, nullptr, k, 0, 0); c->Draw(3, 0); WaitGpu();
        }
        log(std::to_string(frames) + " frames");
    }
    c->ClearState(); CheckLost(log);
}

static void Video(const Log& log) {
    ComPtr<ID3D11VideoDevice> vd; ComPtr<ID3D11VideoContext> vc;
    if (!NeedGpu(log)) return;
    if (FAILED(g_gpu.dev.As(&vd)) || FAILED(g_gpu.ctx.As(&vc))) { log("no video engine"); return; }
    UINT n = vd->GetVideoDecoderProfileCount(); int opened = 0; log("video profiles: " + std::to_string(n));
    for (UINT i = 0; i < n; i++) {
        GUID p; BOOL ok = FALSE; UINT configs = 0; D3D11_VIDEO_DECODER_CONFIG cfg; ComPtr<ID3D11VideoDecoder> dec;
        if (FAILED(vd->GetVideoDecoderProfile(i, &p)) || FAILED(vd->CheckVideoDecoderFormat(&p, DXGI_FORMAT_NV12, &ok)) || !ok) continue;
        D3D11_VIDEO_DECODER_DESC d{p, 1920, 1088, DXGI_FORMAT_NV12};
        if (FAILED(vd->GetVideoDecoderConfigCount(&d, &configs)) || !configs || FAILED(vd->GetVideoDecoderConfig(&d, 0, &cfg))) continue;
        if (SUCCEEDED(vd->CreateVideoDecoder(&d, &cfg, &dec))) opened++;
    }
    log("decoders opened: " + std::to_string(opened));
    D3D11_VIDEO_PROCESSOR_CONTENT_DESC cd{D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE, {60, 1}, 1920, 1080, {60, 1}, 1280, 720, D3D11_VIDEO_USAGE_PLAYBACK_NORMAL};
    D3D11_TEXTURE2D_DESC in{1920, 1080, 1, 1, DXGI_FORMAT_NV12, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_DECODER, 0, 0}, out = in;
    out.Width = 1280; out.Height = 720; out.Format = DXGI_FORMAT_B8G8R8A8_UNORM; out.BindFlags = D3D11_BIND_RENDER_TARGET;
    D3D11_VIDEO_PROCESSOR_INPUT_VIEW_DESC id{}; id.ViewDimension = D3D11_VPIV_DIMENSION_TEXTURE2D;
    D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC od{}; od.ViewDimension = D3D11_VPOV_DIMENSION_TEXTURE2D;
    ComPtr<ID3D11VideoProcessorEnumerator> e; ComPtr<ID3D11VideoProcessor> p; ComPtr<ID3D11Texture2D> ti, to; ComPtr<ID3D11VideoProcessorInputView> iv; ComPtr<ID3D11VideoProcessorOutputView> ov;
    if (FAILED(vd->CreateVideoProcessorEnumerator(&cd, &e)) || FAILED(vd->CreateVideoProcessor(e.Get(), 0, &p)) ||
        FAILED(g_gpu.dev->CreateTexture2D(&in, nullptr, &ti)) || FAILED(g_gpu.dev->CreateTexture2D(&out, nullptr, &to)) ||
        FAILED(vd->CreateVideoProcessorInputView(ti.Get(), e.Get(), &id, &iv)) || FAILED(vd->CreateVideoProcessorOutputView(to.Get(), e.Get(), &od, &ov))) { log("no video scaler"); return; }
    log("scaling video frames");
    D3D11_VIDEO_PROCESSOR_STREAM st{}; st.Enable = TRUE; st.pInputSurface = iv.Get(); int ok = 0;
    for (UINT i = 0; i < 90; i++) { ok += SUCCEEDED(vc->VideoProcessorBlt(p.Get(), ov.Get(), i, 1, &st)); WaitGpu(); Sleep(8); }
    log("frames scaled: " + std::to_string(ok)); CheckLost(log);
}

static void Overlay(const Log& log) {
    if (!NeedGpu(log)) return;
    for (auto& a : Adapters()) {
        ComPtr<IDXGIOutput> o;
        for (UINT i = 0; a->EnumOutputs(i, o.ReleaseAndGetAddressOf()) == S_OK; i++) {
            ComPtr<IDXGIOutput3> o3; ComPtr<IDXGIOutput6> o6; std::string s = "overlay support:";
            if (FAILED(o.As(&o3))) continue;
            Gpu g; if (FAILED(MakeD3D11(a.Get(), D3D_DRIVER_TYPE_UNKNOWN, g))) continue;
            for (auto f : {DXGI_FORMAT_NV12, DXGI_FORMAT_YUY2, DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_FORMAT_R10G10B10A2_UNORM, DXGI_FORMAT_P010}) {
                UINT flags = 0; o3->CheckOverlaySupport(f, g.dev.Get(), &flags); s += " " + std::to_string(flags);
            }
            DXGI_OUTPUT_DESC1 d{}; if (SUCCEEDED(o.As(&o6)) && SUCCEEDED(o6->GetDesc1(&d))) s += d.ColorSpace == DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020 ? ", HDR on" : ", HDR off";
            log(s);
        }
    }
}

bool RunsInBackground(const std::string& n) { return n == "processes" || n == "cpu" || n == "disk" || n == "network"; }
void RunPart(const std::string& n, const Log& log) {
    static const std::map<std::string, void (*)(const Log&)> all = {
        {"processes", Processes}, {"cpu", Cpu}, {"disk", Disk}, {"network", Network}, {"devices", Devices}, {"gpu_enum", GpuEnum}, {"d3d11", D3D11Part},
        {"d3d12", D3D12Part}, {"directml", DirectMl}, {"shaders", ShaderPart}, {"window", Window}, {"render", Render}, {"video", Video}, {"overlay", Overlay}};
    auto it = all.find(n); if (it != all.end()) it->second(log); else log("unknown part");
}
