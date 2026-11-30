// Dołączany do każdego pliku wykonywalnego testów (cmake/EsTargets.cmake): asercje CRT/STL w Debug i błędy
// krytyczne kończą test błędem na stderr, a nie modalnym oknem „Debug Assertion Failed" na pulpicie.
#ifdef _WIN32
#include <crtdbg.h>
#include <windows.h>

#include <cstdlib>
#include <initializer_list>

namespace {

struct NoDialogs {
    NoDialogs() {
        SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
        _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
#ifdef _DEBUG
        for (const int type : {_CRT_WARN, _CRT_ERROR, _CRT_ASSERT}) {
            _CrtSetReportMode(type, _CRTDBG_MODE_FILE | _CRTDBG_MODE_DEBUG);
            _CrtSetReportFile(type, _CRTDBG_FILE_STDERR);
        }
#endif
    }
};

const NoDialogs kNoDialogs;

}  // namespace
#endif
