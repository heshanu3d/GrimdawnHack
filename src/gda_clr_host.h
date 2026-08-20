/* gda_clr_host.h — minimal .NET Framework 4 CLR hosting for gda's managed
 * UI flavors. Loads the v4 CLR through the documented metahost path
 * (CLRCreateInstance -> ICLRMetaHost::GetRuntime -> ICLRRuntimeInfo::
 * GetInterface -> ICLRRuntimeHost) and runs
 *   gda.ui.Entry::Launch(arg)
 * in the default app domain. Returns S_OK (0) on success or an HRESULT /
 * negative internal code describing the failing step. */
#ifndef GDA_CLR_HOST_H
#define GDA_CLR_HOST_H

#include <windows.h>

#ifdef __cplusplus
extern "C" {
#endif

/* internal failure codes (CLR steps return their HRESULT unchanged) */
#define GDA_CLR_E_NO_MSCOREE   0x20000001
#define GDA_CLR_E_NO_CREATEFN  0x20000002

HRESULT gda_clr_run(const wchar_t *assembly_path, const wchar_t *arg,
                    DWORD *launch_return);

#ifdef __cplusplus
}
#endif

#endif
