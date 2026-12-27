// SPDX-License-Identifier: MIT-0
// Which boundary a stored entry keeps as its reusable prefix (P1-a, 27-12).
//
// The matcher does partial prefix matching and crosses different conversations
// (`conversation_disk.hpp:125-141`), but an entry persists ONE checkpoint, and which one
// decides what another conversation can reuse. The engine marks its shared prefix (the end
// of a system prompt, or `pin=N`) as pinned and the session-file path already prefers it
// (`session_deepest_checkpoint`, `src/conversation_file.cpp:1253`). The disk path used to
// ignore the mark and keep the deepest, which threw the shared prefix away at the RAM/disk
// boundary. These cases fix the policy:
//   - a `shared` boundary is kept in preference to a deeper unmarked checkpoint, and a
//     different conversation that shares it reuses it (`tokens` = that length);
//   - without any mark, the deepest is kept, as before (no silent behavior change);
//   - with several marks, the deepest marked one wins;
//   - the mark itself is not persisted: the boundary it selected is (matching the engine's
//     own "a request that pins the same prefix again sets it"), so a reopened cache keeps
//     answering the same.
//
// P1-b adds several boundaries per entry, as lengths only (a v3 index; a v1/v2 index is
// written when an entry declares none):
//   - the caps in Options decide which ones survive (deepest first, then the next one at
//     least `min_shared_spacing` above it, at most `max_shared_prefixes`);
//   - they are usable across conversations and survive reopen, and re-declaring them on the
//     same conversation updates them;
//   - with the library defaults (spacing 1024) a 24-token conversation keeps exactly one.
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

// A conversation of `tokens` ids starting at `first`, with checkpoints at the given
// lengths (each one is the prefix of `first..first+tokens` of that length).
static Snapshot conversation(Token first, int64_t tokens,
                            const std::vector<std::pair<int64_t, bool>>& boundaries) {
    Snapshot s;  // cvec stays at its default (true), like the engine's captures
    s.geometry.fill(5);
    s.layer_lo = 0;
    s.layer_hi = 2;
    for (int64_t i = 0; i < tokens; ++i) s.live.ids.push_back(static_cast<Token>(first + i));
    for (const auto& [length, shared] : boundaries) {
        Checkpoint cp;
        for (int64_t i = 0; i < length; ++i) cp.ids.push_back(static_cast<Token>(first + i));
        cp.used = static_cast<uint64_t>(length);
        cp.shared = shared;
        s.checkpoints.push_back(std::move(cp));
    }
    for (int layer = 0; layer < 3; ++layer) {
        KvLayer kv;
        kv.format = 4;
        kv.cells = tokens;
        kv.heads = 1;
        kv.head_dim = 8;
        kv.page_size = 4;
        kv.pooled_rows = tokens / 4;
        kv.idx_dim = 4;
        kv.row_base = 0;
        kv.k.assign(static_cast<size_t>(tokens) * 8, static_cast<uint8_t>(layer + 1));
        kv.pooled.assign(static_cast<size_t>(tokens) * 4, static_cast<uint8_t>(layer));
        s.kv.push_back(std::move(kv));
    }
    return s;
}

// The same prompt another client would send: the shared prefix, then its own question.
static std::vector<Token> query_sharing(Token first, int64_t shared_tokens) {
    std::vector<Token> q;
    for (int64_t i = 0; i < shared_tokens; ++i) q.push_back(static_cast<Token>(first + i));
    for (int64_t i = 0; i < 3; ++i) q.push_back(static_cast<Token>(9000 + i));  // diverges here
    return q;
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
    layer.v.assign(static_cast<size_t>(cells) * 8192, static_cast<uint8_t>(tag ^ 0x11));
    layer.pooled.assign(static_cast<size_t>(cells) * 4, static_cast<uint8_t>(tag ^ 0x30));
    s.kv.push_back(std::move(layer));
}

// A base image (whole store) or a delta segment, with the stage copy the journal
// fixture uses: `from` is the first row of the piece, `base_pad` inflates the base
// past twice the delta bytes so the half-of-base guard journals instead of compacting.
static Snapshot chain_image(int64_t tokens, int64_t from, uint8_t tag, size_t base_pad = 0) {
    Snapshot s;
    s.geometry.fill(3);
    s.layer_lo = 0;
    s.layer_hi = 2;
    for (int64_t i = 0; i < tokens; ++i) s.live.ids.push_back(static_cast<Token>(i + 1));
    add_layer(s, tokens - from, from, tag);
    Snapshot stage = s;
    if (base_pad) s.live.ple.assign(base_pad, 0x5A);
    s.stage_images.push_back(std::move(stage));
    return s;
}

