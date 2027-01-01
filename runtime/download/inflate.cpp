// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
#include "inflate.h"

#include <algorithm>
#include <array>
#include <vector>

namespace download
{
    namespace
    {
        constexpr size_t kWindow = 32768;     // as far back as a match can reach
        constexpr size_t kPiece = 256 << 10;  // what `write` gets at a time
        constexpr int kMaxBits = 15;

        // A canonical Huffman code: how many codes of each length, and the
        // symbols in code order.
        struct Huffman
        {
            std::array<uint16_t, kMaxBits + 1> count{};
            std::array<uint16_t, 288> symbol{};
            // Codes up to kFast bits at once: length << 12 | symbol (0: longer, or none).
            static constexpr int kFast = 10;
            std::array<uint16_t, 1 << kFast> fast{};

            // False: more codes than fit (never valid). `left` gets the
            // unused code space: 0 for a complete code.
            bool Build(const uint8_t* lengths, size_t n, int& left)
            {
                count.fill(0);
                fast.fill(0);
                for (size_t i = 0; i < n; i++)
                    count[lengths[i]]++;
                count[0] = 0;
                left = 1;
                for (int bits = 1; bits <= kMaxBits; bits++)
                {
                    left = (left << 1) - count[bits];
                    if (left < 0)
                        return false;
                }
                std::array<uint16_t, kMaxBits + 2> offset{};
                for (int bits = 1; bits <= kMaxBits; bits++)
                    offset[bits + 1] = uint16_t(offset[bits] + count[bits]);
                for (size_t i = 0; i < n; i++)
                    if (lengths[i])
                        symbol[offset[lengths[i]]++] = uint16_t(i);
                // The short codes, bit-reversed as the stream has them.
                uint32_t code = 0;
                size_t index = 0;
                for (int bits = 1; bits <= kFast; bits++)
                {
                    for (int k = 0; k < count[bits]; k++, code++, index++)
                    {
                        uint32_t reversed = 0;
                        for (int b = 0; b < bits; b++)
                            reversed |= (code >> b & 1) << (bits - 1 - b);
                        for (uint32_t at = reversed; at < fast.size(); at += 1u << bits)
                            fast[at] = uint16_t(bits << 12 | symbol[index]);
                    }
                    code <<= 1;
                }
                return true;
            }
        };

        constexpr std::array<uint16_t, 29> kLengthBase = { 3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258 };
        constexpr std::array<uint8_t, 29> kLengthBits = { 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0 };
        constexpr std::array<uint16_t, 30> kDistanceBase = { 1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577 };
        constexpr std::array<uint8_t, 30> kDistanceBits = { 0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13 };

        struct Stream
        {
            std::string_view in;
            uint64_t size;
            const std::function<bool(const char*, size_t)>& write;
            std::string& error;

            size_t at = 0;
            uint64_t hold = 0;  // the next bits, lowest first
            int bits = 0;
            std::vector<char> out;  // the window, then what isn't written yet
            size_t written = 0;     // of `out`
            uint64_t total = 0;     // bytes unpacked
            Huffman literals, distances;

            bool Fail(const char* what)
            {
                if (error.empty())
                    error = what;
                return false;
            }

            void Fill()
            {
                while (bits <= 56 && at < in.size())
                {
                    hold |= uint64_t(uint8_t(in[at++])) << bits;
                    bits += 8;
                }
            }

            bool Take(int n, uint32_t& value)
            {
                if (bits < n)
                    Fill();
                if (bits < n)
                    return Fail("the data is cut short");
                value = uint32_t(hold & ((uint64_t(1) << n) - 1));
                hold >>= n;
                bits -= n;
                return true;
            }

            bool Symbol(const Huffman& h, uint32_t& symbol)
            {
                if (bits < kMaxBits)
                    Fill();
                if (const uint16_t f = h.fast[hold & (h.fast.size() - 1)]; f && f >> 12 <= bits)
                {
                    symbol = f & 0xFFF;
                    hold >>= f >> 12;
                    bits -= f >> 12;
                    return true;
                }
                uint32_t code = 0, first = 0, index = 0;
                for (int n = 1; n <= kMaxBits; n++)
                {
                    if (n > bits)
                        return Fail("the data is cut short");
                    code |= uint32_t(hold >> (n - 1) & 1);
                    const uint32_t count = h.count[n];
                    if (code < first + count)
                    {
                        symbol = h.symbol[index + code - first];
                        hold >>= n;
                        bits -= n;
                        return true;
                    }
                    index += count;
                    first = (first + count) << 1;
                    code <<= 1;
                }
                return Fail("a code that isn't one");
            }

            bool Flush(bool all)
            {
                if (out.size() > written && !write(out.data() + written, out.size() - written))
                    return Fail("couldn't write");
                written = out.size();
                if (!all && out.size() > kWindow)
                {
                    out.erase(out.begin(), out.end() - kWindow);
                    written = out.size();
                }
                return true;
            }

            bool Room(size_t n)
            {
                if (n > size - total)
                    return Fail("more data than the archive says");
                total += n;
                return out.size() - written < kPiece || Flush(false);
            }

            bool Stored()
            {
                hold >>= bits & 7;
                bits -= bits & 7;
                uint32_t length, inverse;
                if (!Take(16, length) || !Take(16, inverse))
                    return false;
                if ((length ^ inverse) != 0xFFFF)
                    return Fail("a stored block with a wrong length");
                // Whole bytes still held come first.
                at -= size_t(bits / 8);
                hold = 0;
                bits = 0;
                if (in.size() - at < length)
                    return Fail("the data is cut short");
                if (!Room(length))
                    return false;
                out.insert(out.end(), in.begin() + ptrdiff_t(at), in.begin() + ptrdiff_t(at + length));
                at += length;
                return true;
            }

