// The two entry points where the module can refuse a server. The AMXX SDK's own versions, renamed by the build, do the
// rest and cannot report a failure.
// First, because the AMXX SDK breaks standard headers that come after it.
#include "rehlds/rehlds.h"

#include "feature_hooks.h"

C_DLLEXPORT int CseSdkMetaAttach(PLUG_LOADTIME now, META_FUNCTIONS* functions, meta_globals_t* globals,
                                 gamedll_funcs_t* gameFunctions);
C_DLLEXPORT int CseSdkAmxxAttach(PFN_REQ_FNPTR requestFunction);

namespace {

// AMXX names the last function a module asked for when it reports the failure.
constexpr char kMissingRequirement[] = "ReHLDS";

} // namespace

// AMXX attaches the module to Metamod first. After a failure here it would not call AMXX_Attach, which reports the
// reason, so without ReHLDS this only leaves out the hooks.
C_DLLEXPORT int Meta_Attach(PLUG_LOADTIME now, META_FUNCTIONS* functions, meta_globals_t* globals,
                            gamedll_funcs_t* gameFunctions) {
    if (RehldsConnect() != RehldsResult::Ok) {
        *functions = {};
        return TRUE;
    }
    return CseSdkMetaAttach(now, functions, globals, gameFunctions);
}

C_DLLEXPORT int AMXX_Attach(PFN_REQ_FNPTR requestFunction) {
    const int result = CseSdkAmxxAttach(requestFunction);
    if (result != AMXX_OK) {
        return result;
    }

    const RehldsResult rehlds = RehldsConnect();
    if (rehlds != RehldsResult::Ok) {
        MF_Log(rehlds == RehldsResult::Missing
                   ? "csextended requires ReHLDS and is not running. This server uses another engine. "
                     "Get ReHLDS from https://github.com/rehlds/ReHLDS"
                   : "csextended requires ReHLDS with add-on interface version 3 and is not running. "
                     "This server has another version.");
        requestFunction(kMissingRequirement);
        return AMXX_FUNC_NOT_PRESENT;
    }

    CseAttach();
    return AMXX_OK;
}
