// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// The game's attrib keys, as constexpr: an attribute's key is Bob Jenkins'
// lookup2 of its name with 0xABCDEF00 (the game's sub_8214AC28), and an input
// in a controller record is an Attrib::StringKey: lookup8 of the name with
// 0xABCDEF0011223344 (64 bits, stored high word first), then the lookup2 key,
// then the name. Header only; tests/controller_layout_test.cpp checks them
// against the keys feelbadinc read from the game (PR #109).
#pragma once
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace game::controller::hash
{
    namespace detail
    {
        constexpr void Mix32(uint32_t& a, uint32_t& b, uint32_t& c)
        {
            a -= b; a -= c; a ^= c >> 13;
            b -= c; b -= a; b ^= a << 8;
            c -= a; c -= b; c ^= b >> 13;
            a -= b; a -= c; a ^= c >> 12;
            b -= c; b -= a; b ^= a << 16;
            c -= a; c -= b; c ^= b >> 5;
            a -= b; a -= c; a ^= c >> 3;
            b -= c; b -= a; b ^= a << 10;
            c -= a; c -= b; c ^= b >> 15;
        }

        constexpr void Mix64(uint64_t& a, uint64_t& b, uint64_t& c)
        {
            a -= b; a -= c; a ^= c >> 43;
            b -= c; b -= a; b ^= a << 9;
            c -= a; c -= b; c ^= b >> 8;
            a -= b; a -= c; a ^= c >> 38;
            b -= c; b -= a; b ^= a << 23;
            c -= a; c -= b; c ^= b >> 5;
            a -= b; a -= c; a ^= c >> 35;
            b -= c; b -= a; b ^= a << 49;
            c -= a; c -= b; c ^= b >> 11;
            a -= b; a -= c; a ^= c >> 12;
            b -= c; b -= a; b ^= a << 18;
            c -= a; c -= b; c ^= b >> 22;
        }

        constexpr uint32_t Byte(std::string_view s, size_t i) { return uint8_t(s[i]); }
    }

    // lookup2 (Jenkins 1996), little-endian words, as sub_8214AC28 reads them.
    constexpr uint32_t Key32(std::string_view s, uint32_t init = 0xABCDEF00)
    {
        using detail::Byte;
        uint32_t a = 0x9E3779B9, b = 0x9E3779B9, c = init;
        size_t i = 0, left = s.size();
        for (; left >= 12; i += 12, left -= 12)
        {
            a += Byte(s, i) + (Byte(s, i + 1) << 8) + (Byte(s, i + 2) << 16) + (Byte(s, i + 3) << 24);
            b += Byte(s, i + 4) + (Byte(s, i + 5) << 8) + (Byte(s, i + 6) << 16) + (Byte(s, i + 7) << 24);
            c += Byte(s, i + 8) + (Byte(s, i + 9) << 8) + (Byte(s, i + 10) << 16) + (Byte(s, i + 11) << 24);
            detail::Mix32(a, b, c);
        }
        c += uint32_t(s.size());
        for (size_t j = left; j-- > 0;)
        {
            const uint32_t v = Byte(s, i + j);
            if (j >= 8)
                c += v << (8 * (j - 8 + 1));
            else if (j >= 4)
                b += v << (8 * (j - 4));
            else
                a += v << (8 * j);
        }
        detail::Mix32(a, b, c);
        return c;
    }

    // lookup8 (Jenkins 1997), 64 bits.
    constexpr uint64_t Key64(std::string_view s, uint64_t level = 0xABCDEF0011223344ull)
    {
        using detail::Byte;
        uint64_t a = level, b = level, c = 0x9E3779B97F4A7C13ull;
        size_t i = 0, left = s.size();
        auto word = [&](size_t at) {
            uint64_t w = 0;
            for (size_t k = 0; k < 8; k++)
                w |= uint64_t(Byte(s, at + k)) << (8 * k);
            return w;
        };
        for (; left >= 24; i += 24, left -= 24)
        {
            a += word(i);
            b += word(i + 8);
            c += word(i + 16);
            detail::Mix64(a, b, c);
        }
        c += uint64_t(s.size());
        for (size_t j = left; j-- > 0;)
        {
            const uint64_t v = Byte(s, i + j);
            if (j >= 16)
                c += v << (8 * (j - 16 + 1));
            else if (j >= 8)
                b += v << (8 * (j - 8));
            else
                a += v << (8 * j);
        }
        detail::Mix64(a, b, c);
        return c;
    }
}
