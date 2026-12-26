// SPDX-License-Identifier: MIT-0
// Seeded-data chain test: maximum journal length, refusal of one segment beyond it,
// full restore by merging every segment, and page-overlap semantics (later wins).
// Pure CPU and deterministic; no timings claimed on a shared machine.
#include "kv_journal/kv_journal.hpp"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <unistd.h>
#include <vector>

namespace fs = std::filesystem;
using namespace kv_journal;

static void check(bool ok, const char* message) {
    if (!ok) {
        std::fprintf(stderr, "FAIL %s\n", message);
        std::exit(1);
    }
}

static Snapshot snapshot_for(int64_t tokens, int64_t from, uint8_t tag, bool base) {
    Snapshot s;
    s.geometry.fill(3);
    s.layer_lo = 0;
    s.layer_hi = 2;
    s.live.ids.resize(static_cast<size_t>(tokens));
    for (int64_t i = 0; i < tokens; ++i) s.live.ids[static_cast<size_t>(i)] = static_cast<Token>(i + 1);
    s.live.gdn = {1, 2, 3, 4};
    s.live.used = static_cast<uint64_t>(tag);
    if (base) {
        s.live.ple.assign(4u << 20, 0x5A); // large base so 32 deltas stay under half of it
        s.checkpoints.push_back(s.live);
    }
    const int64_t cells = base ? tokens : tokens - from;
    KvLayer layer;
    layer.format = 4;
    layer.cells = cells;
    layer.heads = 1;
    layer.head_dim = 4;
    layer.page_size = 4;
    layer.pooled_rows = cells / 4;
    layer.idx_dim = 4;
    layer.row_base = base ? 0 : from;
    layer.k.assign(static_cast<size_t>(cells) * 8192, tag);
    layer.pooled.assign(static_cast<size_t>(cells) * 4, tag);
    s.kv.push_back(std::move(layer));
    return s;
}

