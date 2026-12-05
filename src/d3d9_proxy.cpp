#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d9.h>
#include <d3dcompiler.h>
#include <string>
#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <cwchar>

#pragma comment(lib, "d3dcompiler.lib")

static_assert(sizeof(void*) == 4, "GameScaler_DX9_x86 must be compiled for Win32 / x86.");

// -----------------------------------------------------------------------------
// Module / real-system DLL loading
// -----------------------------------------------------------------------------
static HMODULE g_module = nullptr;
static HMODULE g_realD3D9 = nullptr;
static INIT_ONCE g_initOnce = INIT_ONCE_STATIC_INIT;
static std::wstring g_moduleDir;
static std::wstring g_configPath;
static std::wstring g_logPath;
static SRWLOCK g_hookLock = SRWLOCK_INIT;

static bool InitProxyPaths()
{
    wchar_t modulePath[MAX_PATH * 4] = {};
    DWORD n = GetModuleFileNameW(g_module, modulePath, static_cast<DWORD>(_countof(modulePath)));
    if (!n || n >= _countof(modulePath))
        return false;

    std::wstring full(modulePath, n);
    const size_t slash = full.find_last_of(L"\\/");
    g_moduleDir = (slash == std::wstring::npos) ? L"." : full.substr(0, slash);
    g_configPath = g_moduleDir + L"\\gamescaler.ini";
    g_logPath = g_moduleDir + L"\\gamescaler_dx9.log";

    wchar_t systemDir[MAX_PATH * 2] = {};
    UINT sysLen = GetSystemDirectoryW(systemDir, _countof(systemDir));
    if (!sysLen || sysLen >= _countof(systemDir))
        return false;

    std::wstring realPath(systemDir, sysLen);
    realPath += L"\\d3d9.dll";
    g_realD3D9 = LoadLibraryW(realPath.c_str());
    return g_realD3D9 != nullptr;
}

static BOOL CALLBACK InitOnceCallback(PINIT_ONCE, PVOID, PVOID*)
{
    return InitProxyPaths() ? TRUE : FALSE;
}

static bool EnsureInitialized()
{
    return InitOnceExecuteOnce(&g_initOnce, InitOnceCallback, nullptr, nullptr) != FALSE;
}

static FARPROC RealProc(const char* name)
{
    if (!EnsureInitialized() || !g_realD3D9)
        return nullptr;
    return GetProcAddress(g_realD3D9, name);
}

