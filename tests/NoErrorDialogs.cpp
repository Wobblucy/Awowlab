// Linked into every test program. A failed assert, abort() or crash in a
// Debug build normally opens a Windows dialog and waits for someone to close
// it, which stalls an unattended run. This sends the message to stderr and
// lets the process exit with a failing code instead.

#ifdef _WIN32

#include <crtdbg.h>
#include <cstdlib>
#include <stdlib.h>
#include <windows.h>

namespace {

struct ErrorsToStderr {
    ErrorsToStderr() {
        // No "program has stopped working" or missing-drive boxes
        SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);

        // assert() writes its message to stderr rather than a message box
        _set_error_mode(_OUT_TO_STDERR);

        // abort() skips its own dialog and the Windows error report
        _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);

        // _ASSERTE, _RPT and CRT errors in the Debug runtime
        _CrtSetReportMode(_CRT_ASSERT, _CRTDBG_MODE_FILE | _CRTDBG_MODE_DEBUG);
        _CrtSetReportFile(_CRT_ASSERT, _CRTDBG_FILE_STDERR);
        _CrtSetReportMode(_CRT_ERROR, _CRTDBG_MODE_FILE | _CRTDBG_MODE_DEBUG);
        _CrtSetReportFile(_CRT_ERROR, _CRTDBG_FILE_STDERR);
        _CrtSetReportMode(_CRT_WARN, _CRTDBG_MODE_FILE | _CRTDBG_MODE_DEBUG);
        _CrtSetReportFile(_CRT_WARN, _CRTDBG_FILE_STDERR);
    }
};

const ErrorsToStderr testErrorsToStderr;

}  // namespace

#endif
