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

int main() {
    const auto root = fs::temp_directory_path() / ("kv-journal-prefix-test-" + std::to_string(getpid()));
    fs::remove_all(root);
    fs::create_directory(root);
    fs::permissions(root, fs::perms::owner_all);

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

    fs::remove_all(root);
    std::printf("PREFIX-OK\n");
    return 0;
}