// -----------------------------------------------------------------------------
// Small file logger. Log is written beside d3d9.dll.
// -----------------------------------------------------------------------------
static void Log(const wchar_t* format, ...)
{
    if (!EnsureInitialized())
        return;

    wchar_t message[1400] = {};
    va_list args;
    va_start(args, format);
    _vsnwprintf_s(message, _countof(message), _TRUNCATE, format, args);
    va_end(args);

    SYSTEMTIME st{};
    GetLocalTime(&st);
    wchar_t line[1700] = {};
    _snwprintf_s(line, _countof(line), _TRUNCATE,
        L"[%02u:%02u:%02u.%03u] %s\r\n",
        st.wHour, st.wMinute, st.wSecond, st.wMilliseconds, message);

    HANDLE file = CreateFileW(g_logPath.c_str(), FILE_APPEND_DATA,
        FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS,
        FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return;

    DWORD written = 0;
    WriteFile(file, line, static_cast<DWORD>(wcslen(line) * sizeof(wchar_t)), &written, nullptr);
    CloseHandle(file);
}

// -----------------------------------------------------------------------------
// AHK-owned runtime switch. Stale config must not leave the scaler on forever:
// GamePid must match this process and OwnerPid must still be alive.
// -----------------------------------------------------------------------------
static LONG g_enabled = 0;
static DWORD g_lastConfigPoll = 0;
static bool g_configWasEnabled = false;
static float g_antiRingingStrength = 0.65f;

static bool IsProcessAlive(DWORD pid)
{
    if (!pid)
        return false;

    HANDLE process = OpenProcess(SYNCHRONIZE, FALSE, pid);
    if (!process)
        return false;

    const DWORD wait = WaitForSingleObject(process, 0);
    CloseHandle(process);
    return wait == WAIT_TIMEOUT;
}

static void PollConfig()
{
    const DWORD now = GetTickCount();
    if (now - g_lastConfigPoll < 350)
        return;
    g_lastConfigPoll = now;

    if (!EnsureInitialized()) {
        InterlockedExchange(&g_enabled, 0);
        return;
    }

    const int requested = GetPrivateProfileIntW(L"GameScaler", L"Enabled", 0, g_configPath.c_str());
    const DWORD gamePid = GetPrivateProfileIntW(L"GameScaler", L"GamePid", 0, g_configPath.c_str());
    const DWORD ownerPid = GetPrivateProfileIntW(L"GameScaler", L"OwnerPid", 0, g_configPath.c_str());
    const int antiRinging = GetPrivateProfileIntW(L"GameScaler", L"AntiRinging", 65, g_configPath.c_str());
    g_antiRingingStrength = static_cast<float>((antiRinging < 0 ? 0 : (antiRinging > 100 ? 100 : antiRinging))) / 100.0f;

    const bool valid = requested == 1
        && gamePid == GetCurrentProcessId()
        && ownerPid != 0
        && IsProcessAlive(ownerPid);

    InterlockedExchange(&g_enabled, valid ? 1 : 0);

    const bool nowEnabled = valid;
    if (nowEnabled != g_configWasEnabled) {
        g_configWasEnabled = nowEnabled;
        Log(L"AHK configuration changed: scaler %s", nowEnabled ? L"ENABLED" : L"DISABLED");
    }
}

// -----------------------------------------------------------------------------
// D3D9 hook typedefs and original entry points.
// IDirect3D9::CreateDevice is vtable slot 16.
// IDirect3D9Ex::CreateDeviceEx is vtable slot 20.
// IDirect3DDevice9: CreateAdditionalSwapChain 13, GetSwapChain 14,
// Reset 16, Present 17. IDirect3DSwapChain9::Present is slot 3.
// -----------------------------------------------------------------------------
using CreateDeviceFn = HRESULT (STDMETHODCALLTYPE*)(IDirect3D9*, UINT, D3DDEVTYPE,
    HWND, DWORD, D3DPRESENT_PARAMETERS*, IDirect3DDevice9**);
using CreateDeviceExFn = HRESULT (STDMETHODCALLTYPE*)(IDirect3D9Ex*, UINT, D3DDEVTYPE,
    HWND, DWORD, D3DPRESENT_PARAMETERS*, D3DDISPLAYMODEEX*, IDirect3DDevice9Ex**);
using CreateAdditionalSwapChainFn = HRESULT (STDMETHODCALLTYPE*)(IDirect3DDevice9*,
    D3DPRESENT_PARAMETERS*, IDirect3DSwapChain9**);
using GetSwapChainFn = HRESULT (STDMETHODCALLTYPE*)(IDirect3DDevice9*, UINT, IDirect3DSwapChain9**);
using ResetFn = HRESULT (STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRESENT_PARAMETERS*);
using DevicePresentFn = HRESULT (STDMETHODCALLTYPE*)(IDirect3DDevice9*, const RECT*,
    const RECT*, HWND, const RGNDATA*);
using ChainPresentFn = HRESULT (STDMETHODCALLTYPE*)(IDirect3DSwapChain9*, const RECT*,
    const RECT*, HWND, const RGNDATA*, DWORD);

static CreateDeviceFn g_originalCreateDevice = nullptr;
static CreateDeviceExFn g_originalCreateDeviceEx = nullptr;
static CreateAdditionalSwapChainFn g_originalCreateAdditionalSwapChain = nullptr;
static GetSwapChainFn g_originalGetSwapChain = nullptr;
static ResetFn g_originalReset = nullptr;
static DevicePresentFn g_originalDevicePresent = nullptr;
static ChainPresentFn g_originalChainPresent = nullptr;

static HRESULT STDMETHODCALLTYPE HookCreateDevice(IDirect3D9*, UINT, D3DDEVTYPE,
    HWND, DWORD, D3DPRESENT_PARAMETERS*, IDirect3DDevice9**);
static HRESULT STDMETHODCALLTYPE HookCreateDeviceEx(IDirect3D9Ex*, UINT, D3DDEVTYPE,
    HWND, DWORD, D3DPRESENT_PARAMETERS*, D3DDISPLAYMODEEX*, IDirect3DDevice9Ex**);
static HRESULT STDMETHODCALLTYPE HookCreateAdditionalSwapChain(IDirect3DDevice9*,
    D3DPRESENT_PARAMETERS*, IDirect3DSwapChain9**);
static HRESULT STDMETHODCALLTYPE HookGetSwapChain(IDirect3DDevice9*, UINT, IDirect3DSwapChain9**);
static HRESULT STDMETHODCALLTYPE HookReset(IDirect3DDevice9*, D3DPRESENT_PARAMETERS*);
static HRESULT STDMETHODCALLTYPE HookDevicePresent(IDirect3DDevice9*, const RECT*, const RECT*, HWND, const RGNDATA*);
static HRESULT STDMETHODCALLTYPE HookChainPresent(IDirect3DSwapChain9*, const RECT*, const RECT*, HWND, const RGNDATA*, DWORD);

static bool PatchVtableSlot(void* object, size_t slot, void* replacement, void** original)
{
    if (!object)
        return false;

    AcquireSRWLockExclusive(&g_hookLock);
    void** vtable = *reinterpret_cast<void***>(object);
    DWORD oldProtect = 0;
    bool ok = false;

    if (VirtualProtect(&vtable[slot], sizeof(void*), PAGE_EXECUTE_READWRITE, &oldProtect)) {
        void* current = vtable[slot];
        if (current != replacement) {
            if (original && !*original)
                *original = current;
            vtable[slot] = replacement;
        }
        DWORD ignored = 0;
        VirtualProtect(&vtable[slot], sizeof(void*), oldProtect, &ignored);
        ok = true;
    }

    ReleaseSRWLockExclusive(&g_hookLock);
    return ok;
}

static void PatchSwapChain(IDirect3DSwapChain9* chain)
{
    if (!chain)
        return;
    PatchVtableSlot(chain, 3, reinterpret_cast<void*>(&HookChainPresent),
        reinterpret_cast<void**>(&g_originalChainPresent));
}

static void PatchDevice(IDirect3DDevice9* device)
{
    if (!device)
        return;

    PatchVtableSlot(device, 13, reinterpret_cast<void*>(&HookCreateAdditionalSwapChain),
        reinterpret_cast<void**>(&g_originalCreateAdditionalSwapChain));
    PatchVtableSlot(device, 14, reinterpret_cast<void*>(&HookGetSwapChain),
        reinterpret_cast<void**>(&g_originalGetSwapChain));
    PatchVtableSlot(device, 16, reinterpret_cast<void*>(&HookReset),
        reinterpret_cast<void**>(&g_originalReset));
    PatchVtableSlot(device, 17, reinterpret_cast<void*>(&HookDevicePresent),
        reinterpret_cast<void**>(&g_originalDevicePresent));

    // Install the swap-chain Present hook immediately, including for games that
    // retain the implicit chain and call IDirect3DSwapChain9::Present directly.
    IDirect3DSwapChain9* primaryChain = nullptr;
    if (SUCCEEDED(device->GetSwapChain(0, &primaryChain)) && primaryChain) {
        PatchSwapChain(primaryChain);
        primaryChain->Release();
    }
}

static void PatchD3D9(IDirect3D9* d3d)
{
    if (!d3d)
        return;
    PatchVtableSlot(d3d, 16, reinterpret_cast<void*>(&HookCreateDevice),
        reinterpret_cast<void**>(&g_originalCreateDevice));
}

static void PatchD3D9Ex(IDirect3D9Ex* d3d)
{
    if (!d3d)
        return;
    PatchVtableSlot(d3d, 16, reinterpret_cast<void*>(&HookCreateDevice),
        reinterpret_cast<void**>(&g_originalCreateDevice));
    PatchVtableSlot(d3d, 20, reinterpret_cast<void*>(&HookCreateDeviceEx),
        reinterpret_cast<void**>(&g_originalCreateDeviceEx));
}

// -----------------------------------------------------------------------------
// Lanczos renderer state. One D3D9 device is supported per game process in this
// first x86 milestone. The game backbuffer is copied GPU-to-GPU into a texture;
// an additional windowed swap chain presents the filtered image at client size.
// -----------------------------------------------------------------------------
static IDirect3DDevice9* g_ownerDevice = nullptr; // non-owning identity only
static IDirect3DTexture9* g_sourceTexture = nullptr;
static IDirect3DPixelShader9* g_lanczosShader = nullptr;
static IDirect3DSwapChain9* g_scaleSwapChain = nullptr;
static UINT g_sourceWidth = 0;
static UINT g_sourceHeight = 0;
static D3DFORMAT g_sourceFormat = D3DFMT_UNKNOWN;
static UINT g_outputWidth = 0;
static UINT g_outputHeight = 0;
static HWND g_outputWindow = nullptr;
static DWORD g_lastCreateErrorLog = 0;
static thread_local LONG g_presentDepth = 0;

static const char* kLanczosShader = R"HLSL(
// GameScaler DX9 x86 - Lanczos3 pixel shader, Shader Model 3.0.
// Separable 6x6 kernel (36 texture samples) with optional anti-ringing.
// The 12 1D weights are computed once per output pixel, then reused for all taps.

sampler2D SourceTexture : register(s0);
float4 SourceSize      : register(c0); // xy = source width/height
float4 AntiRinging     : register(c1); // x = anti-ringing strength 0..1

static const float PI = 3.14159265358979323846;

float Sinc(float x)
{
    if (abs(x) < 0.00001)
        return 1.0;
    float px = PI * x;
    return sin(px) / px;
}

float Lanczos3(float x)
{
    x = abs(x);
    if (x >= 3.0)
        return 0.0;
    return Sinc(x) * Sinc(x / 3.0);
}

float4 PSMain(float2 uv : TEXCOORD0) : COLOR0
{
    float2 sourcePosition = uv * SourceSize.xy - 0.5;
    float2 basePosition = floor(sourcePosition);
    float2 fraction = sourcePosition - basePosition;

    // Compute one-dimensional filter weights once, rather than evaluating sin()
    // again for every 2D tap.
    float wx0 = Lanczos3(fraction.x + 2.0);
    float wx1 = Lanczos3(fraction.x + 1.0);
    float wx2 = Lanczos3(fraction.x);
    float wx3 = Lanczos3(fraction.x - 1.0);
    float wx4 = Lanczos3(fraction.x - 2.0);
    float wx5 = Lanczos3(fraction.x - 3.0);
    float wy0 = Lanczos3(fraction.y + 2.0);
    float wy1 = Lanczos3(fraction.y + 1.0);
    float wy2 = Lanczos3(fraction.y);
    float wy3 = Lanczos3(fraction.y - 1.0);
    float wy4 = Lanczos3(fraction.y - 2.0);
    float wy5 = Lanczos3(fraction.y - 3.0);

    float invX = rcp(max(wx0 + wx1 + wx2 + wx3 + wx4 + wx5, 0.000001));
    float invY = rcp(max(wy0 + wy1 + wy2 + wy3 + wy4 + wy5, 0.000001));
    wx0 *= invX; wx1 *= invX; wx2 *= invX;
    wx3 *= invX; wx4 *= invX; wx5 *= invX;
    wy0 *= invY; wy1 *= invY; wy2 *= invY;
    wy3 *= invY; wy4 *= invY; wy5 *= invY;

    float4 color = 0.0;
    // Each tap samples a texel centre using point filtering. Clamp addressing
    // handles the kernel at the image edges.
    #define TAP(X, Y, WX, WY) color += tex2D(SourceTexture, (basePosition + float2(X, Y) + 0.5) / SourceSize.xy) * (WX) * (WY)
    TAP(-2, -2, wx0, wy0);
    TAP(-1, -2, wx1, wy0);
    TAP(0, -2, wx2, wy0);
    TAP(1, -2, wx3, wy0);
    TAP(2, -2, wx4, wy0);
    TAP(3, -2, wx5, wy0);
    TAP(-2, -1, wx0, wy1);
    TAP(-1, -1, wx1, wy1);
    TAP(0, -1, wx2, wy1);
    TAP(1, -1, wx3, wy1);
    TAP(2, -1, wx4, wy1);
    TAP(3, -1, wx5, wy1);
    TAP(-2, 0, wx0, wy2);
    TAP(-1, 0, wx1, wy2);
    TAP(0, 0, wx2, wy2);
    TAP(1, 0, wx3, wy2);
    TAP(2, 0, wx4, wy2);
    TAP(3, 0, wx5, wy2);
    TAP(-2, 1, wx0, wy3);
    TAP(-1, 1, wx1, wy3);
    TAP(0, 1, wx2, wy3);
    TAP(1, 1, wx3, wy3);
    TAP(2, 1, wx4, wy3);
    TAP(3, 1, wx5, wy3);
    TAP(-2, 2, wx0, wy4);
    TAP(-1, 2, wx1, wy4);
    TAP(0, 2, wx2, wy4);
    TAP(1, 2, wx3, wy4);
    TAP(2, 2, wx4, wy4);
    TAP(3, 2, wx5, wy4);
    TAP(-2, 3, wx0, wy5);
    TAP(-1, 3, wx1, wy5);
    TAP(0, 3, wx2, wy5);
    TAP(1, 3, wx3, wy5);
    TAP(2, 3, wx4, wy5);
    TAP(3, 3, wx5, wy5);
    #undef TAP

    // Anti-ringing: constrain the Lanczos result to the range of its nearest
    // horizontal/vertical neighbours, matching the uploaded Lanczos shader design.
    float2 texel = 1.0 / SourceSize.xy;
    float3 n0 = tex2D(SourceTexture, uv + float2(-texel.x, 0.0)).rgb;
    float3 n1 = tex2D(SourceTexture, uv + float2( texel.x, 0.0)).rgb;
    float3 n2 = tex2D(SourceTexture, uv + float2(0.0, -texel.y)).rgb;
    float3 n3 = tex2D(SourceTexture, uv + float2(0.0,  texel.y)).rgb;
    float3 minimumSample = min(min(n0, n1), min(n2, n3));
    float3 maximumSample = max(max(n0, n1), max(n2, n3));
    color.rgb = lerp(color.rgb, clamp(color.rgb, minimumSample, maximumSample), saturate(AntiRinging.x));
    color.a = 1.0;
    return color;
}
)HLSL";