int main() {
    const auto root = fs::temp_directory_path() / ("kv-journal-prefix-test-" + std::to_string(getpid()));
    fs::remove_all(root);
    fs::create_directory(root);
    fs::permissions(root, fs::perms::owner_all);
    const auto root_multi = fs::temp_directory_path() /
                            ("kv-journal-prefix-test-multi-" + std::to_string(getpid()));
    fs::remove_all(root_multi);
    fs::create_directory(root_multi);
    fs::permissions(root_multi, fs::perms::owner_all);
    const auto root_caps = fs::temp_directory_path() /
                           ("kv-journal-prefix-test-caps-" + std::to_string(getpid()));
    fs::remove_all(root_caps);
    fs::create_directory(root_caps);
    fs::permissions(root_caps, fs::perms::owner_all);
    const auto root_journal = fs::temp_directory_path() /
                              ("kv-journal-prefix-test-journal-" + std::to_string(getpid()));
    fs::remove_all(root_journal);
    fs::create_directory(root_journal);
    fs::permissions(root_journal, fs::perms::owner_all);

    const Identity identity{31, 32};
    DiskCache::Options options;
    options.budget = 64u << 20;
    options.min_tokens = 4;
    options.persistent = true;
    options.compatibility = 100;
    options.max_tokens = 4096;
    std::string error;

    // Three conversations on disjoint id ranges, so no answer can come from the wrong one.
    const Token shared_case = 1;      // marked boundary at 8, deeper unmarked at 16
    const Token plain_case = 101;     // no marks: 8 and 16
    const Token marked_case = 201;    // two marks: 8 and 16

    auto exercise = [&](DiskCache& cache, const char* stage) {
        std::printf("-- %s\n", stage);
        // The entry itself still resumes whole (a strictly longer query reaches its live end).
        std::vector<Token> longer;
        for (int64_t i = 0; i < 24; ++i) longer.push_back(static_cast<Token>(shared_case + i));
        longer.push_back(8000);
        const auto whole = cache.best(longer, {}, true);
        check(whole.serial != 0 && whole.tokens == 24 && whole.live, "the stored conversation resumes whole");

        // A different conversation that shares only the marked 8-token prefix reuses it.
        const auto at8 = cache.best(query_sharing(shared_case, 8), {}, true);
        check(at8.serial == whole.serial && at8.tokens == 8 && !at8.live,
              "a marked shared boundary is reusable by another conversation");
        // A conversation sharing 16 gets the 8-token boundary: the deeper unmarked
        // checkpoint was dropped on purpose, it belonged to one conversation only.
        const auto at16 = cache.best(query_sharing(shared_case, 16), {}, true);
        check(at16.tokens == 8, "an unmarked deeper checkpoint is not kept over a marked one");
        // A query no longer than the live prefix cannot use the live state, but the marked
        // boundary still answers.
        std::vector<Token> equal;
        for (int64_t i = 0; i < 24; ++i) equal.push_back(static_cast<Token>(shared_case + i));
        check(cache.best(equal, {}, true).tokens == 8, "a query as long as the live prefix uses the marked boundary");

        // Without any mark the deepest boundary is kept, as before this change.
        const auto plain_whole = cache.best(query_sharing(plain_case, 24), {}, true);
        check(plain_whole.tokens == 24 && plain_whole.live, "the unmarked entry resumes whole");
        const auto plain_at16 = cache.best(query_sharing(plain_case, 16), {}, true);
        check(plain_at16.tokens == 16, "with no marks the deepest boundary is still the one kept");
        check(cache.best(query_sharing(plain_case, 8), {}, true).tokens == 0,
              "with no marks a shallower boundary stays unavailable");

        // With several marks, the deepest marked one wins (same rule as the session-file
        // path) - and it is still the ONLY one kept, so a query between the two marks finds
        // nothing: keeping a bounded set of boundaries is the next step (P1-b).
        const auto marked_at16 = cache.best(query_sharing(marked_case, 16), {}, true);
        check(marked_at16.tokens == 16 && !marked_at16.live, "the deepest marked boundary wins");
        check(cache.best(query_sharing(marked_case, 12), {}, true).tokens == 0,
              "one boundary is still the only one kept: a query between two marks finds nothing");
    };

    {
        DiskCache cache;
        check(cache.open(root.string(), options, error), "open");
        check(cache.store(conversation(shared_case, 24, {{8, true}, {16, false}}), identity, 1u << 20, error),
              "store a marked boundary with a deeper unmarked checkpoint");
        check(cache.store(conversation(plain_case, 24, {{8, false}, {16, false}}), identity, 1u << 20, error),
              "store an entry with no marks");
        check(cache.store(conversation(marked_case, 24, {{8, true}, {16, true}}), identity, 1u << 20, error),
              "store an entry with two marks");
        exercise(cache, "in process");
        cache.close();
    }
    {
        // The mark is not on disk; what the mark chose is. So the answers repeat here.
        DiskCache cache;
        check(cache.open(root.string(), options, error), "reopen");
        exercise(cache, "after reopen");
        cache.close();
    }

    // ---- P1-b: several boundaries per entry, stored as lengths (a v3 index) ----
    // Caps are set small here so the policy is visible: keep at most two boundaries,
    // each at least four tokens from the next.
    DiskCache::Options multi_options = options;
    multi_options.max_shared_prefixes = 2;
    multi_options.min_shared_spacing = 4;
    const DiskCache::Options journal_options = multi_options;
    auto with_boundaries = [](std::initializer_list<int64_t> lengths) {
        Snapshot s = conversation(301, 24, {});
        s.shared_prefixes = std::vector<int64_t>(lengths);
        return s;
    };
    {
        DiskCache cache;
        check(cache.open(root_multi.string(), multi_options, error), "open (boundaries)");
        check(cache.store(with_boundaries({8, 10, 16, 20}), identity, 1u << 20, error),
              "store boundaries with a cap of two and spacing four");
        check(cache.best(query_sharing(301, 20), {}, true).tokens == 20, "the deepest kept boundary answers");
        check(cache.best(query_sharing(301, 16), {}, true).tokens == 16, "the second kept boundary answers");
        check(cache.best(query_sharing(301, 12), {}, true).tokens == 0,
              "a boundary the cap dropped is not usable (the two shallower ones went away)");
        check(cache.best(query_sharing(301, 24), {}, true).tokens == 24, "the conversation itself still resumes whole");
        std::vector<Token> equal;
        for (int64_t i = 0; i < 24; ++i) equal.push_back(static_cast<Token>(301 + i));
        check(cache.best(equal, {}, true).tokens == 20,
              "a query as long as the live prefix uses a boundary instead");
        cache.close();
    }
    {
        // The boundaries are in the index, not in memory: the answers repeat after reopen.
        DiskCache cache;
        check(cache.open(root_multi.string(), multi_options, error), "reopen (boundaries)");
        check(cache.best(query_sharing(301, 16), {}, true).tokens == 16, "the boundaries survive reopen");
        check(cache.best(query_sharing(301, 12), {}, true).tokens == 0, "the dropped one is still absent");
        // Re-parking the same conversation updates its boundary list in place.
        check(cache.store(with_boundaries({8, 16}), identity, 1u << 20, error), "declare new boundaries again");
        cache.close();
    }
    {
        DiskCache cache;
        check(cache.open(root_multi.string(), multi_options, error), "reopen (updated boundaries)");
        check(cache.best(query_sharing(301, 12), {}, true).tokens == 8,
              "the update reached the index: 8 is now usable between 8 and 16");
        check(cache.best(query_sharing(301, 20), {}, true).tokens == 16, "the boundary the caps dropped went away");
        cache.close();
    }
    {
        // The defaults are the guard a real engine needs: with a spacing of 1024 tokens,
        // declaring every possible prefix leaves one usable boundary, the deepest.
        DiskCache cache;
        check(cache.open(root_caps.string(), options, error), "open (default caps)");
        Snapshot s = conversation(401, 24, {});
        for (int64_t n = 1; n < 24; ++n) s.shared_prefixes.push_back(n);
        check(cache.store(s, identity, 1u << 20, error), "store every prefix length below the live end");
        check(cache.best(query_sharing(401, 23), {}, true).tokens == 23, "the default caps keep the deepest only");
        check(cache.best(query_sharing(401, 8), {}, true).tokens == 0, "the shallower ones were trimmed away");
        cache.close();
    }

    {
        // A journal entry keeps its boundaries too: an append rewrites the index with the
        // boundaries plus the chain (a v4 index), and they are still usable after reopen.
        // Fixture rules are the chain test's: the padded base stays above twice the delta
        // bytes, or the half-of-base guard compacts the entry instead of journaling it.
        DiskCache cache;
        check(cache.open(root_journal.string(), journal_options, error), "open (journal boundaries)");
        Snapshot base = chain_image(16, 0, 1, 4u << 20);
        base.shared_prefixes = {8};
        check(cache.store(base, identity, 8u << 20, error), "store a padded base with one boundary");
        std::vector<Token> probe_ids;
        for (int64_t i = 0; i < 17; ++i) probe_ids.push_back(static_cast<Token>(i + 1));
        const uint64_t serial = cache.best(probe_ids, {}, true).serial;
        check(serial != 0, "find the base entry to extend");
        Snapshot delta = chain_image(24, 16, 2);
        delta.shared_prefixes = {8, 16};
        check(cache.append(serial, 16, {{16, 8}, {16, 8}}, delta, identity, 2u << 20, error),
              "append one segment declaring two boundaries");
        check(cache.best(query_sharing(1, 16), {}, true).tokens == 16,
              "the boundaries the append declared answer in this session too");
        check(cache.best(query_sharing(1, 12), {}, true).tokens == 8,
              "a query between the boundaries gets the shallower one (16 is longer than the query)");
        cache.close();
    }
    {
        DiskCache cache;
        check(cache.open(root_journal.string(), journal_options, error), "reopen (journal boundaries)");
        const auto at16 = cache.best(query_sharing(1, 16), {}, true);
        check(at16.tokens == 16, "the boundaries the append declared are in the journal index");
        check(cache.best(query_sharing(1, 12), {}, true).tokens == 8, "both boundaries survive the reopen");
        cache.close();
    }

    fs::remove_all(root);
    fs::remove_all(root_multi);
    fs::remove_all(root_caps);
    fs::remove_all(root_journal);
    std::printf("PREFIX-OK\n");
    return 0;
}
