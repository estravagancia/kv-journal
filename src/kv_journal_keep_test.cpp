// SPDX-License-Identifier: MIT-0
// "Don't use" is not "delete": an entry written under another build compatibility is
// skipped by a different build opening the same namespace, left intact on disk, and
// still found when the original build reopens.  New entries never collide with a
// skipped entry's serial.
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

static Snapshot snapshot_for(std::vector<Token> ids, uint8_t tag) {
    Snapshot s;
    s.geometry.fill(5);
    s.layer_lo = 0;
    s.layer_hi = 2;
    s.live.ids = std::move(ids);
    s.live.gdn = {1, 2, 3, 4};
    KvLayer layer;
    layer.format = 4;
    layer.cells = static_cast<int64_t>(s.live.ids.size());
    layer.heads = 1;
    layer.head_dim = 4;
    layer.page_size = 4;
    layer.pooled_rows = layer.cells / 4;
    layer.idx_dim = 4;
    layer.k.assign(static_cast<size_t>(layer.cells) * 8192, tag);
    layer.pooled.assign(static_cast<size_t>(layer.cells) * 4, tag);
    s.kv.push_back(std::move(layer));
    return s;
}

static size_t entry_dirs(const fs::path& run) {
    size_t n = 0;
    for (const auto& item : fs::directory_iterator(run))
        if (item.is_directory()) ++n;
    return n;
}

int main() {
    const auto root = fs::temp_directory_path() / ("kv-journal-keep-test-" + std::to_string(getpid()));
    fs::remove_all(root);
    fs::create_directory(root);
    fs::permissions(root, fs::perms::owner_all);

    const Identity identity{3, 4};
    DiskCache::Options a;
    a.budget = 32u << 20;
    a.min_tokens = 4;
    a.persistent = true;
    a.compatibility = 100;
    a.max_tokens = 64;
    DiskCache::Options b = a;
    b.compatibility = 200;
    std::string error;

    const std::vector<Token> ids_a = {10, 11, 12, 13};
    const std::vector<Token> ids_b = {20, 21, 22, 23};
    {
        DiskCache cache;
        check(cache.open(root.string(), a, error), "open build A");
        check(cache.store(snapshot_for(ids_a, 1), identity, 1u << 20, error), "store A");
        check(cache.size() == 1, "A indexed");
    }
    const auto run = root / "persistent";
    check(fs::exists(run / "1"), "A entry directory exists");
    {
        DiskCache cache;
        check(cache.open(root.string(), b, error), "open build B in same namespace");
        check(cache.size() == 0, "B does not index A's entry");
        check(fs::exists(run / "1") && fs::exists(run / "1" / "index.bin"),
              "A's entry kept intact on disk");
        check(cache.store(snapshot_for(ids_b, 2), identity, 1u << 20, error), "store B");
        check(cache.size() == 1, "B indexed");
        check(entry_dirs(run) == 2 && fs::exists(run / "2"), "B got a fresh serial, no collision");
        check(cache.best(std::vector<Token>{20, 21, 22, 23, 24}, {}, true).serial == 2,
              "B sees only its conversation");
    }
    {
        DiskCache cache;
        check(cache.open(root.string(), a, error), "reopen build A");
        check(cache.size() == 1, "A's entry is still usable");
        check(cache.best(std::vector<Token>{10, 11, 12, 13, 14}, {}, true).serial == 1,
              "A conversation found");
        check(cache.best(std::vector<Token>{20, 21, 22, 23, 24}, {}, true).serial == 0,
              "A does not use B's entry");
        check(entry_dirs(run) == 2, "B's entry kept on disk");
    }
    {
        DiskCache cache;
        check(cache.open(root.string(), b, error), "reopen build B");
        check(cache.size() == 1 && fs::exists(run / "1") && fs::exists(run / "2"),
              "B finds its own entry, A's still on disk");
    }

    fs::remove_all(root);
    std::puts("kv_journal_keep_test passed");
    return 0;
}