static void ReleasePtr(IUnknown*& p)
{
    if (p) {
        p->Release();
        p = nullptr;
    }
}

template <class T>
static void SafeRelease(T*& p)
{
    if (p) {
        p->Release();
        p = nullptr;
    }
}

static void ReleaseScaleResources(bool releaseShader)
{
    SafeRelease(g_scaleSwapChain);
    SafeRelease(g_sourceTexture);
    if (releaseShader)
        SafeRelease(g_lanczosShader);
    g_sourceWidth = g_sourceHeight = 0;
    g_sourceFormat = D3DFMT_UNKNOWN;
    g_outputWidth = g_outputHeight = 0;
    g_outputWindow = nullptr;
}

static bool EnsureShader(IDirect3DDevice9* device)
{
    if (g_lanczosShader)
        return true;

    ID3DBlob* bytecode = nullptr;
    ID3DBlob* errors = nullptr;
    const HRESULT compileHr = D3DCompile(kLanczosShader, strlen(kLanczosShader),
        "GameScaler_Lanczos3", nullptr, nullptr, "PSMain", "ps_3_0",
        D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &bytecode, &errors);

    if (FAILED(compileHr)) {
        if (errors && errors->GetBufferPointer()) {
            const char* text = static_cast<const char*>(errors->GetBufferPointer());
            Log(L"HLSL compile failed: %S", text);
        } else {
            Log(L"HLSL compile failed: HRESULT 0x%08X", static_cast<unsigned>(compileHr));
        }
        SafeRelease(errors);
        SafeRelease(bytecode);
        return false;
    }

    const HRESULT createHr = device->CreatePixelShader(
        static_cast<const DWORD*>(bytecode->GetBufferPointer()), &g_lanczosShader);
    SafeRelease(errors);
    SafeRelease(bytecode);

    if (FAILED(createHr)) {
        Log(L"CreatePixelShader failed: HRESULT 0x%08X", static_cast<unsigned>(createHr));
        return false;
    }

    Log(L"Lanczos3 pixel shader created (ps_3_0).");
    return true;
}

