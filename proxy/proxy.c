/* ===========================================================================
 *  SchwaPriv driverless renderer proxy - hardened, multi-variant.
 *
 *  A copy of a DLL the game imports is placed next to the game exe. None of
 *  these are KnownDLLs, so the copy is loaded before the system one. The proxy
 *  forwards the exports the game needs to the real system DLL and, once the
 *  renderer is up, loads the menu module that sits next to it.
 *
 *  No kernel driver, no mapper, no ioctl injector, nothing in %TEMP%. Runs with
 *  VBS/HVCI + Secure Boot on, where a manually mapped unsigned kernel driver is
 *  blocked. This is the long-lived fallback path.
 *
 *  Hardening:
 *    - variant is chosen by the loader from the imports the game actually has,
 *      so no stray DLL is dropped that the game would never load;
 *    - the payload module name never appears as plaintext in this binary;
 *    - the real DLL is loaded from the full System32 path only (no search-order
 *      hijack of our own file, no recursion);
 *    - the payload is loaded after the graphics device exists, with retries;
 *    - after load the payload is unlinked from the PEB loader lists so common
 *      user-mode module enumerations (Toolhelp / EnumProcessModules) miss it.
 *
 *  Build (in proxy\build_proxy.bat):
 *    cl /DPROXY_KIND=1  -> d3d11.dll
 *    cl /DPROXY_KIND=2  -> dxgi.dll
 *    cl /DPROXY_KIND=3  -> xinput1_4.dll
 * =========================================================================== */

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <intrin.h>

#ifndef PROXY_KIND
#define PROXY_KIND 1
#endif

/* ------------------------------------------------------------------ variant */
#if PROXY_KIND == 1
  #define REAL_DLL        L"d3d11.dll"
  #define WAIT_FOR_DEVICE 1
#elif PROXY_KIND == 2
  #define REAL_DLL        L"dxgi.dll"
  #define WAIT_FOR_DEVICE 1
#elif PROXY_KIND == 3
  #define REAL_DLL        L"xinput1_4.dll"
  #define WAIT_FOR_DEVICE 0
#else
  #error unknown PROXY_KIND
#endif

/* --------------------------------------------- payload name (obfuscated) --- */
/* "RobRunInternal.dll" XOR 0x5A. The plaintext name is never stored, so a
   strings dump of this DLL does not reveal what it loads. */
static const unsigned char kPayloadEnc[] = {
    0x08, 0x35, 0x38, 0x08, 0x2F, 0x34, 0x13, 0x34,
    0x2E, 0x3F, 0x28, 0x34, 0x3B, 0x36, 0x74, 0x3E,
    0x36, 0x36
};
#define PAYLOAD_KEY 0x5A

static HMODULE g_self    = NULL;
static HMODULE g_real    = NULL;
static HMODULE g_payload = NULL;
static volatile LONG g_started = 0;
static HANDLE g_readyEvt = NULL;

static void DecodePayload(wchar_t* out, int cap) {
    int i = 0;
    for (; i < (int)(sizeof(kPayloadEnc)) && i < cap - 1; ++i)
        out[i] = (wchar_t)(kPayloadEnc[i] ^ PAYLOAD_KEY);
    out[i] = 0;
}

