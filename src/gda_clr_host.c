/* gda_clr_host.c — host the .NET Framework 4 CLR (metahost API, loaded
 * dynamically from mscoree.dll so no import library is needed).
 *
 * The deprecated CorBindToRuntimeEx() path failed to load the v4 CLR on the
 * test machine (it only reliably loads CLR 2.0), so this uses the documented
 * CLRCreateInstance() chain instead. COM vtables are declared locally
 * because llvm-mingw ships no metahost.h. */
#include <windows.h>
#include "gda_clr_host.h"

/* {9280188D-0E8E-4867-B30C-7FA83884E8DE} */
static const CLSID kCLSID_CLRMetaHost =
    { 0x9280188d, 0x0e8e, 0x4867, { 0xb3, 0x0c, 0x7f, 0xa8, 0x38, 0x84, 0xe8, 0xde } };
/* {D332DB9E-B9B3-4125-8207-A14884F53216} (dotnet/runtime metahost.idl) */
static const IID kIID_ICLRMetaHost =
    { 0xd332db9e, 0xb9b3, 0x4125, { 0x82, 0x07, 0xa1, 0x48, 0x84, 0xf5, 0x32, 0x16 } };
/* {BD39D1D2-BA2F-486A-89B0-B4B0CB466891} */
static const IID kIID_ICLRRuntimeInfo =
    { 0xbd39d1d2, 0xba2f, 0x486a, { 0x89, 0xb0, 0xb4, 0xb0, 0xcb, 0x46, 0x68, 0x91 } };
/* {90F1A06E-7712-4762-86B5-7A5EBA6BDB02} */
static const CLSID kCLSID_CLRRuntimeHost =
    { 0x90f1a06e, 0x7712, 0x4762, { 0x86, 0xb5, 0x7a, 0x5e, 0xba, 0x6b, 0xdb, 0x02 } };
/* {90F1A06C-7712-4762-86B5-7A5EBA6BDB02} */
static const IID kIID_ICLRRuntimeHost =
    { 0x90f1a06c, 0x7712, 0x4762, { 0x86, 0xb5, 0x7a, 0x5e, 0xba, 0x6b, 0xdb, 0x02 } };

typedef struct ICLRMetaHostVt {
    HRESULT (__stdcall *QueryInterface)(void *, const void *, void **);
    ULONG   (__stdcall *AddRef)(void *);
    ULONG   (__stdcall *Release)(void *);
    HRESULT (__stdcall *GetRuntime)(void *, const wchar_t *, const void *, void **);
    void *GetVersionFromFile_;
    void *EnumerateInstalledRuntimes_;
    void *EnumerateLoadedRuntimes_;
    void *RequestRuntimeLoadedNotification_;
    void *QueryLegacyV2RuntimeBindingPolicy_;
    void *ExitProcess_;
} ICLRMetaHostVt;

typedef struct { const ICLRMetaHostVt *vt; } ICLRMetaHostCpp;

typedef struct ICLRRuntimeInfoVt {
    HRESULT (__stdcall *QueryInterface)(void *, const void *, void **);
    ULONG   (__stdcall *AddRef)(void *);
    ULONG   (__stdcall *Release)(void *);
    void *GetVersion_;
    void *GetRuntimeDirectory_;
    void *IsLoaded_;
    void *LoadErrorString_;
    void *LoadLibrary_;
    void *GetProcAddress_;
    HRESULT (__stdcall *GetInterface)(void *, const void *, const void *, void **);
} ICLRRuntimeInfoVt;

typedef struct { const ICLRRuntimeInfoVt *vt; } ICLRRuntimeInfoCpp;

typedef struct ICLRRuntimeHostVt {
    HRESULT (__stdcall *QueryInterface)(void *, const void *, void **);
    ULONG   (__stdcall *AddRef)(void *);
    ULONG   (__stdcall *Release)(void *);
    HRESULT (__stdcall *Start)(void *);
    void *Stop_;                 /* method order per mscoree.idl: Stop, */
    void *SetHostControl_;       /* SetHostControl, GetCLRControl, */
    void *GetCLRControl_;        /* UnloadAppDomain, ExecuteInAppDomain, */
    void *UnloadAppDomain_;      /* GetCurrentAppDomainId, ExecuteApplication, */
    void *ExecuteInAppDomain_;   /* then ExecuteInDefaultAppDomain */
    void *GetCurrentAppDomainId_;
    void *ExecuteApplication_;
    HRESULT (__stdcall *ExecuteInDefaultAppDomain)(void *, const wchar_t *,
        const wchar_t *, const wchar_t *, const wchar_t *, DWORD *);
} ICLRRuntimeHostVt;

typedef struct { const ICLRRuntimeHostVt *vt; } ICLRRuntimeHostCpp;

typedef HRESULT (__stdcall *CLRCreateInstanceFn)(const void *, const void *, void **);

HRESULT gda_clr_run(const wchar_t *assembly_path, const wchar_t *arg,
                    DWORD *launch_return) {
    HMODULE mscoree;
    CLRCreateInstanceFn create;
    ICLRMetaHostCpp *metahost = NULL;
    ICLRRuntimeInfoCpp *info = NULL;
    ICLRRuntimeHostCpp *host = NULL;
    HRESULT hr;

    if (launch_return) *launch_return = 0;

    mscoree = LoadLibraryW(L"mscoree.dll");
    if (!mscoree) return GDA_CLR_E_NO_MSCOREE;
    create = (CLRCreateInstanceFn)GetProcAddress(mscoree, "CLRCreateInstance");
    if (!create) return GDA_CLR_E_NO_CREATEFN;

    hr = create(&kCLSID_CLRMetaHost, &kIID_ICLRMetaHost, (void **)&metahost);
    if (FAILED(hr) || !metahost) return hr;

    hr = metahost->vt->GetRuntime(metahost, L"v4.0.30319", &kIID_ICLRRuntimeInfo,
                                  (void **)&info);
    if (FAILED(hr) || !info) { metahost->vt->Release(metahost); return hr; }

    hr = info->vt->GetInterface(info, &kCLSID_CLRRuntimeHost, &kIID_ICLRRuntimeHost,
                                (void **)&host);
    if (FAILED(hr) || !host) {
        info->vt->Release(info);
        metahost->vt->Release(metahost);
        return hr;
    }

    hr = host->vt->Start(host);   /* S_FALSE = already running: fine */
    if (SUCCEEDED(hr))
        hr = host->vt->ExecuteInDefaultAppDomain(host, assembly_path,
            L"gda.ui.Entry", L"Launch", arg, launch_return);

    host->vt->Release(host);
    info->vt->Release(info);
    metahost->vt->Release(metahost);
    return hr;
}