            bool Codes()
            {
                while (true)
                {
                    uint32_t symbol;
                    if (!Symbol(literals, symbol))
                        return false;
                    if (symbol < 256)
                    {
                        if (!Room(1))
                            return false;
                        out.push_back(char(symbol));
                        continue;
                    }
                    if (symbol == 256)
                        return true;
                    symbol -= 257;
                    if (symbol >= kLengthBase.size())
                        return Fail("a length that isn't one");
                    uint32_t extra, code;
                    if (!Take(kLengthBits[symbol], extra))
                        return false;
                    const size_t length = kLengthBase[symbol] + extra;
                    if (!Symbol(distances, code))
                        return false;
                    if (code >= kDistanceBase.size())
                        return Fail("a distance that isn't one");
                    if (!Take(kDistanceBits[code], extra))
                        return false;
                    const size_t distance = kDistanceBase[code] + extra;
                    if (!Room(length))
                        return false;
                    if (distance > out.size())
                        return Fail("a match from before the start");
                    for (size_t i = 0; i < length; i++)  // (may overlap itself)
                        out.push_back(out[out.size() - distance]);
                }
            }

            bool Fixed()
            {
                std::array<uint8_t, 288> lengths;
                std::fill(lengths.begin(), lengths.begin() + 144, uint8_t(8));
                std::fill(lengths.begin() + 144, lengths.begin() + 256, uint8_t(9));
                std::fill(lengths.begin() + 256, lengths.begin() + 280, uint8_t(7));
                std::fill(lengths.begin() + 280, lengths.end(), uint8_t(8));
                int left;
                literals.Build(lengths.data(), lengths.size(), left);
                std::fill(lengths.begin(), lengths.begin() + 30, uint8_t(5));
                distances.Build(lengths.data(), 30, left);
                return Codes();
            }

            bool Dynamic()
            {
                static constexpr std::array<uint8_t, 19> kOrder = { 16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15 };
                uint32_t nLiterals, nDistances, nCodes;
                if (!Take(5, nLiterals) || !Take(5, nDistances) || !Take(4, nCodes))
                    return false;
                nLiterals += 257;
                nDistances += 1;
                nCodes += 4;
                if (nLiterals > 286 || nDistances > 30)
                    return Fail("too many codes");
                std::array<uint8_t, 320> lengths{};
                for (uint32_t i = 0; i < nCodes; i++)
                {
                    uint32_t n;
                    if (!Take(3, n))
                        return false;
                    lengths[kOrder[i]] = uint8_t(n);
                }
                int left;
                if (!literals.Build(lengths.data(), 19, left) || left)
                    return Fail("a code table that doesn't add up");
                lengths.fill(0);
                for (uint32_t i = 0; i < nLiterals + nDistances;)
                {
                    uint32_t symbol, repeat;
                    if (!Symbol(literals, symbol))
                        return false;
                    if (symbol < 16)
                    {
                        lengths[i++] = uint8_t(symbol);
                        continue;
                    }
                    uint8_t value = 0;
                    if (symbol == 16)
                    {
                        if (i == 0)
                            return Fail("a repeat of nothing");
                        value = lengths[i - 1];
                        if (!Take(2, repeat))
                            return false;
                        repeat += 3;
                    }
                    else if (symbol == 17)
                    {
                        if (!Take(3, repeat))
                            return false;
                        repeat += 3;
                    }
                    else
                    {
                        if (!Take(7, repeat))
                            return false;
                        repeat += 11;
                    }
                    if (i + repeat > nLiterals + nDistances)
                        return Fail("more code lengths than codes");
                    while (repeat--)
                        lengths[i++] = value;
                }
                if (!lengths[256])
                    return Fail("a block without an end");
                // An incomplete code is fine only as a single one (RFC 1951, 3.2.7).
                auto single = [](const Huffman& h) {
                    int n = 0;
                    for (uint16_t c : h.count)
                        n += c;
                    return n <= 1;
                };
                if (!literals.Build(lengths.data(), nLiterals, left) || (left && !single(literals)))
                    return Fail("a code table that doesn't add up");
                if (!distances.Build(lengths.data() + nLiterals, nDistances, left) || (left && !single(distances)))
                    return Fail("a code table that doesn't add up");
                return Codes();
            }

            bool Run()
            {
                out.reserve(kWindow + kPiece + (64 << 10));
                for (uint32_t last = 0; !last;)
                {
                    uint32_t type;
                    if (!Take(1, last) || !Take(2, type))
                        return false;
                    if (!(type == 0 ? Stored() : type == 1 ? Fixed() : type == 2 ? Dynamic() : Fail("a block type that isn't one")))
                        return false;
                }
                if (!Flush(true))
                    return false;
                if (total != size)
                    return Fail("less data than the archive says");
                // Nothing but the last byte's spare bits after the end.
                return (bits < 8 && at == in.size()) || Fail("data after the end");
            }
        };
    }

    bool Inflate(std::string_view packed, uint64_t size, const std::function<bool(const char*, size_t)>& write, std::string& error)
    {
        error.clear();
        return Stream{ .in = packed, .size = size, .write = write, .error = error }.Run();
    }
}