static bool GetDeviceWindow(IDirect3DDevice9* device, IDirect3DSwapChain9* sourceChain,
    HWND& hwnd, D3DPRESENT_PARAMETERS& sourcePP)
{
    ZeroMemory(&sourcePP, sizeof(sourcePP));
    hwnd = nullptr;

    if (sourceChain && SUCCEEDED(sourceChain->GetPresentParameters(&sourcePP)))
        hwnd = sourcePP.hDeviceWindow;

    if (!hwnd) {
        D3DDEVICE_CREATION_PARAMETERS cp{};
        if (SUCCEEDED(device->GetCreationParameters(&cp)))
            hwnd = cp.hFocusWindow;
    }

    return hwnd && IsWindow(hwnd);
}

static bool EnsureSourceTexture(IDirect3DDevice9* device,
    const D3DSURFACE_DESC& srcDesc)
{
    if (g_sourceTexture && g_sourceWidth == srcDesc.Width
        && g_sourceHeight == srcDesc.Height && g_sourceFormat == srcDesc.Format)
        return true;

    SafeRelease(g_sourceTexture);
    g_sourceWidth = g_sourceHeight = 0;
    g_sourceFormat = D3DFMT_UNKNOWN;

    HRESULT hr = device->CreateTexture(srcDesc.Width, srcDesc.Height, 1,
        D3DUSAGE_RENDERTARGET, srcDesc.Format, D3DPOOL_DEFAULT,
        &g_sourceTexture, nullptr);
    if (FAILED(hr)) {
        Log(L"CreateTexture(%u x %u, format %u) failed: 0x%08X",
            srcDesc.Width, srcDesc.Height, static_cast<unsigned>(srcDesc.Format),
            static_cast<unsigned>(hr));
        return false;
    }

    g_sourceWidth = srcDesc.Width;
    g_sourceHeight = srcDesc.Height;
    g_sourceFormat = srcDesc.Format;
    return true;
}

