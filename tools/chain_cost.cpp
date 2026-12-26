// SPDX-License-Identifier: MIT-0
// Measures restore cost of the public API as the journal chain grows:
// read_snapshot on every segment file + merge_segments, versus one whole snapshot
// with the same final token count.  Seeded data, CPU only, no model.
#include "kv_journal/kv_journal.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <unistd.h>
#include <vector>

namespace fs = std::filesystem;
using namespace kv_journal;

static Snapshot snapshot_for(int64_t tokens, int64_t from, uint8_t tag, bool base) {
    Snapshot s;
    s.geometry.fill(3);
    s.layer_lo = 0;
    s.layer_hi = 2;
    s.live.ids.resize(static_cast<size_t>(tokens));
    for (int64_t i = 0; i < tokens; ++i) s.live.ids[static_cast<size_t>(i)] = static_cast<Token>(i + 1);
    s.live.gdn = {1, 2, 3, 4};
    if (base) s.live.ple.assign(4u << 20, 0x5A);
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

static double median_ms(std::vector<double> values) {
    std::sort(values.begin(), values.end());
    return values[values.size() / 2];
}

int main() {
    const auto root = fs::temp_directory_path() / ("kv-journal-chain-cost-" + std::to_string(getpid()));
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

    const int reps = 7;
    std::printf("segments(snapshot_files)\ttokens\tmedian_ms\tmin_ms\tmax_ms\n");
    for (int deltas : {0, 1, 2, 4, 8, 16, 31}) {
        std::string error;
        DiskCache cache;
        if (!cache.open(root.string(), options, error)) { std::fprintf(stderr, "open: %s\n", error.c_str()); return 1; }
        if (!cache.store(snapshot_for(4, 0, 1, true), identity, 16u << 20, error)) {
            std::fprintf(stderr, "store: %s\n", error.c_str()); return 1;
        }
        const uint64_t serial = cache.best(std::vector<Token>{1, 2, 3, 4, 5}, {}, true).serial;
        int64_t tokens = 4;
        for (int i = 1; i <= deltas; ++i) {
            const int64_t next = tokens + 4;
            if (!cache.append(serial, tokens, {{tokens, 4}}, snapshot_for(next, tokens, static_cast<uint8_t>(i + 1), false),
                              identity, 131072, error)) {
                std::fprintf(stderr, "append %d: %s\n", i, error.c_str()); return 1;
            }
            tokens = next;
        }
        std::vector<std::string> paths;
        for (int index = 0; index <= deltas; ++index)
            paths.push_back(cache.segment_path(serial, 0, static_cast<size_t>(index)));
        cache.close();

        std::vector<double> runs;
        for (int r = 0; r < reps; ++r) {
            const auto t0 = std::chrono::steady_clock::now();
            std::vector<Snapshot> segments;
            segments.reserve(paths.size());
            for (const auto& path : paths) {
                Snapshot one;
                if (!read_snapshot(path, identity, one, error)) { std::fprintf(stderr, "read: %s\n", error.c_str()); return 1; }
                segments.push_back(std::move(one));
            }
            Snapshot merged;
            if (!merge_segments(merged, std::move(segments), error)) { std::fprintf(stderr, "merge: %s\n", error.c_str()); return 1; }
            const auto t1 = std::chrono::steady_clock::now();
            runs.push_back(std::chrono::duration<double, std::milli>(t1 - t0).count());
        }
        const auto [mn, mx] = std::minmax_element(runs.begin(), runs.end());
        std::printf("%d\t%lld\t%.3f\t%.3f\t%.3f\n", deltas + 1, (long long)tokens,
                    median_ms(runs), *mn, *mx);
        fs::remove_all(root);
    }
    std::puts("");
    std::puts("Reference: one whole snapshot with the final token count (same 7 reps):");
    {
        fs::create_directories(root);
        std::string error;
        const Snapshot full = snapshot_for(128, 0, 1, true);
        const auto path = (root / "whole.bin").string();
        if (!write_snapshot(path, full, identity, error)) { std::fprintf(stderr, "write whole: %s\n", error.c_str()); return 1; }
        std::vector<double> runs;
        for (int r = 0; r < reps; ++r) {
            const auto t0 = std::chrono::steady_clock::now();
            Snapshot loaded;
            if (!read_snapshot(path, identity, loaded, error)) { std::fprintf(stderr, "read whole: %s\n", error.c_str()); return 1; }
            const auto t1 = std::chrono::steady_clock::now();
            runs.push_back(std::chrono::duration<double, std::milli>(t1 - t0).count());
        }
        const auto [mn, mx] = std::minmax_element(runs.begin(), runs.end());
        std::printf("1\t128\t%.3f\t%.3f\t%.3f\n", median_ms(runs), *mn, *mx);
    }
    fs::remove_all(root);
    return 0;
}
