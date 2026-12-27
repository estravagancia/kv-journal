#!/usr/bin/env python3
"""Independent STRSESS v1/v2 header check: no kv_journal linkage.
Usage: strsess_header_check.py <file>  (exit 0 = header valid)"""
import struct, sys

P1, P2, P3, P4, P5 = (0x9E3779B185EBCA87, 0xC2B2AE3D27D4EB4F, 0x165667B19E3779F9,
                      0x85EBCA77C2B2AE63, 0x27D4EB2F165667C5)
MASK = (1 << 64) - 1

def rotl(x, r): return ((x << r) | (x >> (64 - r))) & MASK
def round1(acc, w): return (rotl((acc + w * P2) & MASK, 31) * P1) & MASK

def session_hash64(data, seed=0):
    lanes = [(seed + P1 + P2) & MASK, (seed + P2) & MASK, seed & MASK, (seed - P1) & MASK]
    pending, total = b"", len(data)
    def block(p):
        for i in range(4):
            w = struct.unpack_from("<Q", p, 8 * i)[0]
            lanes[i] = round1(lanes[i], w)
    i = 0
    while i + 32 <= len(data):
        block(data[i:i + 32]); i += 32
    pending = data[i:]
    h = (rotl(lanes[0], 1) + rotl(lanes[1], 7) + rotl(lanes[2], 12) + rotl(lanes[3], 18)) & MASK
    for l in lanes:
        h ^= round1(0, l); h = (h * P1 + P4) & MASK
    h = (h + total) & MASK
    j = 0
    while j + 8 <= len(pending):
        h ^= round1(0, struct.unpack_from("<Q", pending, j)[0]); h = (rotl(h, 27) * P1 + P4) & MASK; j += 8
    for b in pending[j:]:
        h ^= (b * P5) & MASK; h = (rotl(h, 11) * P1 + P4) & MASK
    h ^= h >> 33; h = (h * P2) & MASK; h ^= h >> 29; h = (h * P3) & MASK; h ^= h >> 32
    return h

def main():
    with open(sys.argv[1], "rb") as f:
        data = f.read(64)
    if len(data) < 64 or data[:8] != b"STRSESS\x01":
        print("bad magic"); return 1
    version, hsize = struct.unpack_from("<II", data, 8)
    if version not in (1, 2) or hsize != 64:
        print("bad version/header_size"); return 1
    if struct.unpack_from("<Q", data, 56)[0] != session_hash64(data[:56], 0):
        print("header checksum mismatch"); return 1
    import os
    payload = struct.unpack_from("<Q", data, 32)[0]
    if os.path.getsize(sys.argv[1]) < 64 + payload + 16:
        print("file shorter than header+payload+trailer"); return 1
    print(f"STRSESS v{version} OK (model={struct.unpack_from('<Q', data, 16)[0]}, "
          f"config={struct.unpack_from('<Q', data, 24)[0]}, payload={payload})")
    return 0

if __name__ == "__main__":
    sys.exit(main())
