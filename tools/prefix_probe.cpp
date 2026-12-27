// Observation behind `docs/PREFIX-REUSE.md` §1 (27-12): what `best()` really does with
// stored boundaries.  It is NOT all-or-nothing over the whole prefix: a different
// conversation that shares a stored boundary reuses it, and a query no longer than the live
// prefix matches a stored checkpoint but not the live state.  The cases that come back 0
// are the ones where no boundary was stored at that length.
//
// Build and run:  cmake --build <build> --target kv_journal_prefix_probe
//                 ./<build>/kv_journal_prefix_probe
// The permanent assertions of the same behaviour are `src/kv_journal_prefix_test.cpp`.
#include "kv_journal/kv_journal.hpp"

#include <cstdio>
#include <filesystem>
#include <string>
#include <unistd.h>

namespace fs = std::filesystem;
using namespace kv_journal;

static void add_layer(Snapshot& s, int64_t cells, int64_t row_base, uint8_t tag) {
    KvLayer layer;
    layer.format = 4;
    layer.cells = cells; layer.heads = 1; layer.head_dim = 8; layer.page_size = 4;
    layer.pooled_rows = cells / 4; layer.idx_dim = 4; layer.row_base = row_base;
    layer.k.assign(static_cast<size_t>(cells) * 8192, tag);
    s.kv.push_back(std::move(layer));
}

int main() {
    const auto root = fs::temp_directory_path() / ("kvj-prefix-probe-" + std::to_string(getpid()));
    fs::remove_all(root);
    fs::create_directory(root);
    fs::permissions(root, fs::perms::owner_all);

    DiskCache cache;
    DiskCache::Options opt;
    opt.budget = 64ull << 20;
    opt.persistent = true;
    std::string error;
    if (!cache.open(root.string(), opt, error)) { std::printf("open failed: %s\n", error.c_str()); return 1; }

    const Identity id{0xABCD1234ULL, 0x1234ABCDULL};
    // Conversation A: 24 tokens, with checkpoints at 8 and 16 tokens (what an
    // engine writes as it grows).
    Snapshot a;
    a.geometry.fill(3); a.layer_lo = 0; a.layer_hi = 2;
    for (int64_t i = 0; i < 24; ++i) a.live.ids.push_back(static_cast<Token>(i + 1));
    for (int64_t n : {8, 16}) {
        Checkpoint cp;
        for (int64_t i = 0; i < n; ++i) cp.ids.push_back(static_cast<Token>(i + 1));
        a.checkpoints.push_back(std::move(cp));
    }
    add_layer(a, 24, 0, 1);
    if (!cache.store(a, id, 4u << 20, error)) { std::printf("store failed: %s\n", error.c_str()); return 1; }

    auto ask = [&](const char* label, std::vector<Token> q) {
        const auto m = cache.best(q, {}, true);
        std::printf("%-46s -> best(): serial=%llu tokens=%lld live=%d\n", label,
                    (unsigned long long)m.serial, (long long)m.tokens, (int)m.live);
    };
    ask("A itself (query 25 tokens, longer than stored)", {1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,99});
    ask("B shares the first 8 tokens, then diverges", {1,2,3,4,5,6,7,8,90,91,92,93,94});
    ask("C shares the first 16 tokens, then diverges", {1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,77,78,79});
    ask("D shares 12 tokens (no checkpoint at 12)", {1,2,3,4,5,6,7,8,9,10,11,12,77,78,79});
    ask("E shares nothing (starts at 5)", {5,6,7,8,9,10,11,12,13,14,15,16,77});
    ask("F equal length as stored prefix (24)", {1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24});

    fs::remove_all(root);
    return 0;
}
