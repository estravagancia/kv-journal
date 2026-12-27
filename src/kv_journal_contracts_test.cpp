// SPDX-License-Identifier: MIT-0
// Contracts the public API does not enforce and the real engine relies on (closed as
// "not bugs" on 27-12 after probing real engine entries: layer_lo=0, layer_hi=48 with
// only 13 layers):
//  - the layer count is independent of layer_lo/layer_hi: the library transports them
//    as opaque consumer metadata, a partial layer subset under a wider range is legal;
//  - `best()` matches only with the SAME `cvec` the entry was stored with (Snapshot
//    defaults to cvec=true); a different flag never matches, in-process or after reopen.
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

static Snapshot partial_layers_snapshot(std::vector<Token> ids) {
    Snapshot s;  // cvec stays at its default (true), like the engine's captures
    s.geometry.fill(5);
    s.layer_lo = 0;
    s.layer_hi = 48;  // the model's full range, while only a subset of layers is captured
    s.live.ids = std::move(ids);
    for (int layer = 0; layer < 3; ++layer) {
        KvLayer kv;
        kv.format = 4;
        kv.cells = static_cast<int64_t>(s.live.ids.size());
        kv.heads = 1;
        kv.head_dim = 8;
        kv.page_size = 4;
        kv.pooled_rows = kv.cells / 4;
        kv.idx_dim = 4;
        kv.row_base = 0;
        kv.k.assign(static_cast<size_t>(kv.cells) * 8, static_cast<uint8_t>(layer + 1));
        kv.pooled.assign(static_cast<size_t>(kv.cells) * 4, static_cast<uint8_t>(layer));
        s.kv.push_back(std::move(kv));
    }
    return s;
}

int main() {
    const auto root = fs::temp_directory_path() / ("kv-journal-contracts-test-" + std::to_string(getpid()));
    fs::remove_all(root);
    fs::create_directory(root);
    fs::permissions(root, fs::perms::owner_all);

    const Identity identity{9, 10};
    DiskCache::Options options;
    options.budget = 64u << 20;
    options.min_tokens = 4;
    options.persistent = true;
    options.compatibility = 100;
    options.max_tokens = 64;
    std::string error;

    const std::vector<Token> ids = {10, 11, 12, 13};
    uint64_t serial = 0;
    {
        DiskCache cache;
        check(cache.open(root.string(), options, error), "open");
        // A partial layer subset under a wider declared range stores without complaint.
        check(cache.store(partial_layers_snapshot(ids), identity, 1u << 20, error),
              "store a partial layer subset under the model's layer range");
        std::vector<Token> query = ids;
        query.push_back(99);
        // The entry was stored with the default cvec (true): only the same flag matches.
        check(cache.best(query, {}, false).serial == 0, "cvec=false must not match an entry stored with cvec=true");
        const auto hit = cache.best(query, {}, true);
        check(hit.serial != 0 && hit.tokens == static_cast<int64_t>(ids.size()), "cvec=true must match");
        serial = hit.serial;
        cache.close();
    }
    {
        DiskCache cache;
        check(cache.open(root.string(), options, error), "reopen");
        std::vector<Token> query = ids;
        query.push_back(99);
        const auto hit = cache.best(query, {}, true);
        check(hit.serial == serial, "the cvec match survives reopen");
        // The transported metadata keeps its exact values: count, range, and layer bytes.
        const auto entry = cache.find(serial);
        check(entry.has_value(), "find the entry");
        Snapshot back;
        check(read_snapshot(cache.segment_path(serial, 0, 0), identity, back, error), "read the stage back");
        check(back.layer_lo == 0 && back.layer_hi == 48, "layer range round-trips unchanged");
        check(back.kv.size() == 3, "the partial layer count round-trips unchanged");
        for (size_t i = 0; i < back.kv.size(); ++i) {
            check(back.kv[i].k.size() == static_cast<size_t>(ids.size()) * 8 &&
                      back.kv[i].k.front() == static_cast<uint8_t>(i + 1),
                  "layer bytes round-trip unchanged");
        }
        cache.close();
    }
    fs::remove_all(root);
    std::printf("CONTRACTS-OK\n");
    return 0;
}
