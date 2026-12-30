// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// Does a draw's list of 16-bit indices hold 0xFFFF? (tests/index_scan_test.cpp)
//
// Every indexed draw asks it: 0xFFFF starts a new strip in a 16-bit list
// (Metal can't turn that off), so a list that holds it as an ordinary index is
// converted to 32 bits. A race draws 360 to 500 thousand indices a picture
// from lists that never do (measured in a sprint, standing and driving), and
// std::find looks at them one at a time where the C++ library is GCC's.
// (Apple's library already compares many at once.) Here 32 or 64 at a time
// with the processor's vector unit, on every platform: 3% less work for the
// command thread on the Steam Machine. (The search held 11% of its samples;
// most of that is the wait for the list itself, which it is the first to
// touch.)
#pragma once

#include <cstddef>
#include <cstdint>
#if defined(__aarch64__) || defined(_M_ARM64)
#include <arm_neon.h>
#elif defined(__AVX2__)
#include <immintrin.h>
#elif defined(__x86_64__) || defined(_M_X64)
#include <emmintrin.h>
#endif

namespace gpu::indexscan
{
    // One at a time: the rule.
    inline bool HasU16Ref(const uint16_t* p, uint32_t n, uint16_t v)
    {
        for (uint32_t i = 0; i < n; i++)
            if (p[i] == v)
                return true;
        return false;
    }

    // Whether any of the n values equals v. Reads nothing beyond them: what is
    // left at the end is covered by one more step that ends with the last
    // value (it looks at some of them twice).
    inline bool HasU16(const uint16_t* p, uint32_t n, uint16_t v)
    {
        if (n < 8)
            return HasU16Ref(p, n, v);
        size_t i = 0;
#if defined(__aarch64__) || defined(_M_ARM64)
        const uint16x8_t key = vdupq_n_u16(v);
        const auto at = [&](size_t k) { return vceqq_u16(vld1q_u16(p + k), key); };
        for (; i + 32 <= n; i += 32)
            if (vmaxvq_u16(vorrq_u16(vorrq_u16(at(i), at(i + 8)), vorrq_u16(at(i + 16), at(i + 24)))))
                return true;
        for (; i + 8 <= n; i += 8)
            if (vmaxvq_u16(at(i)))
                return true;
        return i < n && vmaxvq_u16(at(n - 8)) != 0;
#elif defined(__AVX2__)
        if (n >= 16)
        {
            const __m256i key = _mm256_set1_epi16(int16_t(v));
            const auto at = [&](size_t k) { return _mm256_cmpeq_epi16(_mm256_loadu_si256(reinterpret_cast<const __m256i*>(p + k)), key); };
            const auto any = [](__m256i x) { return !_mm256_testz_si256(x, x); };
            for (; i + 64 <= n; i += 64)
                if (any(_mm256_or_si256(_mm256_or_si256(at(i), at(i + 16)), _mm256_or_si256(at(i + 32), at(i + 48)))))
                    return true;
            for (; i + 16 <= n; i += 16)
                if (any(at(i)))
                    return true;
            return i < n && any(at(n - 16));
        }
        const __m128i key = _mm_set1_epi16(int16_t(v));
        const auto at = [&](size_t k) { return _mm_cmpeq_epi16(_mm_loadu_si128(reinterpret_cast<const __m128i*>(p + k)), key); };
        return _mm_movemask_epi8(_mm_or_si128(at(0), at(n - 8))) != 0;
#elif defined(__x86_64__) || defined(_M_X64)
        const __m128i key = _mm_set1_epi16(int16_t(v));
        const auto at = [&](size_t k) { return _mm_cmpeq_epi16(_mm_loadu_si128(reinterpret_cast<const __m128i*>(p + k)), key); };
        for (; i + 8 <= n; i += 8)
            if (_mm_movemask_epi8(at(i)))
                return true;
        return i < n && _mm_movemask_epi8(at(n - 8)) != 0;
#else
        return HasU16Ref(p, n, v);
#endif
    }
}
