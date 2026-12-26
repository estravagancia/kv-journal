// SPDX-License-Identifier: MIT-0
// Strata-style consumer flow using only the public kv-journal API:
// open a persistent cache, store a two-stage base, append journal deltas until the
// compaction guard fires, restore and merge a chain from disk, survive a restart,
// and compact with a whole write.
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

static KvLayer make_layer(int64_t cells, uint64_t base_byte, int64_t row_base = 0) {
    KvLayer layer;
    layer.format = 4;
    layer.cells = cells;
    layer.heads = 1;
    layer.head_dim = 4;
    layer.page_size = 4;
    layer.pooled_rows = cells / 4;
    layer.idx_dim = 4;
    layer.row_base = row_base;
    layer.k.resize(static_cast<size_t>(cells) * 8192);
    for (size_t i = 0; i < layer.k.size(); ++i) layer.k[i] = static_cast<uint8_t>(base_byte + (i % 251));
    layer.pooled.assign(static_cast<size_t>(cells) * 4, static_cast<uint8_t>(base_byte));
    return layer;
}

static Snapshot make_snapshot(int64_t tokens, bool delta, int64_t from) {
    Snapshot s;
    s.geometry.fill(7);
    s.layer_lo = 0;
    s.layer_hi = 4;
    s.live.ids.resize(static_cast<size_t>(tokens));
    for (int64_t i = 0; i < tokens; ++i) s.live.ids[static_cast<size_t>(i)] = static_cast<Token>(i + 1);
    s.live.imgs = {{0, 11}};
    s.live.gdn = {1, 2, 3, 4};
    s.live.used = 42;
    if (!delta) {
        s.live.ple.assign(1u << 18, 0x5A);
        s.checkpoints.push_back(s.live);
    }
    const int64_t cells = delta ? tokens - from : tokens;
    const int64_t row_base = delta ? from : 0;
    s.kv.push_back(make_layer(cells, delta ? 100 : 7, row_base));

    Snapshot stage;
    stage.geometry = s.geometry;
    stage.layer_lo = 4;
    stage.layer_hi = 8;
    stage.live = s.live;
    stage.checkpoints = s.checkpoints;
    stage.cvec = s.cvec;
    stage.kv.push_back(make_layer(cells, delta ? 150 : 37, row_base));
    s.stage_images.push_back(std::move(stage));
    return s;
}

int main() {
    const auto root = fs::temp_directory_path() / ("kv-journal-consumer-test-" + std::to_string(getpid()));
    fs::remove_all(root);
    fs::create_directory(root);
    fs::permissions(root, fs::perms::owner_all);

    const Identity identity{9001, 9002};
    DiskCache::Options options;
    options.budget = 64u << 20;
    options.min_tokens = 4;
    options.persistent = true;
    options.compatibility = 55;
    options.max_tokens = 256;

    std::string error;
    uint64_t serial = 0;
    int64_t tokens = 8;
    int appended = 0;
    {
        DiskCache cache;
        check(cache.open(root.string(), options, error), "open cache");
        check(cache.store(make_snapshot(tokens, false, 0), identity, 16u << 20, error), "store base");
        const auto match = cache.best(std::vector<Token>{1, 2, 3, 4, 5, 6, 7, 8, 9}, {{0, 11}}, true);
        check(match.serial != 0 && match.tokens == 8, "base is discoverable");
        serial = match.serial;
        auto entry = cache.find(serial);
        check(entry && entry->chain.empty() && entry->live_ids.size() == 8, "base entry shape");

        // Append deltas until the journal guard refuses (deltas reach half of the base).
        bool refused = false;
        for (int round = 0; round < 12; ++round) {
            const int64_t next_tokens = tokens + 4;
            const std::vector<Token> query = [&] {
                std::vector<Token> ids;
                for (int64_t i = 1; i <= next_tokens + 1; ++i) ids.push_back(static_cast<Token>(i));
                return ids;
            }();
            const auto delta = make_snapshot(next_tokens, true, tokens);
            const std::vector<std::pair<int64_t, int64_t>> rows = {{tokens, 4}, {tokens, 4}};
            if (!cache.append(serial, tokens, rows, delta, identity, 131072, error)) {
                check(error.find("extended") != std::string::npos ||
                          error.find("half") != std::string::npos ||
                          error.find("compaction") != std::string::npos,
                      "guard reason");
                refused = true;
                break;
            }
            ++appended;
            tokens = next_tokens;
            const auto found = cache.best(query, {{0, 11}}, true);
            check(found.serial == serial && found.tokens == tokens, "appended prefix is discoverable");
        }
        check(refused && appended >= 2, "journal guard stops unbounded growth");
        entry = cache.find(serial);
        check(entry && entry->is_journal && entry->chain.size() == 2 &&
              entry->chain[0].size() == static_cast<size_t>(appended + 1) &&
              entry->chain[1].size() == static_cast<size_t>(appended + 1),
              "both stages carry the chain");

        // Restore through the public API: read every segment and merge the chain.
        for (size_t stage = 0; stage < 2; ++stage) {
            std::vector<Snapshot> segments;
            for (size_t index = 0; index <= static_cast<size_t>(appended); ++index) {
                const auto path = cache.segment_path(serial, stage, index);
                check(!path.empty() && fs::exists(path), "segment file exists");
                Snapshot one;
                check(read_snapshot(path, identity, one, error), "read segment");
                segments.push_back(std::move(one));
            }
            Snapshot merged;
            check(merge_segments(merged, std::move(segments), error), "merge chain");
            check(merged.live.ids.size() == static_cast<size_t>(tokens), "merged tokens");
            check(merged.kv.size() == 1 && merged.kv[0].cells == tokens && merged.kv[0].row_base == 0,
                  "merged extent");
            check(merged.kv[0].k.size() == static_cast<size_t>(tokens) * 8192, "merged K bytes");
        }
    }
    {
        // Restart: the persistent index keeps the chain.
        DiskCache cache;
        check(cache.open(root.string(), options, error), "reopen cache");
        check(cache.size() == 1, "one entry after restart");
        auto entry = cache.find(serial);
        check(entry && entry->is_journal && entry->live_ids.size() == static_cast<size_t>(tokens),
              "journal entry survives restart");

        // Compaction: a whole write of an extension replaces the journal entry.
        Snapshot full = make_snapshot(tokens + 1, false, 0);
        check(cache.store(full, identity, 16u << 20, error), "compact with whole write");
        check(cache.size() == 1 && !cache.find(serial).has_value(), "journal entry replaced");
        const auto whole = cache.best(
            [&] {
                std::vector<Token> ids;
                for (int64_t i = 1; i <= tokens + 2; ++i) ids.push_back(static_cast<Token>(i));
                return ids;
            }(),
            {{0, 11}}, true);
        check(whole.serial != 0 && whole.tokens == tokens + 1, "whole entry discoverable");
        entry = cache.find(whole.serial);
        check(entry && !entry->is_journal && entry->chain.empty(), "compacted entry is whole");
    }

    fs::remove_all(root);
    std::puts("kv_journal_consumer_test passed");
    return 0;
}