static bool EnsureOutputSwapChain(IDirect3DDevice9* device, HWND hwnd,
    const D3DSURFACE_DESC& srcDesc, UINT outputWidth, UINT outputHeight,
    const D3DPRESENT_PARAMETERS& sourcePP)
{
    if (!sourcePP.Windowed) {
        const DWORD now = GetTickCount();
        if (now - g_lastCreateErrorLog > 5000) {
            Log(L"Skipped: game swap chain is exclusive fullscreen. This prototype requires a windowed/borderless D3D9 swap chain.");
            g_lastCreateErrorLog = now;
        }
        return false;
    }

    if (g_scaleSwapChain && g_outputWidth == outputWidth
        && g_outputHeight == outputHeight && g_outputWindow == hwnd)
        return true;

    SafeRelease(g_scaleSwapChain);
    g_outputWidth = g_outputHeight = 0;
    g_outputWindow = nullptr;

    D3DPRESENT_PARAMETERS pp{};
    pp.BackBufferWidth = outputWidth;
    pp.BackBufferHeight = outputHeight;
    pp.BackBufferFormat = srcDesc.Format;
    pp.BackBufferCount = 1;
    pp.MultiSampleType = D3DMULTISAMPLE_NONE;
    pp.MultiSampleQuality = 0;
    pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
    pp.hDeviceWindow = hwnd;
    pp.Windowed = TRUE;
    pp.EnableAutoDepthStencil = FALSE;
    pp.AutoDepthStencilFormat = D3DFMT_UNKNOWN;
    pp.Flags = 0;
    pp.FullScreen_RefreshRateInHz = 0;
    pp.PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;

    const HRESULT hr = device->CreateAdditionalSwapChain(&pp, &g_scaleSwapChain);
    if (FAILED(hr)) {
        const DWORD now = GetTickCount();
        if (now - g_lastCreateErrorLog > 5000) {
            Log(L"CreateAdditionalSwapChain(%u x %u) failed: 0x%08X. The game may not support an additional windowed chain.",
                outputWidth, outputHeight, static_cast<unsigned>(hr));
            g_lastCreateErrorLog = now;
        }
        return false;
    }

    // The returned chain may have been patched by HookCreateAdditionalSwapChain;
    // patch it here too in case a driver returns a distinct COM vtable.
    PatchSwapChain(g_scaleSwapChain);
    g_outputWidth = outputWidth;
    g_outputHeight = outputHeight;
    g_outputWindow = hwnd;
    Log(L"Output swap chain ready: %u x %u", outputWidth, outputHeight);
    return true;
}

static bool CaptureSourceFrame(IDirect3DDevice9* device,
    IDirect3DSwapChain9* sourceChain)
{
    if (!device || !sourceChain)
        return false;

    HWND hwnd = nullptr;
    D3DPRESENT_PARAMETERS sourcePP{};
    if (!GetDeviceWindow(device, sourceChain, hwnd, sourcePP))
        return false;

    if (!sourcePP.Windowed)
        return false;

    IDirect3DSurface9* sourceBackBuffer = nullptr;
    HRESULT hr = sourceChain->GetBackBuffer(0, D3DBACKBUFFER_TYPE_MONO, &sourceBackBuffer);
    if (FAILED(hr) || !sourceBackBuffer)
        return false;

    D3DSURFACE_DESC sourceDesc{};
    hr = sourceBackBuffer->GetDesc(&sourceDesc);
    if (FAILED(hr)) {
        SafeRelease(sourceBackBuffer);
        return false;
    }

    RECT client{};
    if (!GetClientRect(hwnd, &client)) {
        SafeRelease(sourceBackBuffer);
        return false;
    }

    const UINT outW = static_cast<UINT>(client.right - client.left);
    const UINT outH = static_cast<UINT>(client.bottom - client.top);
    if (outW < 64 || outH < 64 || outW <= sourceDesc.Width || outH <= sourceDesc.Height) {
        SafeRelease(sourceBackBuffer);
        return false;
    }

    if (g_ownerDevice != device) {
        ReleaseScaleResources(true);
        g_ownerDevice = device;
        Log(L"D3D9 device changed; renderer resources reset.");
    }

    if (!EnsureShader(device)
        || !EnsureSourceTexture(device, sourceDesc)
        || !EnsureOutputSwapChain(device, hwnd, sourceDesc, outW, outH, sourcePP)) {
        SafeRelease(sourceBackBuffer);
        return false;
    }

    IDirect3DSurface9* sourceTextureSurface = nullptr;
    hr = g_sourceTexture->GetSurfaceLevel(0, &sourceTextureSurface);
    if (SUCCEEDED(hr) && sourceTextureSurface) {
        RECT srcRect{ 0, 0, static_cast<LONG>(sourceDesc.Width), static_cast<LONG>(sourceDesc.Height) };
        hr = device->StretchRect(sourceBackBuffer, &srcRect, sourceTextureSurface, nullptr, D3DTEXF_NONE);
    }

    SafeRelease(sourceTextureSurface);
    SafeRelease(sourceBackBuffer);

    if (FAILED(hr)) {
        const DWORD now = GetTickCount();
        if (now - g_lastCreateErrorLog > 5000) {
            Log(L"GPU backbuffer copy via StretchRect failed: 0x%08X", static_cast<unsigned>(hr));
            g_lastCreateErrorLog = now;
        }
        return false;
    }

    return true;
}

struct QuadVertex
{
    float x, y, z, rhw;
    float u, v;
};