int main() {
    const auto root = fs::temp_directory_path() / ("kv-journal-chain-test-" + std::to_string(getpid()));
    fs::remove_all(root);
    fs::create_directory(root);
    fs::permissions(root, fs::perms::owner_all);

    const Identity identity{7, 8};
    DiskCache::Options options;
    options.budget = 128u << 20;
    options.min_tokens = 4;
    options.persistent = true;
    options.compatibility = 11;
    options.max_tokens = 1024;

    std::string error;
    const int64_t kMaxSegments = 31; // 31 deltas + base = 32 segments (journal_max_segments)
    uint64_t serial = 0;
    {
        DiskCache cache;
        check(cache.open(root.string(), options, error), "open cache");
        check(cache.store(snapshot_for(4, 0, 1, true), identity, 16u << 20, error), "store base");
        serial = cache.best(std::vector<Token>{1, 2, 3, 4, 5}, {}, true).serial;
        check(serial != 0, "base discoverable");

        int64_t tokens = 4;
        for (int64_t i = 1; i <= kMaxSegments; ++i) {
            const int64_t next = tokens + 4;
            const auto delta = snapshot_for(next, tokens, static_cast<uint8_t>(i + 1), false);
            if (!cache.append(serial, tokens, {{tokens, 4}}, delta, identity, 131072, error)) {
                std::fprintf(stderr, "append %lld refused: %s\n", (long long)i, error.c_str());
                return 1;
            }
            tokens = next;
        }
        const auto entry = cache.find(serial);
        check(entry && entry->chain.size() == 1 &&
              entry->chain[0].size() == static_cast<size_t>(kMaxSegments + 1),
              "chain reaches 32 segments total (base + 31 deltas)");

        // One more segment is refused: the chain cap is enforced, not silently truncated.
        {
            const int64_t next = tokens + 4;
            const auto delta = snapshot_for(next, tokens, 99, false);
            check(!cache.append(serial, tokens, {{tokens, 4}}, delta, identity, 131072, error),
                  "32nd delta segment refused");
            check(error.find("chain already holds") != std::string::npos ||
                      error.find("extended") != std::string::npos,
                  "refusal is the segment cap");
        }
        check(cache.find(serial)->live_ids.size() == static_cast<size_t>(tokens), "state unchanged");

        // Restore all 32 files through the public API and merge them.
        std::vector<Snapshot> segments;
        for (size_t index = 0; index <= static_cast<size_t>(kMaxSegments); ++index) {
            Snapshot one;
            check(read_snapshot(cache.segment_path(serial, 0, index), identity, one, error),
                  "read segment");
            segments.push_back(std::move(one));
        }
        Snapshot merged;
        check(merge_segments(merged, std::move(segments), error), "merge 32 segments");
        check(merged.live.ids.size() == static_cast<size_t>(tokens), "merged live length");
        check(merged.live.used == kMaxSegments + 1, "newest live state wins");
        check(merged.checkpoints.size() == 1 && merged.checkpoints[0].ids.size() == 4,
              "base checkpoints kept");
        check(merged.kv.size() == 1 && merged.kv[0].cells == tokens && merged.kv[0].row_base == 0,
              "merged extent");
        check(merged.kv[0].k.size() == static_cast<size_t>(tokens) * 8192, "merged K bytes");
        for (int64_t row = 0; row < tokens; ++row) {
            const uint8_t expected = row < 4 ? 1 : static_cast<uint8_t>((row - 4) / 4 + 2);
            if (merged.kv[0].k[static_cast<size_t>(row) * 8192] != expected ||
                merged.kv[0].k[static_cast<size_t>(row) * 8192 + 8191] != expected) {
                std::fprintf(stderr, "FAIL merged row %lld: got %u expected %u\n", (long long)row,
                             merged.kv[0].k[static_cast<size_t>(row) * 8192], expected);
                return 1;
            }
        }
    }
    fs::remove_all(root);

    // Page-overlap semantics: a later delta may re-cover the previous page (< page overlap);
    // the reader overlays segments in order, so the later value wins.
    const auto overlay_root = fs::temp_directory_path() / ("kv-journal-overlay-test-" + std::to_string(getpid()));
    fs::remove_all(overlay_root);
    fs::create_directory(overlay_root);
    fs::permissions(overlay_root, fs::perms::owner_all);
    {
        DiskCache cache;
        check(cache.open(overlay_root.string(), options, error), "open overlay cache");
        check(cache.store(snapshot_for(8, 0, 10, true), identity, 16u << 20, error), "overlay base");
        const uint64_t s = cache.best(std::vector<Token>{1, 2, 3, 4, 5, 6, 7, 8, 9}, {}, true).serial;
        check(s != 0, "overlay base discoverable");

        // Delta 1: tokens 9..12, rows 8..11.
        check(cache.append(s, 8, {{8, 4}}, snapshot_for(12, 8, 20, false), identity, 131072, error),
              "overlay delta 1");
        // Delta 2 extends from 12 tokens: base_cells=12, allowed row_base=8 (base_cells - page),
        // cells=8 -> rows 8..15, re-covering 8..11 and adding 12..15; live ids 16 tokens.
        check(cache.append(s, 12, {{8, 8}}, snapshot_for(16, 8, 30, false), identity, 131072, error),
              "overlay delta 2");

        std::vector<Snapshot> segments;
        for (size_t index = 0; index < 3; ++index) {
            Snapshot one;
            check(read_snapshot(cache.segment_path(s, 0, index), identity, one, error), "read overlay segment");
            segments.push_back(std::move(one));
        }
        Snapshot merged;
        check(merge_segments(merged, std::move(segments), error), "merge overlay chain");
        check(merged.live.ids.size() == 16 && merged.kv[0].cells == 16, "overlay extent");
        for (int64_t row = 0; row < 16; ++row) {
            const uint8_t expected = row < 8 ? 10 : 30; // delta 2 re-covers rows 8..11 and adds 12..15
            if (merged.kv[0].k[static_cast<size_t>(row) * 8192] != expected) {
                std::fprintf(stderr, "FAIL overlay row %lld: got %u expected %u\n", (long long)row,
                             merged.kv[0].k[static_cast<size_t>(row) * 8192], expected);
                return 1;
            }
        }
    }
    fs::remove_all(overlay_root);

    std::puts("kv_journal_chain_test passed");
    return 0;
}
