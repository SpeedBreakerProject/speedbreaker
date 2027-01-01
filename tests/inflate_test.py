#!/usr/bin/env python3
"""Cases for inflate_test.cpp from Python's zlib: inflate_test.py <inflate_test> <scratch file>

Streams of every level and strategy, and damaged ones, each with what zlib
itself says about it: whole (the stream ends exactly at its last byte) and of
the size asked for, or not. The same cases every time (a fixed seed)."""
import hashlib
import random
import struct
import subprocess
import sys
import zlib

R = random.Random(20270101)


def verdict(packed, size):
    d = zlib.decompressobj(-15)
    try:
        out = d.decompress(packed, size + 1)
    except zlib.error:
        return None
    return out if d.eof and not d.unused_data and not d.unconsumed_tail and len(out) == size else None


def texts():
    words = [bytes(R.randrange(97, 123) for _ in range(R.randrange(2, 9))) for _ in range(300)]
    yield b''
    yield b'a'
    yield b'a' * 70000
    yield bytes(range(256)) * 300
    yield R.randbytes(66000)
    yield b' '.join(R.choice(words) for _ in range(30000))
    far = R.randbytes(32768)  # matches from as far back as they can come
    yield far + far[:5000]
    yield b'ab' * 5 + R.randbytes(300) + bytes(40000)
    for _ in range(12):
        yield b' '.join(R.choice(words) for _ in range(R.randrange(1, 200)))


def pack(text, level, strategy):
    c = zlib.compressobj(level, zlib.DEFLATED, -15, R.choice([1, 8, 9]), strategy)
    half = len(text) // 2
    out = c.compress(text[:half])
    if R.random() < 0.3:
        out += c.flush(R.choice([zlib.Z_SYNC_FLUSH, zlib.Z_FULL_FLUSH]))
    return out + c.compress(text[half:]) + c.flush()


cases = []
for text in texts():
    for level in range(10):
        for strategy in (zlib.Z_DEFAULT_STRATEGY, zlib.Z_HUFFMAN_ONLY, zlib.Z_RLE, zlib.Z_FIXED):
            packed = pack(text, level, strategy)
            cases.append((packed, len(text)))
            if len(text) < 3000:
                cases += [(packed[:-1], len(text)), (packed + b'\0', len(text)), (packed, len(text) + 1), (packed, max(0, len(text) - 1))]
                for _ in range(40):
                    bad = bytearray(packed)
                    for _ in range(R.randrange(1, 3)):
                        bad[R.randrange(len(bad))] ^= 1 << R.randrange(8)
                    out = zlib.decompressobj(-15)
                    try:
                        size = len(out.decompress(bytes(bad), 1 << 20))  # often another text: then it must be that one
                    except zlib.error:
                        size = len(text)
                    cases.append((bytes(bad), size))
for _ in range(4000):
    noise = R.randbytes(R.randrange(0, 60))
    cases.append((noise, R.randrange(0, 300)))

with open(sys.argv[2], 'wb') as f:
    for packed, size in cases:
        out = verdict(packed, size)
        f.write(struct.pack('<IQB', len(packed), size, out is not None) + hashlib.sha256(out or b'').digest() + packed)
sys.exit(subprocess.run([sys.argv[1], sys.argv[2]]).returncode)