static bool DrawUpscaledFrame(IDirect3DDevice9* device)
{
    if (!device || !g_scaleSwapChain || !g_sourceTexture || !g_lanczosShader)
        return false;

    IDirect3DSurface9* outputSurface = nullptr;
    IDirect3DSurface9* oldRenderTarget = nullptr;
    IDirect3DSurface9* oldDepthStencil = nullptr;
    IDirect3DStateBlock9* stateBlock = nullptr;
    D3DVIEWPORT9 oldViewport{};

    HRESULT hr = g_scaleSwapChain->GetBackBuffer(0, D3DBACKBUFFER_TYPE_MONO, &outputSurface);
    if (FAILED(hr) || !outputSurface)
        return false;

    device->GetRenderTarget(0, &oldRenderTarget);
    device->GetDepthStencilSurface(&oldDepthStencil); // D3DERR_NOTFOUND is acceptable.
    const bool haveViewport = SUCCEEDED(device->GetViewport(&oldViewport));

    hr = device->CreateStateBlock(D3DSBT_ALL, &stateBlock);
    if (FAILED(hr) || !stateBlock) {
        SafeRelease(outputSurface);
        SafeRelease(oldRenderTarget);
        SafeRelease(oldDepthStencil);
        return false;
    }
    stateBlock->Capture();

    D3DVIEWPORT9 outputViewport{};
    outputViewport.X = 0;
    outputViewport.Y = 0;
    outputViewport.Width = g_outputWidth;
    outputViewport.Height = g_outputHeight;
    outputViewport.MinZ = 0.0f;
    outputViewport.MaxZ = 1.0f;

    bool rendered = false;
    hr = device->SetRenderTarget(0, outputSurface);
    if (SUCCEEDED(hr)) hr = device->SetDepthStencilSurface(nullptr);
    if (SUCCEEDED(hr)) hr = device->SetViewport(&outputViewport);

    if (SUCCEEDED(hr)) {
        hr = device->BeginScene();
        if (SUCCEEDED(hr)) {
            device->SetRenderState(D3DRS_ZENABLE, FALSE);
            device->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
            device->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
            device->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
            device->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
            device->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
            device->SetRenderState(D3DRS_LIGHTING, FALSE);
            device->SetRenderState(D3DRS_FOGENABLE, FALSE);
            device->SetRenderState(D3DRS_COLORWRITEENABLE,
                D3DCOLORWRITEENABLE_RED | D3DCOLORWRITEENABLE_GREEN |
                D3DCOLORWRITEENABLE_BLUE | D3DCOLORWRITEENABLE_ALPHA);

            device->SetTexture(0, g_sourceTexture);
            device->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_POINT);
            device->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
            device->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
            device->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
            device->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
            device->SetPixelShader(g_lanczosShader);
            device->SetVertexShader(nullptr);
            device->SetFVF(D3DFVF_XYZRHW | D3DFVF_TEX1);

            const float constants[4] = {
                static_cast<float>(g_sourceWidth),
                static_cast<float>(g_sourceHeight),
                1.0f / static_cast<float>(g_sourceWidth),
                1.0f / static_cast<float>(g_sourceHeight)
            };
            device->SetPixelShaderConstantF(0, constants, 1);
            const float antiRinging[4] = { g_antiRingingStrength, 0.0f, 0.0f, 0.0f };
            device->SetPixelShaderConstantF(1, antiRinging, 1);

            const float right = static_cast<float>(g_outputWidth) - 0.5f;
            const float bottom = static_cast<float>(g_outputHeight) - 0.5f;
            const QuadVertex quad[4] = {
                { -0.5f, -0.5f, 0.0f, 1.0f, 0.0f, 0.0f },
                { right, -0.5f, 0.0f, 1.0f, 1.0f, 0.0f },
                { -0.5f, bottom, 0.0f, 1.0f, 0.0f, 1.0f },
                { right, bottom, 0.0f, 1.0f, 1.0f, 1.0f }
            };

            hr = device->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, sizeof(QuadVertex));
            device->EndScene();
            rendered = SUCCEEDED(hr);
        }
    }

    // Restore the host game's device state. Render/depth targets and viewport are
    // restored explicitly because applications may change them around Present.
    stateBlock->Apply();
    if (oldRenderTarget)
        device->SetRenderTarget(0, oldRenderTarget);
    if (oldDepthStencil)
        device->SetDepthStencilSurface(oldDepthStencil);
    else
        device->SetDepthStencilSurface(nullptr);
    if (haveViewport)
        device->SetViewport(&oldViewport);

    SafeRelease(stateBlock);
    SafeRelease(oldRenderTarget);
    SafeRelease(oldDepthStencil);
    SafeRelease(outputSurface);

    if (!rendered)
        return false;

    // Present the filtered chain after the game's original chain so it becomes
    // the visible image in the same game client window.
    const HRESULT presentHr = g_scaleSwapChain->Present(nullptr, nullptr,
        g_outputWindow, nullptr, 0);
    return SUCCEEDED(presentHr);
}

static void HandleDeviceLostOrDisabled(IDirect3DDevice9* device)
{
    if (g_ownerDevice == device && (InterlockedCompareExchange(&g_enabled, 0, 0) == 0))
        ReleaseScaleResources(true);
}

// -----------------------------------------------------------------------------
// D3D9 hooks
// -----------------------------------------------------------------------------
static HRESULT STDMETHODCALLTYPE HookCreateDevice(IDirect3D9* self, UINT adapter,
    D3DDEVTYPE type, HWND focusWindow, DWORD behaviorFlags,
    D3DPRESENT_PARAMETERS* pp, IDirect3DDevice9** outDevice)
{
    if (!g_originalCreateDevice)
        return D3DERR_NOTAVAILABLE;

    const HRESULT hr = g_originalCreateDevice(self, adapter, type, focusWindow,
        behaviorFlags, pp, outDevice);
    if (SUCCEEDED(hr) && outDevice && *outDevice) {
        PatchDevice(*outDevice);
        Log(L"IDirect3D9::CreateDevice intercepted; device vtable patched.");
    }
    return hr;
}

static HRESULT STDMETHODCALLTYPE HookCreateDeviceEx(IDirect3D9Ex* self, UINT adapter,
    D3DDEVTYPE type, HWND focusWindow, DWORD behaviorFlags,
    D3DPRESENT_PARAMETERS* pp, D3DDISPLAYMODEEX* fullscreenMode,
    IDirect3DDevice9Ex** outDevice)
{
    if (!g_originalCreateDeviceEx)
        return D3DERR_NOTAVAILABLE;

    const HRESULT hr = g_originalCreateDeviceEx(self, adapter, type, focusWindow,
        behaviorFlags, pp, fullscreenMode, outDevice);
    if (SUCCEEDED(hr) && outDevice && *outDevice) {
        PatchDevice(*outDevice);
        Log(L"IDirect3D9Ex::CreateDeviceEx intercepted; device vtable patched.");
    }
    return hr;
}

