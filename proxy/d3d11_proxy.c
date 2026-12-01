/* d3d11.dll proxy - driverless, HVCI / Secure Boot / TPM immune injection.
 *
 * UnityPlayer.dll imports exactly two functions from d3d11.dll:
 *     D3D11CreateDevice, D3D11On12CreateDevice
 * d3d11.dll is NOT a KnownDLL, so a copy placed in the game folder is loaded
 * before the system one. This module forwards those two exports to the real
 * %SystemRoot%\System32\d3d11.dll and, in the background, loads the menu
 * module that sits next to it.
 *
 * No kernel driver, no mapper, no ioctl injector, no executable page
 * allocation, nothing in %TEMP%. Works with VBS/HVCI on, which blocks
 * manually mapped unsigned kernel code.
 */

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#define PAYLOAD_NAME L"RobRunInternal.dll"

static HMODULE g_self  = NULL;
static HMODULE g_real  = NULL;
static HMODULE g_payload = NULL;
static volatile LONG g_started = 0;
static HANDLE g_firstCall = NULL;

static HMODULE RealD3D11(void) {
    if (!g_real) {
        wchar_t sys[MAX_PATH];
        UINT n = GetSystemDirectoryW(sys, MAX_PATH);
        if (n && n + 12 < MAX_PATH) {
            lstrcatW(sys, L"\\d3d11.dll");
            g_real = LoadLibraryW(sys);
        }
    }
    return g_real;
}

/* Directory this proxy was loaded from (the game folder). */
static void SelfDir(wchar_t* out, DWORD cch) {
    out[0] = 0;
    wchar_t path[MAX_PATH];
    DWORD n = GetModuleFileNameW(g_self, path, MAX_PATH);
    if (!n || n >= MAX_PATH) return;
    wchar_t* slash = path + n;
    while (slash > path && *slash != L'\\' && *slash != L'/') --slash;
    if (slash == path) return;
    *slash = 0;
    lstrcpynW(out, path, (int)cch);
}

/* Loaded once the renderer is being created: Unity has its window and graphics
 * device by then, which is the point the menu module expects to attach at. */
static DWORD WINAPI LoadPayloadThread(LPVOID unused) {
    (void)unused;

    if (g_firstCall) {
        /* Wait for the game to actually create its D3D11 device. 30 s ceiling
         * covers a slow first launch; if it never calls we load anyway. */
        WaitForSingleObject(g_firstCall, 30000);
        Sleep(800);
    } else {
        Sleep(4000);
    }

    wchar_t dir[MAX_PATH];
    SelfDir(dir, MAX_PATH);
    if (!dir[0]) return 0;

    wchar_t target[MAX_PATH];
    lstrcpynW(target, dir, MAX_PATH);
    lstrcatW(target, L"\\");
    lstrcatW(target, PAYLOAD_NAME);

    if (GetFileAttributesW(target) == INVALID_FILE_ATTRIBUTES) return 0;

    g_payload = LoadLibraryW(target);
    if (!g_payload) {
        /* Retry: antivirus can hold the file for a moment after launch. */
        Sleep(4000);
        g_payload = LoadLibraryW(target);
    }
    return 0;
}

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID reserved) {
    (void)reserved;
    if (reason == DLL_PROCESS_ATTACH) {
        g_self = inst;
        DisableThreadLibraryCalls(inst);
        g_firstCall = CreateEventW(NULL, TRUE, FALSE, NULL);
        if (InterlockedExchange(&g_started, 1) == 0) {
            HANDLE h = CreateThread(NULL, 0, LoadPayloadThread, NULL, 0, NULL);
            if (h) CloseHandle(h);
        }
    }
    return TRUE;
}

/* ---- forwarded exports -------------------------------------------------- */

typedef HRESULT (WINAPI *PFN_CreateDevice)(
    void* pAdapter, int DriverType, HMODULE Software, UINT Flags,
    const void* pFeatureLevels, UINT FeatureLevels, UINT SDKVersion,
    void** ppDevice, void** pFeatureLevel, void** ppImmediateContext);

typedef HRESULT (WINAPI *PFN_On12)(
    void* pDevice, UINT Flags, const void* pFeatureLevels, UINT FeatureLevels,
    void* const* ppCommandQueues, UINT NumQueues, UINT NodeMask,
    void** ppDevice, void** ppImmediateContext, void* pChosenFeatureLevel);

__declspec(dllexport) HRESULT WINAPI D3D11CreateDevice(
    void* pAdapter, int DriverType, HMODULE Software, UINT Flags,
    const void* pFeatureLevels, UINT FeatureLevels, UINT SDKVersion,
    void** ppDevice, void** pFeatureLevel, void** ppImmediateContext) {
    PFN_CreateDevice fn = (PFN_CreateDevice)(void*)GetProcAddress(RealD3D11(), "D3D11CreateDevice");
    if (g_firstCall) SetEvent(g_firstCall);
    if (!fn) return (HRESULT)0x887A0001L; /* DXGI_ERROR_INVALID_CALL-ish */
    return fn(pAdapter, DriverType, Software, Flags, pFeatureLevels,
              FeatureLevels, SDKVersion, ppDevice, pFeatureLevel, ppImmediateContext);
}

__declspec(dllexport) HRESULT WINAPI D3D11On12CreateDevice(
    void* pDevice, UINT Flags, const void* pFeatureLevels, UINT FeatureLevels,
    void* const* ppCommandQueues, UINT NumQueues, UINT NodeMask,
    void** ppDevice, void** ppImmediateContext, void* pChosenFeatureLevel) {
    PFN_On12 fn = (PFN_On12)(void*)GetProcAddress(RealD3D11(), "D3D11On12CreateDevice");
    if (g_firstCall) SetEvent(g_firstCall);
    if (!fn) return (HRESULT)0x887A0001L;
    return fn(pDevice, Flags, pFeatureLevels, FeatureLevels, ppCommandQueues,
              NumQueues, NodeMask, ppDevice, ppImmediateContext, pChosenFeatureLevel);
}
