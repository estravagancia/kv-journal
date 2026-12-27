// Shared fixture for the cross-version test (objective B / B2).  The SAME image
// must be produced by the v0.1.3 library and by the renamed B branch, so any
// difference in what they write to disk is a format change, not a fixture change.
#pragma once
#include "kv_journal/kv_journal.hpp"

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace xver {
using namespace kv_journal;

constexpr int64_t kBaseTokens = 16;   // whole store() -> a v1-style entry
constexpr int64_t kDeltaRows = 8;     // one append on top
constexpr const char* kNamespace = "kv-xver";
constexpr Identity kIdentity{0xABCD1234ULL, 0x1234ABCDULL};

inline void add_layer(Snapshot& s, int64_t cells, int64_t row_base, uint8_t tag) {
    KvLayer layer;
    layer.format = 4;
    layer.cells = cells;
    layer.heads = 1;
    layer.head_dim = 8;
    layer.page_size = 4;
    layer.pooled_rows = cells / 4;
    layer.idx_dim = 4;
    layer.row_base = row_base;
    layer.k.assign(static_cast<size_t>(cells) * 8192, tag);
    layer.v.assign(static_cast<size_t>(cells) * 8192, static_cast<uint8_t>(tag ^ 0x11));
    layer.pooled.assign(static_cast<size_t>(cells) * 4, static_cast<uint8_t>(tag ^ 0x30));
    s.kv.push_back(std::move(layer));
}

// Base image (16 rows) or delta (8 rows at row_base 16); body + one stage.
inline Snapshot image_for(int64_t tokens, int64_t from, uint8_t tag, size_t base_pad = 0) {
    Snapshot s;
    s.geometry.fill(3);
    s.layer_lo = 0;
    s.layer_hi = 2;
    s.live.ids.resize(static_cast<size_t>(tokens));
    for (int64_t i = 0; i < tokens; ++i) s.live.ids[static_cast<size_t>(i)] = static_cast<Token>(i + 1);
    add_layer(s, tokens - from, from, tag);
    Snapshot stage = s;
    if (base_pad) s.live.ple.assign(base_pad, 0x5A);
    s.stage_images.push_back(std::move(stage));
    return s;
}

inline uint64_t fnv(const std::string& path) {
    uint64_t h = 1469598103934665603ULL;
    std::FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return 0;
    std::vector<char> buf(1 << 16);
    size_t n;
    while ((n = std::fread(buf.data(), 1, buf.size(), f)) > 0)
        for (size_t i = 0; i < n; ++i) {
            h ^= static_cast<uint8_t>(buf[i]);
            h *= 1099511628211ULL;
        }
    std::fclose(f);
    return h;
}
} // namespace xver
