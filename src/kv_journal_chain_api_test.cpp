// SPDX-License-Identifier: MIT-0
// Read-side chain API: read_chain / merged_chain.  A journal entry with two
// stages and one delta per stage is read back through the one-call path and
// must equal the hand-rolled path (segment_path + read_snapshot + merge
// segments) byte for byte; `to_rows` clips whole rows (partial-prefix reuse);
// failures leave the output untouched; non-journal entries return their base.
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

static void add_layer(Snapshot& s, int64_t cells, int64_t row_base, uint8_t tag) {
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
    layer.pooled.assign(static_cast<size_t>(cells) * 4, static_cast<uint8_t>(tag ^ 0x30));
    s.kv.push_back(std::move(layer));
}

// Full image (`from` == 0) or delta (`row_base` == `from`), body + one stage.
// `base_pad` pads the body's `live.ple` only (the stage copy stays small): like the
// chain test's large base, it keeps the entry's stage-0 base segment above twice the
// delta bytes, so the half-of-base compaction rule (conversation_disk.hpp:309) does not
// refuse the append before the read path is reached.
static Snapshot image_for(int64_t tokens, int64_t from, uint8_t tag, size_t base_pad = 0) {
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

static void check_restored(const Snapshot& merged, int64_t rows, const char* what) {
    check(merged.kv.size() == 1 && merged.stage_images.size() == 1 &&
              merged.stage_images[0].kv.size() == 1,
          (std::string(what) + ": two stages, one layer each").c_str());
    check(merged.kv[0].cells == rows && merged.kv[0].row_base == 0,
          (std::string(what) + ": full extent").c_str());
    for (int64_t row = 0; row < rows; ++row) {
        const uint8_t tag = row < 8 ? 1 : 2;
        check(merged.kv[0].k[static_cast<size_t>(row) * 8192] == tag,
              (std::string(what) + ": body row " + std::to_string(row)).c_str());
        check(merged.stage_images[0].kv[0].k[static_cast<size_t>(row) * 8192] == tag,
              (std::string(what) + ": stage row " + std::to_string(row)).c_str());
    }
}

int main() {
    const auto root = fs::temp_directory_path() / ("kv-journal-chain-api-test-" + std::to_string(getpid()));
    fs::remove_all(root);
    fs::create_directory(root);
    fs::permissions(root, fs::perms::owner_all);

    const Identity identity{5, 6};
    DiskCache::Options options;
    options.budget = 16u << 20;
    options.min_tokens = 4;
    options.persistent = true;
    options.compatibility = 100;
    options.max_tokens = 64;
    std::string error;

    uint64_t journal_serial = 0, plain_serial = 0;
    {
        DiskCache cache;
        check(cache.open(root.string(), options, error), "open");
        // Sized to the library's own rule: the base's stage-0 segment (66 KB of KV + 4 MB of
        // padding) must stay above twice the appended bytes, or the half-of-base guard compacts
        // instead of journaling, and `append` reports only "journal base entry cannot be extended".
        check(cache.store(image_for(8, 0, 1, 4u << 20), identity, 8u << 20, error), "store base");
        std::vector<Token> probe = {1, 2, 3, 4, 5, 6, 7, 8, 9};
        journal_serial = cache.best(probe, {}, true).serial;
        check(journal_serial != 0, "find the base entry");
        // Estimate of the delta's real bytes (2 stages x 8 rows x 8 KiB + headers), not of the whole image.
        if (!cache.append(journal_serial, 8, {{8, 8}, {8, 8}}, image_for(16, 8, 2), identity, 192u << 10, error)) {
            std::fprintf(stderr, "append refused: %s\n", error.c_str());
            return 1;
        }

        // Metadata first: find() must describe the same chain read_chain returns.
        const auto entry = cache.find(journal_serial);
        check(entry && entry->is_journal && entry->chain.size() == 2 && entry->chain[0].size() == 2,
              "entry reports a two-stage journal chain");

        std::vector<std::vector<Snapshot>> stages;
        check(read_chain(cache, journal_serial, identity, stages, error), "read_chain");
        check(stages.size() == 2 && stages[0].size() == 2 && stages[1].size() == 2, "segment counts");
        check(stages[0][0].kv[0].cells == 8 && stages[0][1].kv[0].cells == 8, "base then delta");

        Snapshot merged;
        check(merged_chain(cache, journal_serial, identity, merged, error), "merged_chain");
        check_restored(merged, 16, "merged_chain");
        check(merged.live.ids.size() == 16, "live ids from the newest segment");

        // Partial-prefix reuse: whole rows only, both stages, outputs consistent.
        Snapshot clipped;
        check(merged_chain(cache, journal_serial, identity, clipped, error, 12), "merged_chain to_rows=12");
        check(clipped.kv[0].cells == 12 && clipped.kv[0].k.size() == static_cast<size_t>(12) * 8192,
              "clipped extent and k bytes");
        check(clipped.kv[0].pooled.size() == static_cast<size_t>(12) * 4 && clipped.kv[0].pooled_rows == 3,
              "clipped pooled follows the cells/4 generator");
        check(clipped.stage_images[0].kv[0].cells == 12, "clipped stage");
        check(clipped.kv[0].k[static_cast<size_t>(11) * 8192] == 2, "last kept row is row 11");

        // Failures leave outputs untouched.
        const Snapshot sentinel = merged;
        std::vector<std::vector<Snapshot>> untouched;
        check(!read_chain(cache, journal_serial, {999, 999}, untouched, error), "wrong identity refused");
        check(untouched.empty(), "read_chain output untouched on failure");
        Snapshot kept = sentinel;
        check(!merged_chain(cache, 99999, identity, kept, error), "missing entry refused");
        check(!merged_chain(cache, journal_serial, identity, kept, error, 0), "to_rows=0 refused");
        check(kept.kv[0].cells == 16, "merged_chain output untouched on failures");
        cache.close();
    }
    {
        // Reopen: the same one-call restore works from the index alone.
        DiskCache cache;
        check(cache.open(root.string(), options, error), "reopen");
        Snapshot merged;
        check(merged_chain(cache, journal_serial, identity, merged, error), "merged_chain after reopen");
        check_restored(merged, 16, "reopen");

        // A plain (non-journal) entry restores through the same calls.
        check(cache.store(image_for(12, 0, 3), identity, 1u << 20, error), "store plain entry");
        std::vector<Token> probe = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13};
        plain_serial = cache.best(probe, {}, true).serial;
        check(plain_serial != 0 && plain_serial != journal_serial, "find the plain entry");
        const auto entry = cache.find(plain_serial);
        check(entry && !entry->is_journal, "plain entry is not a journal");
        std::vector<std::vector<Snapshot>> stages;
        check(read_chain(cache, plain_serial, identity, stages, error), "read_chain on a plain entry");
        check(stages.size() == 1 && stages[0].size() == 1, "plain entry returns one base segment");
        check(merged_chain(cache, plain_serial, identity, merged, error), "merged_chain on a plain entry");
        check(merged.kv[0].cells == 12 && merged.kv[0].k[0] == 3, "plain entry restored whole");
        cache.close();
    }
    fs::remove_all(root);
    std::printf("CHAIN-API-OK\n");
    return 0;
}