static HRESULT STDMETHODCALLTYPE HookCreateAdditionalSwapChain(IDirect3DDevice9* self,
    D3DPRESENT_PARAMETERS* pp, IDirect3DSwapChain9** outChain)
{
    if (!g_originalCreateAdditionalSwapChain)
        return D3DERR_NOTAVAILABLE;
    const HRESULT hr = g_originalCreateAdditionalSwapChain(self, pp, outChain);
    if (SUCCEEDED(hr) && outChain && *outChain)
        PatchSwapChain(*outChain);
    return hr;
}

static HRESULT STDMETHODCALLTYPE HookGetSwapChain(IDirect3DDevice9* self, UINT index,
    IDirect3DSwapChain9** outChain)
{
    if (!g_originalGetSwapChain)
        return D3DERR_NOTAVAILABLE;
    const HRESULT hr = g_originalGetSwapChain(self, index, outChain);
    if (SUCCEEDED(hr) && outChain && *outChain)
        PatchSwapChain(*outChain);
    return hr;
}

static HRESULT STDMETHODCALLTYPE HookReset(IDirect3DDevice9* self,
    D3DPRESENT_PARAMETERS* pp)
{
    if (g_ownerDevice == self) {
        Log(L"Device Reset detected; releasing default-pool scaler resources.");
        ReleaseScaleResources(true);
    }
    if (!g_originalReset)
        return D3DERR_NOTAVAILABLE;
    return g_originalReset(self, pp);
}

static HRESULT STDMETHODCALLTYPE HookDevicePresent(IDirect3DDevice9* self,
    const RECT* sourceRect, const RECT* destRect, HWND overrideWindow,
    const RGNDATA* dirtyRegion)
{
    if (!g_originalDevicePresent)
        return D3DERR_NOTAVAILABLE;

    if (g_presentDepth > 0) {
        return g_originalDevicePresent(self, sourceRect, destRect, overrideWindow, dirtyRegion);
    }

    ++g_presentDepth;
    PollConfig();

    bool captured = false;
    if (InterlockedCompareExchange(&g_enabled, 0, 0) == 1) {
        IDirect3DSwapChain9* primaryChain = nullptr;
        if (SUCCEEDED(self->GetSwapChain(0, &primaryChain)) && primaryChain) {
            PatchSwapChain(primaryChain);
            captured = CaptureSourceFrame(self, primaryChain);
            SafeRelease(primaryChain);
        }
    } else {
        HandleDeviceLostOrDisabled(self);
    }

    const HRESULT hr = g_originalDevicePresent(self, sourceRect, destRect, overrideWindow, dirtyRegion);
    if (SUCCEEDED(hr) && captured)
        DrawUpscaledFrame(self);

    --g_presentDepth;
    return hr;
}

static HRESULT STDMETHODCALLTYPE HookChainPresent(IDirect3DSwapChain9* self,
    const RECT* sourceRect, const RECT* destRect, HWND overrideWindow,
    const RGNDATA* dirtyRegion, DWORD flags)
{
    if (!g_originalChainPresent)
        return D3DERR_NOTAVAILABLE;

    if (g_presentDepth > 0) {
        return g_originalChainPresent(self, sourceRect, destRect, overrideWindow, dirtyRegion, flags);
    }

    ++g_presentDepth;
    PollConfig();

    IDirect3DDevice9* device = nullptr;
    bool captured = false;
    if (SUCCEEDED(self->GetDevice(&device)) && device) {
        PatchDevice(device);
        if (InterlockedCompareExchange(&g_enabled, 0, 0) == 1)
            captured = CaptureSourceFrame(device, self);
        else
            HandleDeviceLostOrDisabled(device);
    }

    const HRESULT hr = g_originalChainPresent(self, sourceRect, destRect, overrideWindow, dirtyRegion, flags);
    if (SUCCEEDED(hr) && captured && device)
        DrawUpscaledFrame(device);

    SafeRelease(device);
    --g_presentDepth;
    return hr;
}

// -----------------------------------------------------------------------------
// Exports: proxy the real system d3d9.dll and patch returned interfaces.
// -----------------------------------------------------------------------------
extern "C" IDirect3D9* WINAPI Direct3DCreate9(UINT sdkVersion)
{
    using Fn = IDirect3D9* (WINAPI*)(UINT);
    Fn real = reinterpret_cast<Fn>(RealProc("Direct3DCreate9"));
    if (!real)
        return nullptr;

    IDirect3D9* d3d = real(sdkVersion);
    if (d3d) {
        PatchD3D9(d3d);
        Log(L"Direct3DCreate9 proxy initialized.");
    }
    return d3d;
}

extern "C" HRESULT WINAPI Direct3DCreate9Ex(UINT sdkVersion,
    IDirect3D9Ex** outD3D)
{
    using Fn = HRESULT (WINAPI*)(UINT, IDirect3D9Ex**);
    Fn real = reinterpret_cast<Fn>(RealProc("Direct3DCreate9Ex"));
    if (!real)
        return D3DERR_NOTAVAILABLE;

    const HRESULT hr = real(sdkVersion, outD3D);
    if (SUCCEEDED(hr) && outD3D && *outD3D) {
        PatchD3D9Ex(*outD3D);
        Log(L"Direct3DCreate9Ex proxy initialized.");
    }
    return hr;
}

