// SPDX-License-Identifier: MIT-0
// Namespace isolation test: two consumers/arms with different build compatibility share a
// parent cache directory, each under its own namespace.  Neither discards the other's
// cache at open/restart, each keeps its own lock, and invalid namespace names are refused.
#include "kv_journal/kv_journal.hpp"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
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

int main() {
    const auto root = fs::temp_directory_path() / ("kv-journal-namespace-test-" + std::to_string(getpid()));
    fs::remove_all(root);
    fs::create_directory(root);
    fs::permissions(root, fs::perms::owner_all);

    const Identity identity{1, 2};
    DiskCache::Options a;
    a.budget = 32u << 20;
    a.min_tokens = 4;
    a.persistent = true;
    a.compatibility = 100; // build A
    a.max_tokens = 64;
    a.name_space = "arm-a";
    DiskCache::Options b = a;
    b.compatibility = 200; // build B (different index compatibility)
    b.name_space = "arm-b";

    std::string error;
    {
        DiskCache::Options bad;
        bad.name_space = "arm/a";
        DiskCache cache;
        check(!cache.open(root.string(), bad, error), "invalid namespace with slash refused");
        bad.name_space = "..";
        check(!cache.open(root.string(), bad, error), "invalid namespace .. refused");
    }

    {
        DiskCache cache_a, cache_b;
        check(cache_a.open(root.string(), a, error), "open namespace A");
        check(cache_b.open(root.string(), b, error), "open namespace B");
        check(fs::exists(root / "namespaces" / "arm-a") && fs::exists(root / "namespaces" / "arm-b"),
              "namespace directories created");
        check(cache_a.store(snapshot_for({10, 11, 12, 13}, 1), identity, 1u << 20, error),
              "store in A");
        check(cache_b.store(snapshot_for({20, 21, 22, 23}, 2), identity, 1u << 20, error),
              "store in B");
        check(cache_a.size() == 1 && cache_b.size() == 1, "each namespace has its entry");
        check(cache_a.best(std::vector<Token>{10, 11, 12, 13, 14}, {}, true).serial != 0,
              "A sees its conversation");
        check(cache_b.best(std::vector<Token>{20, 21, 22, 23, 24}, {}, true).serial != 0,
              "B sees its conversation");
        check(cache_a.best(std::vector<Token>{20, 21, 22, 23, 24}, {}, true).serial == 0,
              "A does not see B's conversation");

        // A second handle on the same namespace cannot take the lock while A is open.
        DiskCache duplicate;
        check(!duplicate.open(root.string(), a, error), "same namespace lock exclusive");
    }

    // Restart both: different compatibility values do not discard each other's index.
    {
        DiskCache cache_a, cache_b;
        check(cache_a.open(root.string(), a, error), "reopen namespace A");
        check(cache_a.size() == 1, "A entry survived B's open");
        check(cache_b.open(root.string(), b, error), "reopen namespace B");
        check(cache_b.size() == 1, "B entry survived");
        check(cache_a.size() == 1, "A entry intact after B reopened");
        check(cache_a.best(std::vector<Token>{10, 11, 12, 13, 14}, {}, true).serial != 0,
              "A conversation intact");
        check(cache_b.best(std::vector<Token>{20, 21, 22, 23, 24}, {}, true).serial != 0,
              "B conversation intact");
    }

    fs::remove_all(root);
    std::puts("kv_journal_namespace_test passed");
    return 0;
}
