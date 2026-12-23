// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
#pragma once
// backtrace(): execinfo's, except on Android below API 33, where bionic has
// none (execinfo.h arrived in API 33) and the NDK's unwinder walks the stack
// instead (_Unwind_Backtrace; it steps through a signal frame on arm64, as
// the crash reporter needs).
#if defined(__ANDROID__) && __ANDROID_API__ < 33
#include <cstdint>
#include <unwind.h>

namespace report::compat
{
    struct BacktraceState { void** frames; int count; int max; };

    inline _Unwind_Reason_Code BacktraceStep(_Unwind_Context* context, void* arg)
    {
        auto* s = static_cast<BacktraceState*>(arg);
        uintptr_t pc = _Unwind_GetIP(context);
        if (pc != 0)
        {
            if (s->count == s->max)
                return _URC_END_OF_STACK;
            s->frames[s->count++] = reinterpret_cast<void*>(pc);
        }
        return _URC_NO_REASON;
    }
}

static inline int backtrace(void** frames, int max)
{
    report::compat::BacktraceState s{ frames, 0, max };
    _Unwind_Backtrace(report::compat::BacktraceStep, &s);
    return s.count;
}
#else
#include <execinfo.h>
#endif