extern "C" int WINAPI D3DPERF_BeginEvent(D3DCOLOR color, LPCWSTR name)
{
    using Fn = int (WINAPI*)(D3DCOLOR, LPCWSTR);
    Fn fn = reinterpret_cast<Fn>(RealProc("D3DPERF_BeginEvent"));
    return fn ? fn(color, name) : 0;
}
extern "C" int WINAPI D3DPERF_EndEvent()
{
    using Fn = int (WINAPI*)();
    Fn fn = reinterpret_cast<Fn>(RealProc("D3DPERF_EndEvent"));
    return fn ? fn() : 0;
}
extern "C" void WINAPI D3DPERF_SetMarker(D3DCOLOR color, LPCWSTR name)
{
    using Fn = void (WINAPI*)(D3DCOLOR, LPCWSTR);
    Fn fn = reinterpret_cast<Fn>(RealProc("D3DPERF_SetMarker"));
    if (fn) fn(color, name);
}
extern "C" void WINAPI D3DPERF_SetRegion(D3DCOLOR color, LPCWSTR name)
{
    using Fn = void (WINAPI*)(D3DCOLOR, LPCWSTR);
    Fn fn = reinterpret_cast<Fn>(RealProc("D3DPERF_SetRegion"));
    if (fn) fn(color, name);
}
extern "C" BOOL WINAPI D3DPERF_QueryRepeatFrame()
{
    using Fn = BOOL (WINAPI*)();
    Fn fn = reinterpret_cast<Fn>(RealProc("D3DPERF_QueryRepeatFrame"));
    return fn ? fn() : FALSE;
}
extern "C" void WINAPI D3DPERF_SetOptions(DWORD options)
{
    using Fn = void (WINAPI*)(DWORD);
    Fn fn = reinterpret_cast<Fn>(RealProc("D3DPERF_SetOptions"));
    if (fn) fn(options);
}
extern "C" DWORD WINAPI D3DPERF_GetStatus()
{
    using Fn = DWORD (WINAPI*)();
    Fn fn = reinterpret_cast<Fn>(RealProc("D3DPERF_GetStatus"));
    return fn ? fn() : 0;
}

// -----------------------------------------------------------------------------
// Less-common D3D9 exports.
//
// Use explicit WINAPI wrappers instead of macro-generated inline-assembly
// forwarding stubs. MSVC treats a macro-expanded __asm block as one logical
// line; every instruction would need its own __asm statement. These wrappers
// are simpler, preserve the actual x86 stdcall stack sizes, and are easier to
// debug. The signatures below match the public/runtime ABI used by D3D9.
// -----------------------------------------------------------------------------
struct D3DFE_PROCESSVERTICES;

extern "C" int WINAPI DebugSetLevel(void)
{
    using Fn = int (WINAPI*)(void);
    Fn fn = reinterpret_cast<Fn>(RealProc("DebugSetLevel"));
    return fn ? fn() : 0;
}

extern "C" void WINAPI DebugSetMute(void)
{
    using Fn = void (WINAPI*)(void);
    Fn fn = reinterpret_cast<Fn>(RealProc("DebugSetMute"));
    if (fn) fn();
}

extern "C" int WINAPI Direct3D9EnableMaximizedWindowedModeShim(UINT enable)
{
    using Fn = int (WINAPI*)(UINT);
    Fn fn = reinterpret_cast<Fn>(RealProc("Direct3D9EnableMaximizedWindowedModeShim"));
    return fn ? fn(enable) : 0;
}

extern "C" void* WINAPI Direct3DShaderValidatorCreate9(void)
{
    using Fn = void* (WINAPI*)(void);
    Fn fn = reinterpret_cast<Fn>(RealProc("Direct3DShaderValidatorCreate9"));
    return fn ? fn() : nullptr;
}

extern "C" void WINAPI PSGPError(D3DFE_PROCESSVERTICES* vertices, UINT errorId, UINT flags)
{
    using Fn = void (WINAPI*)(D3DFE_PROCESSVERTICES*, UINT, UINT);
    Fn fn = reinterpret_cast<Fn>(RealProc("PSGPError"));
    if (fn) fn(vertices, errorId, flags);
}

extern "C" void WINAPI PSGPSampleTexture(
    D3DFE_PROCESSVERTICES* vertices,
    UINT sampler,
    float (*texcoords)[4],
    UINT flags,
    float (*sampled)[4])
{
    using Fn = void (WINAPI*)(D3DFE_PROCESSVERTICES*, UINT, float (*)[4], UINT, float (*)[4]);
    Fn fn = reinterpret_cast<Fn>(RealProc("PSGPSampleTexture"));
    if (fn) fn(vertices, sampler, texcoords, flags, sampled);
}

extern "C" IDirect3D9* WINAPI Direct3DCreate9On12(
    UINT sdkVersion, void* overrideList, UINT overrideCount)
{
    using Fn = IDirect3D9* (WINAPI*)(UINT, void*, UINT);
    Fn fn = reinterpret_cast<Fn>(RealProc("Direct3DCreate9On12"));
    return fn ? fn(sdkVersion, overrideList, overrideCount) : nullptr;
}

extern "C" HRESULT WINAPI Direct3DCreate9On12Ex(
    UINT sdkVersion, void* overrideList, UINT overrideCount, IDirect3D9Ex** outD3D)
{
    using Fn = HRESULT (WINAPI*)(UINT, void*, UINT, IDirect3D9Ex**);
    Fn fn = reinterpret_cast<Fn>(RealProc("Direct3DCreate9On12Ex"));
    if (!fn) {
        if (outD3D) *outD3D = nullptr;
        return D3DERR_NOTAVAILABLE;
    }
    return fn(sdkVersion, overrideList, overrideCount, outD3D);
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH) {
        g_module = instance;
        DisableThreadLibraryCalls(instance);
    }
    else if (reason == DLL_PROCESS_DETACH) {
        // Do not call COM Release or FreeLibrary under the loader lock. The process
        // is terminating; Windows will reclaim these process-local resources.
    }
    return TRUE;
}
