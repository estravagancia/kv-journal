// SPDX-License-Identifier: MIT-0
// External-consumer check for the INSTALLED kv-journal package.  Uses only the public headers and the
// installed CMake config (find_package): open a persistent cache -> store a two-stage base -> append
// two journal deltas -> close -> reopen a new cache instance -> discover, read and merge the chain,
// and verify the restored bytes.  Prints "EXTERNAL-OK" on success; this binary is not part of ctest.
#include "kv_journal/kv_journal.hpp"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <unistd.h>
#include <vector>

namespace fs = std::filesystem;
using namespace kv_journal;

static void fail(const char* what) { std::fprintf(stderr, "FAIL %s\n", what); std::exit(1); }

static KvLayer make_layer(int64_t cells, uint8_t tag, int64_t row_base) {
    KvLayer layer;
    layer.format = 4; layer.cells = cells; layer.heads = 1; layer.head_dim = 4;
    layer.page_size = 4; layer.pooled_rows = cells / 4; layer.idx_dim = 4; layer.row_base = row_base;
    layer.k.resize(static_cast<size_t>(cells) * 8192);
    for (size_t i = 0; i < layer.k.size(); ++i) layer.k[i] = static_cast<uint8_t>(tag + (i % 251));
    layer.pooled.assign(static_cast<size_t>(cells) * 4, tag);
    return layer;
}

// Two-stage snapshot: stage 0 carries tag 7 (base) or 100 (delta), stage 1 carries 37 / 150.
static Snapshot make_snapshot(int64_t tokens, int64_t from) {
    const bool base = from == 0;
    const int64_t cells = base ? tokens : tokens - from;
    Snapshot s;
    s.geometry.fill(7); s.layer_lo = 0; s.layer_hi = 4;
    s.live.ids.resize(static_cast<size_t>(tokens));
    for (int64_t i = 0; i < tokens; ++i) s.live.ids[static_cast<size_t>(i)] = static_cast<Token>(i + 1);
    s.live.imgs = {{0, 11}}; s.live.gdn = {1, 2, 3, 4};
    if (base) { s.live.ple.assign(1u << 18, 0x5A); s.checkpoints.push_back(s.live); }
    s.kv.push_back(make_layer(cells, base ? 7 : 100, base ? 0 : from));
    Snapshot stage;
    stage.geometry = s.geometry; stage.layer_lo = 4; stage.layer_hi = 8;
    stage.live = s.live; stage.checkpoints = s.checkpoints; stage.cvec = s.cvec;
    stage.kv.push_back(make_layer(cells, base ? 37 : 150, base ? 0 : from));
    s.stage_images.push_back(std::move(stage));
    return s;
}

int main() {
    const fs::path root = fs::temp_directory_path() / ("kv-external-check-" + std::to_string(::getpid()));
    fs::remove_all(root); fs::create_directories(root); fs::permissions(root, fs::perms::owner_all);
    const Identity identity{9001, 9002};
    DiskCache::Options options;
    options.budget = 64u << 20; options.min_tokens = 4; options.persistent = true;
    options.compatibility = 55; options.max_tokens = 256;
    std::string error;
    uint64_t serial = 0;
    {
        DiskCache cache;
        if (!cache.open(root.string(), options, error)) fail(error.c_str());
        if (!cache.store(make_snapshot(8, 0), identity, 16u << 20, error)) fail("store base");
        std::vector<Token> probe;
        for (int64_t i = 1; i <= 9; ++i) probe.push_back(static_cast<Token>(i));
        const auto found = cache.best(probe, {{0, 11}}, true);
        if (!found.serial || found.tokens != 8) fail("base not discoverable");
        serial = found.serial;
        const std::vector<std::pair<int64_t, int64_t>> first{{8, 4}, {8, 4}};
        if (!cache.append(serial, 8, first, make_snapshot(12, 8), identity, 131072, error)) fail("append 1");
        const std::vector<std::pair<int64_t, int64_t>> second{{12, 4}, {12, 4}};
        if (!cache.append(serial, 12, second, make_snapshot(16, 12), identity, 131072, error)) fail("append 2");
        cache.close();
    }
    {
        // Reopen after an orderly close: persistence must survive as a journal chain of 3 per stage.
        DiskCache cache;
        if (!cache.open(root.string(), options, error)) fail("reopen");
        const auto entry = cache.find(serial);
        if (!entry || !entry->is_journal || entry->chain.size() != 2 ||
            entry->chain[0].size() != 3 || entry->chain[1].size() != 3) fail("chain not persisted");
        std::vector<Token> probe;
        for (int64_t i = 1; i <= 17; ++i) probe.push_back(static_cast<Token>(i));
        const auto found = cache.best(probe, {{0, 11}}, true);
        if (found.serial != serial || found.tokens != 16) fail("chain not discoverable after reopen");
        const uint8_t expect[2][2] = {{7, 100}, {37, 150}};  // stage / (base row, delta row) tags
        for (size_t stage = 0; stage < 2; ++stage) {
            std::vector<Snapshot> segments;
            for (size_t index = 0; index < 3; ++index) {
                const auto path = cache.segment_path(serial, stage, index);
                if (path.empty() || !fs::exists(path)) fail("segment missing");
                Snapshot one;
                if (!read_snapshot(path, identity, one, error)) fail("read segment");
                segments.push_back(std::move(one));
            }
            Snapshot merged;
            if (!merge_segments(merged, std::move(segments), error)) fail("merge chain");
            if (merged.live.ids.size() != 16 || merged.kv.size() != 1 ||
                merged.kv[0].cells != 16 || merged.kv[0].k.size() != 16 * 8192) fail("merged shape");
            if (merged.kv[0].k[0] != expect[stage][0] ||
                merged.kv[0].k[static_cast<size_t>(8) * 8192] != expect[stage][1]) fail("restored bytes");
        }
    }
    fs::remove_all(root);
    std::printf("EXTERNAL-OK tokens=16 chain=3+3 stages=2 restored bytes verified\n");
    return 0;
}
