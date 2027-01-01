#pragma once
// Whether the memory access that raised a SIGSEGV or SIGBUS was a write, from
// the signal's context. One place for it: the runtime's handler (main.cpp) and
// write_watch_test's use the same, so a system can't be right in one and
// missing in the other. Not for Windows, whose exception record says it.
#ifndef _WIN32

#include <cstdint>
#include <cstring>
#ifdef __APPLE__
#include <sys/ucontext.h>
#else
#include <ucontext.h>
#endif

namespace fault
{
    // Async-signal-safe. A system not listed: a write, which unprotects.
    inline bool WasWrite(const void* context)
    {
        const auto* uc = static_cast<const ucontext_t*>(context);
#if defined(__APPLE__) && defined(__aarch64__)
        // ESR_EL1 data abort, ISS bit 6: WnR.
        return (uc->uc_mcontext->__es.__esr >> 6) & 1;
#elif defined(__APPLE__) && defined(__x86_64__)
        // Page-fault error code, bit 1: the access was a write.
        return (uc->uc_mcontext->__es.__err & 2) != 0;
#elif defined(__linux__) && defined(__x86_64__)
        return (uc->uc_mcontext.gregs[REG_ERR] & 2) != 0;
#elif defined(__linux__) && defined(__aarch64__)
        // ESR_EL1's WnR bit, which the kernel passes in an esr_context record
        // among those after the registers (asm/sigcontext.h; declared here, as
        // that header clashes with glibc's). No record: a write.
        struct Record { uint32_t magic, size; };
        constexpr uint32_t kEsrMagic = 0x45535201;
        const uint8_t* p = uc->uc_mcontext.__reserved;
        const uint8_t* end = p + sizeof(uc->uc_mcontext.__reserved);
        while (p + sizeof(Record) + sizeof(uint64_t) <= end)
        {
            Record head;
            memcpy(&head, p, sizeof(head));
            if (head.magic == 0 || head.size < sizeof(Record))
                break;
            if (head.magic == kEsrMagic)
            {
                uint64_t esr;
                memcpy(&esr, p + sizeof(Record), sizeof(esr));
                return (esr >> 6) & 1;
            }
            p += head.size;
        }
        return true;
#else
        (void)uc;
        return true;
#endif
    }
}

#endif
