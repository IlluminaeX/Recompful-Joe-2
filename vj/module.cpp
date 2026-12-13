// The game module's entry: hands the runtime the generated tables. Built into recompful.dll with the recompiled code.
#include "funcs.h"
extern const PPCFuncEntry g_ppc_funcs[];
extern const size_t g_ppc_nfuncs;
extern const PPCHook g_ppc_hooks[];
extern const PPCSymbol g_ppc_symbols[];
extern const RsoModule g_rso_modules[];
extern const size_t g_rso_nmodules;

static const PPCModule g_module = {g_ppc_funcs, g_ppc_nfuncs, g_ppc_hooks, g_ppc_symbols,
                                   g_rso_modules, g_rso_nmodules, g_rso_base};
#ifdef _WIN32
#define VJ_EXPORT __declspec(dllexport)
#else
#define VJ_EXPORT __attribute__((visibility("default")))
#endif
extern "C" VJ_EXPORT const PPCModule* ppc_module() { return &g_module; }
