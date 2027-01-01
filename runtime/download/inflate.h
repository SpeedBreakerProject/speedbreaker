// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// Raw deflate (RFC 1951) read back: the Windows download is a zip, and no
// zlib is linked (report/zip.h writes deflate for the same reason). Checked
// against Python's zlib: tests/inflate_test.py.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>

namespace download
{
    // Unpacks `packed` (the whole stream) and hands the bytes to `write` in
    // pieces (false from it stops: a full disk). True when the stream ends
    // where `packed` does and gave exactly `size` bytes. Never reads past
    // `packed`, never writes more than `size`, whatever the bytes are.
    bool Inflate(std::string_view packed, uint64_t size, const std::function<bool(const char*, size_t)>& write, std::string& error);
}
