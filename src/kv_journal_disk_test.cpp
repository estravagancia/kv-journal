// SPDX-License-Identifier: MIT-0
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

static Snapshot base_snapshot() {
    Snapshot s;
    s.geometry.fill(7);
    s.layer_lo = 0;
    s.layer_hi = 4;
    s.live.ids = {1, 2, 3, 4, 5, 6, 7, 8};
    s.live.imgs = {{0, 11}, {4, 22}};
    s.live.gdn = {1, 2, 3, 4};
    s.live.ple.assign(65536, 0x5A);
    s.live.used = 42;
    s.checkpoints.push_back(s.live);
    s.checkpoints.back().ids.resize(7);

    KvLayer layer;
    layer.format = 4;
    layer.cells = 8;
    layer.heads = 1;
    layer.head_dim = 4;
    layer.page_size = 4;
    layer.pooled_rows = 2;
    layer.idx_dim = 4;
    layer.k.resize(65536);
    for (size_t i = 0; i < layer.k.size(); ++i) layer.k[i] = static_cast<uint8_t>(i);
    layer.pooled.resize(32, 0xAB);
    s.kv.push_back(std::move(layer));
    return s;
}

static Snapshot delta_snapshot() {
    Snapshot s = base_snapshot();
    s.live.ids = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12};
    s.live.ple.clear();
    s.live.used = 99;
    s.checkpoints.clear();
    KvLayer& layer = s.kv[0];
    layer.row_base = 8;
    layer.cells = 4;
    layer.pooled_rows = 1;
    layer.k.resize(32768);
    for (size_t i = 0; i < layer.k.size(); ++i) layer.k[i] = static_cast<uint8_t>(100 + (i % 100));
    layer.pooled.assign(16, 0xCD);
    return s;
}

int main() {
    const auto root = fs::temp_directory_path() / ("kv-journal-disk-test-" + std::to_string(getpid()));
    fs::remove_all(root);
    fs::create_directory(root);
    fs::permissions(root, fs::perms::owner_all);

    const Identity identity{123, 456};
    DiskCache::Options options;
    options.budget = 32u << 20;
    options.min_tokens = 4;
    options.persistent = true;
    options.compatibility = 77;
    options.max_tokens = 100;

    std::string error;
    uint64_t serial = 0;
    {
        DiskCache cache;
        check(cache.open(root.string(), options, error), "open cache");
        check(cache.enabled() && cache.wants(8), "cache enabled");

        const Snapshot base = base_snapshot();
        check(cache.store(base, identity, 16u << 20, error), "store base");
        check(cache.size() == 1, "one entry after store");
        const auto match = cache.best(std::vector<Token>{1, 2, 3, 4, 5, 6, 7, 8, 9}, {{0, 11}, {4, 22}}, true);
        check(match.serial != 0 && match.tokens == 8 && match.live, "best match");
        serial = match.serial;

        auto entry = cache.find(serial);
        check(entry && !entry->is_journal && entry->chain.empty(), "whole entry shape");
        const auto base_path = cache.segment_path(serial, 0, 0);
        check(!base_path.empty() && fs::exists(base_path), "base stage path");

        const Snapshot delta = delta_snapshot();
        if (!cache.append(serial, 8, {{8, 4}}, delta, identity, 65536, error)) { std::fprintf(stderr, "append error: %s\n", error.c_str()); std::exit(1); }
        check(true, "append delta");
        entry = cache.find(serial);
        check(entry && entry->is_journal && entry->chain.size() == 1 && entry->chain[0].size() == 2,
              "journal chain grew");
        check(entry->chain[0][0].cells == 8 && entry->chain[0][1].row_base == 8 &&
              entry->chain[0][1].cells == 4, "segment metadata");
        check(cache.best(std::vector<Token>{1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13}, {{0, 11}, {4, 22}}, true).tokens == 12,
              "journal match sees appended tokens");

        const auto delta_path = cache.segment_path(serial, 0, 1);
        check(!delta_path.empty() && fs::exists(delta_path), "delta segment path");
        Snapshot read_base, read_delta, merged;
        check(read_snapshot(base_path, identity, read_base, error), "read base through public API");
        check(read_snapshot(delta_path, identity, read_delta, error), "read delta through public API");
        check(merge_segments(merged, {std::move(read_base), std::move(read_delta)}, error),
              "merge chain from disk");
        check(merged.live.ids.size() == 12 && merged.kv[0].cells == 12 &&
              merged.kv[0].row_base == 0, "merged extent");
        check(merged.kv[0].k.size() == 98304, "merged K bytes");
    }
    {
        DiskCache cache;
        check(cache.open(root.string(), options, error), "reopen persistent cache");
        check(cache.size() == 1, "index after restart");
        auto entry = cache.find(serial);
        check(entry && entry->is_journal && entry->chain[0].size() == 2, "chain after restart");

        // An unchanged conversation is already contained: store is a no-op on the journal entry.
        Snapshot same = delta_snapshot();
        same.kv[0].row_base = 0;
        same.kv[0].cells = 12;
        same.kv[0].pooled_rows = 3;
        same.kv[0].k.resize(98304, 0x11);
        same.kv[0].pooled.assign(48, 0xEE);
        check(cache.store(same, identity, 16u << 20, error), "store same conversation");
        entry = cache.find(serial);
        check(entry && entry->is_journal && entry->live_ids.size() == 12, "unchanged conversation kept journal entry");

        // A whole write of an extended snapshot compacts/replaces the journal entry.
        Snapshot full = same;
        full.live.ids.push_back(13);
        full.kv[0].cells = 13;
        full.kv[0].k.resize(106496, 0x11);
        check(cache.store(full, identity, 16u << 20, error), "whole write compacts entry");
        check(cache.size() == 1, "superseded journal entry removed");
        check(!cache.find(serial).has_value(), "old serial gone");
        auto whole = cache.best(std::vector<Token>{1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14}, {{0, 11}, {4, 22}}, true);
        check(whole.serial != 0 && whole.tokens == 13, "whole entry matches");
        entry = cache.find(whole.serial);
        check(entry && !entry->is_journal && entry->chain.empty() && entry->live_ids.size() == 13,
              "compacted entry is whole");
        cache.clear();
        check(cache.size() == 0, "clear removes entries");
    }

    fs::remove_all(root);
    std::puts("kv_journal_disk_test passed");
    return 0;
}