/* ------------------------------------------------ real system DLL load ----- */
static HMODULE RealDll(void) {
    if (g_real) return g_real;

    wchar_t sys[MAX_PATH];
    UINT n = GetSystemDirectoryW(sys, MAX_PATH);
    if (n && n + 2 + (int)wcslen(REAL_DLL) < MAX_PATH) {
        lstrcatW(sys, L"\\");
        lstrcatW(sys, REAL_DLL);
        /* Full System32 path only: cannot resolve back to this proxy file. */
        g_real = LoadLibraryExW(sys, NULL,
                     LOAD_LIBRARY_SEARCH_SYSTEM32 | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
    }
    if (!g_real) {
        /* Last resort: bare name restricted to System32. */
        g_real = LoadLibraryExW(REAL_DLL, NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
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

/* -------------------------------------- unlink a module from the PEB lists -- */
/* Defeats user-mode module enumeration (Toolhelp32 / EnumProcessModules), which
   walk the PEB loader lists. Does not remove the module from the address space,
   so its code keeps running. */
typedef struct _SP_UNICODE_STRING {
    USHORT Length;
    USHORT MaximumLength;
    PWSTR  Buffer;
} SP_UNICODE_STRING;

typedef struct _SP_LDR_ENTRY {
    LIST_ENTRY InLoadOrderLinks;
    LIST_ENTRY InMemoryOrderLinks;
    LIST_ENTRY InInitializationOrderLinks;
    PVOID DllBase;
    PVOID EntryPoint;
    ULONG SizeOfImage;
    SP_UNICODE_STRING FullDllName;
    SP_UNICODE_STRING BaseDllName;
} SP_LDR_ENTRY;

typedef struct _SP_PEB_LDR {
    ULONG Length;
    BOOLEAN Initialized;
    PVOID SsHandle;
    LIST_ENTRY InLoadOrderModuleList;
    LIST_ENTRY InMemoryOrderModuleList;
    LIST_ENTRY InInitializationOrderModuleList;
} SP_PEB_LDR;

static void UnlinkOne(LIST_ENTRY* e) {
    if (!e || !e->Flink || e->Flink == e) return;
    e->Flink->Blink = e->Blink;
    e->Blink->Flink = e->Flink;
    e->Flink = e->Blink = NULL;
}

static void HideModuleFromLdr(HMODULE mod) {
    if (!mod) return;
#if defined(_M_X64)
    BYTE* peb = (BYTE*)__readgsqword(0x60);
#else
    BYTE* peb = (BYTE*)__readfsdword(0x30);
#endif
    if (!peb) return;
    SP_PEB_LDR* ldr = *(SP_PEB_LDR**)(peb + 0x18);
    if (!ldr) return;

    LIST_ENTRY* head = &ldr->InMemoryOrderModuleList;
    for (LIST_ENTRY* p = head->Flink; p && p != head; p = p->Flink) {
        SP_LDR_ENTRY* e = CONTAINING_RECORD(p, SP_LDR_ENTRY, InMemoryOrderLinks);
        if ((HMODULE)e->DllBase == mod) {
            UnlinkOne(&e->InLoadOrderLinks);
            UnlinkOne(&e->InMemoryOrderLinks);
            UnlinkOne(&e->InInitializationOrderLinks);
            break;
        }
    }
}

/* --------------------------------------------------- payload load thread --- */
static DWORD WINAPI LoadPayloadThread(LPVOID unused) {
    (void)unused;

#if WAIT_FOR_DEVICE
    /* Wait until the game actually creates its renderer object; 30 s ceiling
       covers a slow first launch, then load anyway. */
    if (g_readyEvt) WaitForSingleObject(g_readyEvt, 30000);
#else
    Sleep(5000);
#endif
    Sleep(600);

    wchar_t dir[MAX_PATH];
    SelfDir(dir, MAX_PATH);
    if (!dir[0]) return 0;

    wchar_t name[64];
    DecodePayload(name, 64);

    wchar_t target[MAX_PATH];
    lstrcpynW(target, dir, MAX_PATH);
    lstrcatW(target, L"\\");
    lstrcatW(target, name);

    for (int i = 0; i < 5 && !g_payload; ++i) {
        if (GetFileAttributesW(target) == INVALID_FILE_ATTRIBUTES) {
            Sleep(1500);          /* antivirus may hold the file briefly */
            continue;
        }
        g_payload = LoadLibraryW(target);
        if (g_payload) {
            Sleep(200);
            HideModuleFromLdr(g_payload);
            break;
        }
        Sleep(2000);              /* retry: AV / partial write / transient lock */
    }
    return 0;
}

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID reserved) {
    (void)reserved;
    if (reason == DLL_PROCESS_ATTACH) {
        g_self = inst;
        DisableThreadLibraryCalls(inst);
        g_readyEvt = CreateEventW(NULL, TRUE, FALSE, NULL);
        if (InterlockedExchange(&g_started, 1) == 0) {
            HANDLE h = CreateThread(NULL, 0, LoadPayloadThread, NULL, 0, NULL);
            if (h) CloseHandle(h);
        }
    }
    return TRUE;
}

/* ============================================================ exports ======= */

#define GET_REAL(name)                                                    \
    static void* fn = NULL;                                              \
    if (!fn) { HMODULE r = RealDll(); if (r) fn = (void*)GetProcAddress(r, name); } \
    if (!fn) return 0;

#define GET_REAL_VOID(name)                                               \
    static void* fn = NULL;                                              \
    if (!fn) { HMODULE r = RealDll(); if (r) fn = (void*)GetProcAddress(r, name); } \
    if (!fn) return;

#if PROXY_KIND == 1
/* ---------------- d3d11.dll (UnityPlayer imports exactly these two) ------- */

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
    GET_REAL("D3D11CreateDevice");
    if (g_readyEvt) SetEvent(g_readyEvt);
    return ((PFN_CreateDevice)fn)(pAdapter, DriverType, Software, Flags,
                                  pFeatureLevels, FeatureLevels, SDKVersion,
                                  ppDevice, pFeatureLevel, ppImmediateContext);
}

__declspec(dllexport) HRESULT WINAPI D3D11On12CreateDevice(
    void* pDevice, UINT Flags, const void* pFeatureLevels, UINT FeatureLevels,
    void* const* ppCommandQueues, UINT NumQueues, UINT NodeMask,
    void** ppDevice, void** ppImmediateContext, void* pChosenFeatureLevel) {
    GET_REAL("D3D11On12CreateDevice");
    if (g_readyEvt) SetEvent(g_readyEvt);
    return ((PFN_On12)fn)(pDevice, Flags, pFeatureLevels, FeatureLevels,
                          ppCommandQueues, NumQueues, NodeMask,
                          ppDevice, ppImmediateContext, pChosenFeatureLevel);
}

#elif PROXY_KIND == 2
/* ------------------------------ dxgi.dll ---------------------------------- */

typedef HRESULT (WINAPI *PFN_Factory)(const void* riid, void** ppFactory);
typedef HRESULT (WINAPI *PFN_Factory2)(UINT Flags, const void* riid, void** ppFactory);
typedef HRESULT (WINAPI *PFN_GetDebug1)(UINT Flags, const void* riid, void** ppDebug);
typedef HRESULT (WINAPI *PFN_Void)(void);

__declspec(dllexport) HRESULT WINAPI CreateDXGIFactory(const void* riid, void** ppFactory) {
    GET_REAL("CreateDXGIFactory");
    if (g_readyEvt) SetEvent(g_readyEvt);
    return ((PFN_Factory)fn)(riid, ppFactory);
}
__declspec(dllexport) HRESULT WINAPI CreateDXGIFactory1(const void* riid, void** ppFactory) {
    GET_REAL("CreateDXGIFactory1");
    if (g_readyEvt) SetEvent(g_readyEvt);
    return ((PFN_Factory)fn)(riid, ppFactory);
}
__declspec(dllexport) HRESULT WINAPI CreateDXGIFactory2(UINT Flags, const void* riid, void** ppFactory) {
    GET_REAL("CreateDXGIFactory2");
    if (g_readyEvt) SetEvent(g_readyEvt);
    return ((PFN_Factory2)fn)(Flags, riid, ppFactory);
}
__declspec(dllexport) HRESULT WINAPI DXGIDeclareAdapterRemovalSupport(void) {
    GET_REAL("DXGIDeclareAdapterRemovalSupport");
    return ((PFN_Void)fn)();
}
__declspec(dllexport) HRESULT WINAPI DXGIGetDebugInterface1(UINT Flags, const void* riid, void** ppDebug) {
    GET_REAL("DXGIGetDebugInterface1");
    return ((PFN_GetDebug1)fn)(Flags, riid, ppDebug);
}

#elif PROXY_KIND == 3
/* ------------------------------ xinput1_4.dll ----------------------------- */

typedef DWORD (WINAPI *PFN_GetState)(DWORD, void*);
typedef DWORD (WINAPI *PFN_SetState)(DWORD, void*);
typedef DWORD (WINAPI *PFN_GetCaps)(DWORD, DWORD, void*);
typedef void  (WINAPI *PFN_Enable)(BOOL);
typedef DWORD (WINAPI *PFN_GetBattery)(DWORD, BYTE, void*);
typedef DWORD (WINAPI *PFN_GetKeystroke)(DWORD, DWORD, void*);
typedef DWORD (WINAPI *PFN_GetAudioIds)(DWORD, LPWSTR, UINT*, LPWSTR, UINT*);

__declspec(dllexport) DWORD WINAPI XInputGetState(DWORD i, void* s) {
    GET_REAL("XInputGetState");   return ((PFN_GetState)fn)(i, s);
}
__declspec(dllexport) DWORD WINAPI XInputSetState(DWORD i, void* v) {
    GET_REAL("XInputSetState");   return ((PFN_SetState)fn)(i, v);
}
__declspec(dllexport) DWORD WINAPI XInputGetCapabilities(DWORD i, DWORD f, void* c) {
    GET_REAL("XInputGetCapabilities"); return ((PFN_GetCaps)fn)(i, f, c);
}
__declspec(dllexport) void WINAPI XInputEnable(BOOL e) {
    GET_REAL_VOID("XInputEnable");     ((PFN_Enable)fn)(e);
}
__declspec(dllexport) DWORD WINAPI XInputGetBatteryInformation(DWORD i, BYTE t, void* b) {
    GET_REAL("XInputGetBatteryInformation"); return ((PFN_GetBattery)fn)(i, t, b);
}
__declspec(dllexport) DWORD WINAPI XInputGetKeystroke(DWORD i, DWORD r, void* k) {
    GET_REAL("XInputGetKeystroke"); return ((PFN_GetKeystroke)fn)(i, r, k);
}
__declspec(dllexport) DWORD WINAPI XInputGetAudioDeviceIds(DWORD i, LPWSTR rd, UINT* rc, LPWSTR cd, UINT* cc) {
    GET_REAL("XInputGetAudioDeviceIds"); return ((PFN_GetAudioIds)fn)(i, rd, rc, cd, cc);
}
#endif
