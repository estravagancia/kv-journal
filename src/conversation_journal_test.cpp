// SPDX-License-Identifier: MIT
#include "kv_journal/internal/core/conversation_disk.hpp"
#include <cstring>
#include <fstream>
#include <sys/wait.h>
using namespace kv_journal::core;
namespace fs = std::filesystem;
static void check(bool b, const char* m) { if (!b) { std::fprintf(stderr, "FAIL %s\n", m); std::exit(1); } }
static std::string slurp(const fs::path& p) {
    std::ifstream f(p, std::ios::binary); return std::string(std::istreambuf_iterator<char>(f), {});
}
// A delta's rows from F2's semantics: floor(base/page)*page .. ceil(upto/page)*page.
static std::pair<int64_t, int64_t> rows_for(int64_t base, int64_t upto, int64_t page = 4) {
    const int64_t rb = (base / page) * page, cells = ((upto + page - 1) / page) * page - rb;
    return {rb, cells};
}
int main() {
    const auto root = fs::temp_directory_path() / ("strata-journal-test-" + std::to_string(getpid()));
    fs::remove_all(root); fs::create_directory(root); fs::permissions(root, fs::perms::owner_all);
    std::string error;
    // Base capture: two stages, 400 bytes each, 60008 tokens (a multiple of the page).
    auto base_writer = [](const std::string& file, size_t k, size_t& n, std::string&) {
        std::ofstream f(file, std::ios::binary); f << std::string(4u << 20, k ? 'B' : 'A'); n = 4u << 20;
        const bool ok = bool(f); f.close();
        fs::permissions(file, fs::perms::owner_read | fs::perms::owner_write); return ok;
    };
    auto small_writer = [](size_t bytes) {
        return [bytes](const std::string& file, size_t k, size_t& n, std::string&) {
            std::ofstream f(file, std::ios::binary); f << std::string(bytes, k ? 'd' : 'c'); n = bytes;
            const bool ok = bool(f); f.close();
            fs::permissions(file, fs::perms::owner_read | fs::perms::owner_write); return ok;
        };
    };
    std::vector<int32_t> b(60008, 1);
    uint64_t serial = 0;
    {
        ConversationDiskCache c;
        check(c.open(root.string(), 32u << 20, 60001, error, true, 77, 200000), "open persistent");
        check(c.store(b, {}, {}, true, 2, 16u << 20, base_writer, error), "store base");
        serial = c.best(std::vector<int32_t>(60009, 1), {}, true).serial;
        check(serial != 0, "base match");
        const auto* e = c.find(serial);
        check(e && !e->journal() && e->files.size() == 2, "v1 entry shape");
        const auto before_bytes = c.bytes();

        // extensible(): only a strict prefix extension with the same cvec/images.
        auto ids1 = b; ids1.push_back(2);
        check(c.extensible(ids1, {}, true, 60008, 100) == e, "extensible yes");
        auto edited = ids1; edited[100] = 9;
        check(c.extensible(edited, {}, true, 60008, 100) == nullptr, "edit not a prefix");
        check(c.extensible(ids1, {}, false, 60008, 100) == nullptr, "steering isolated");
        check(c.extensible(ids1, {{1, 2}}, true, 60008, 100) == nullptr, "image mismatch");
        check(c.extensible(ids1, {}, true, 60008, (3u << 20)) == nullptr, "delta past half the base compacts");
        check(c.extensible(b, {}, true, 60008, 100) == nullptr, "no new tokens");
        check(c.extensible(ids1, {}, true, 60000, 100) == nullptr, "base must be the live length");
        c.guard(serial);
        check(c.extensible(ids1, {}, true, 60008, 100) == nullptr, "guarded base not extended");
        c.unguard();

        // Every refusal names the rule that refused: a whole-write fallback alone cannot tell an A/B of the
        // journal what ran (kv-journal F1 instrumentation).
        std::string why;
        check(c.extensible(ids1, {}, true, 60008, 100, &why) != nullptr && why.empty(), "a plan leaves no reason");
        why.clear();
        check(c.extensible(edited, {}, true, 60008, 100, &why) == nullptr, "edit refused with a reason");
        check(why.find("does not extend") != std::string::npos, ("the edit names the prefix rule: " + why).c_str());
        why.clear();
        check(c.extensible(ids1, {}, false, 60008, 100, &why) == nullptr, "steering refused with a reason");
        check(why.find("different steering") != std::string::npos, ("steering names its rule: " + why).c_str());
        why.clear();
        check(c.extensible(ids1, {}, true, 60008, (3u << 20), &why) == nullptr, "budget refused with a reason");
        check(why.find("half of its base") != std::string::npos, ("the budget names its rule: " + why).c_str());
        c.guard(serial);
        why.clear();
        check(c.extensible(ids1, {}, true, 60008, 100, &why) == nullptr, "the guard refuses with a reason");
        check(why.find("in use") != std::string::npos, ("the guard names its rule: " + why).c_str());
        c.unguard();
        int64_t split = 0;
        why.clear();
        check(c.extensible_prefix(std::vector<int32_t>(70000, 7), {}, true, split, 0, &why) == nullptr,
              "no candidate for an unrelated conversation");
        check(why.find("does not extend") != std::string::npos,
              ("the specific rule beats the generic one: " + why).c_str());
        {
            // A cache with no entries has nothing specific to say.
            const auto empty_root = root / "empty";
            fs::create_directory(empty_root);
            ConversationDiskCache empty;
            check(empty.open((empty_root / "kv").string(), 8u << 20, 60001, error, true, 99, 200000),
                  "open an empty cache");
            int64_t none = 0;
            why.clear();
            check(empty.extensible_prefix(b, {}, true, none, 0, &why) == nullptr, "an empty cache has no base");
            check(why.find("no disk entry holds") != std::string::npos, ("the miss names itself: " + why).c_str());
        }

        // Append the first delta: rows start at the page-aligned base (60008) through 60012.
        auto r1 = rows_for(60008, 60009);
        check(r1.first == 60008 && r1.second == 4, "row math");
        std::vector<std::pair<int64_t, int64_t>> rows1 = {r1, r1};
        check(c.store_journal(ids1, {}, {}, true, serial, 60008, rows1, 1000, small_writer(100), error), "append 1");
        e = c.find(serial);
        check(e && e->journal() && e->chain.size() == 2 && e->chain[0].size() == 2 && e->chain[1].size() == 2,
              "chain grew to 2 segments per stage");
        check(e->chain[0][0].row_base == 0 && e->chain[0][0].cells == 60008 && e->chain[0][0].bytes == 4u << 20,
              "base segment record");
        check(e->chain[0][1].row_base == 60008 && e->chain[0][1].cells == 4 && e->chain[0][1].bytes == 100,
              "delta segment record");
        check(e->live.ids == ids1, "live ids advanced");
        check(slurp(e->files[0]) == std::string(4u << 20, 'A'), "base file never rewritten");
        check(fs::exists(ConversationDiskCache::segment_path(*e, 0, 1)) &&
              fs::exists(ConversationDiskCache::segment_path(*e, 1, 1)) &&
              slurp(ConversationDiskCache::segment_path(*e, 0, 1)) == std::string(100, 'c'), "segment files landed");
        check(c.bytes() > before_bytes, "bytes account for the delta and its index");
        auto after1 = c.bytes();

        // Rejections leave the entry untouched and remove nothing committed.
        const auto dup_before = c.bytes();
        check(c.store_journal(ids1, {}, {}, true, serial, 60008, rows1, 1000, small_writer(100), error) &&
              c.find(serial)->chain[0].size() == 2 && c.bytes() == dup_before,
              "same snapshot is a no-op");
        auto ids2 = ids1; ids2.push_back(3);   // 60010 tokens; base_cells=60012, row_base=60008 (=end-page)
        auto r2 = rows_for(60009, 60010);
        check(r2.first == 60008 && r2.second == 4, "overlapping row math");
        std::vector<std::pair<int64_t, int64_t>> bad_rows = {{60000, 12}, {60000, 12}};
        check(!c.store_journal(ids2, {}, {}, true, serial, 60009, bad_rows, 1000, small_writer(100), error),
              "non-continuing rows rejected");
        std::vector<std::pair<int64_t, int64_t>> mismatch = {r2, {60012, 8}};
        check(!c.store_journal(ids2, {}, {}, true, serial, 60009, mismatch, 1000, small_writer(100), error),
              "stages disagree rejected");
        auto failing = [](const std::string& file, size_t k, size_t& n, std::string& e) {
            if (k) { e = "injected"; return false; }
            std::ofstream f(file, std::ios::binary); f << std::string(100, 'c'); n = 100;
            const bool ok = bool(f); f.close();
            fs::permissions(file, fs::perms::owner_read | fs::perms::owner_write); return ok;
        };
        check(!c.store_journal(ids2, {}, {}, true, serial, 60009, {r2, r2}, 1000, failing, error),
              "failed append rejected");
        e = c.find(serial);
        check(e->chain[0].size() == 2 && c.bytes() == after1 && !fs::exists(ConversationDiskCache::segment_path(*e, 0, 2)),
              "failed append rolls back clean");
        check(!c.store_journal(ids2, {}, {}, true, serial, 60009, {r2, r2}, 300, small_writer(500), error) &&
              c.find(serial)->chain[0].size() == 2, "oversized segment rejected");
        // Overlapping tail (row_base = end - page) accepted.
        check(c.store_journal(ids2, {}, {}, true, serial, 60009, {r2, r2}, 1000, small_writer(100), error),
              "overlapping delta accepted");
        check(c.find(serial)->chain[0].size() == 3 && c.find(serial)->live.ids == ids2, "chain of 3");

        // Superseding: a full store of a longer branch replaces the journal entry.
        auto ids3 = ids2; ids3.push_back(4);
        check(c.store_journal(ids3, {}, {}, true, serial, 60010, {rows_for(60010, 60011), rows_for(60010, 60011)},
                              1000, small_writer(100), error), "append 3");
        check(c.size() == 1 && c.find(serial)->chain[0].size() == 4, "chain of 4");
    }
    // Restart: the v2 index rebuilds the chain and validates every segment.
    {
        ConversationDiskCache c;
        check(c.open(root.string(), 32u << 20, 60001, error, true, 77, 200000) && c.size() == 1, "reopen indexed");
        const auto* e = c.find(serial);
        check(e && e->journal() && e->chain.size() == 2 && e->chain[0].size() == 4 && e->live.ids.size() == 60011,
              "chain recovered");
        auto q = b; q.push_back(2); q.push_back(3); q.push_back(4); q.push_back(9);
        check(c.best(q, {}, true).tokens == 60011, "journal entry match");
        // A cut between the segment rename and the index rewrite: the uncommitted segment is dropped.
        std::ofstream(e->dir / "stage-0-seg4.bin") << "partial";
        std::ofstream(e->dir / ".index-tmp") << "partial";
    }
    {
        ConversationDiskCache c;
        check(c.open(root.string(), 32u << 20, 60001, error, true, 77, 200000) && c.size() == 1, "reopen after cut");
        const auto* e = c.find(serial);
        check(e && e->chain[0].size() == 4 && !fs::exists(e->dir / "stage-0-seg4.bin") &&
              !fs::exists(e->dir / ".index-tmp"), "uncommitted segment dropped");
        // A stranger file still discards the entry (fail-closed).
        std::ofstream(e->dir / "junk.bin") << "x";
    }
    {
        ConversationDiskCache c;
        check(c.open(root.string(), 32u << 20, 60001, error, true, 77, 200000) && c.size() == 0,
              "stranger file discards entry");
    }
    // A missing committed segment discards the entry.
    uint64_t serial2 = 0;
    {
        ConversationDiskCache c;
        check(c.open(root.string(), 32u << 20, 60001, error, true, 78, 200000), "open identity 78");
        check(c.store(b, {}, {}, true, 2, 16u << 20, base_writer, error), "store base 2");
        serial2 = c.best(std::vector<int32_t>(60009, 1), {}, true).serial;
        auto ids1 = b; ids1.push_back(2);
        auto r = rows_for(60008, 60009);
        check(c.store_journal(ids1, {}, {}, true, serial2, 60008, {r, r}, 1000, small_writer(100), error),
              "append for loss");
    }
    {
        const auto dir = root / "persistent" / std::to_string(serial2);
        for (const auto& item : fs::directory_iterator(dir))
            if (item.path().filename().string().find("-seg1.bin") != std::string::npos) fs::remove(item.path());
        ConversationDiskCache c;
        check(c.open(root.string(), 32u << 20, 60001, error, true, 78, 200000) && c.size() == 0,
              "missing committed segment discards entry");
    }
    // Segment count: the 32-segment cap forces a whole rewrite before the 33rd segment.
    {
        ConversationDiskCache c;
        check(c.open(root.string(), 64u << 20, 60001, error, true, 79, 200000), "open identity 79");
        auto huge = [](const std::string& file, size_t k, size_t& n, std::string&) {
            std::ofstream f(file, std::ios::binary); n = 200000; f.write(std::string(n, k ? 'B' : 'A').data(), n);
            const bool ok = bool(f); f.close();
            fs::permissions(file, fs::perms::owner_read | fs::perms::owner_write); return ok;
        };
        check(c.store(b, {}, {}, true, 2, 2000000, huge, error), "store huge base");
        auto serial3 = c.best(std::vector<int32_t>(60009, 1), {}, true).serial;
        std::vector<int32_t> ids = b;
        for (int i = 0; i < 31; ++i) {
            const int64_t from = (int64_t) ids.size();
            ids.push_back(100 + i);
            auto r = rows_for(from, (int64_t) ids.size());
            check(c.store_journal(ids, {}, {}, true, serial3, from, {r, r}, 1024, small_writer(16), error), "tiny append");
        }
        check(c.find(serial3)->chain[0].size() == 32, "cap reached");
        auto next = ids; next.push_back(999);
        const int64_t from = (int64_t) ids.size();
        auto r = rows_for(from, (int64_t) next.size());
        check(c.extensible(next, {}, true, from, 1024) == nullptr, "cap makes entry inextensible");
        check(!c.store_journal(next, {}, {}, true, serial3, from, {r, r}, 1024, small_writer(16), error) &&
              c.find(serial3)->chain[0].size() == 32, "33rd segment refused");
        check(c.store(next, {}, {}, true, 2, 2000000, huge, error), "whole rewrite compacts");
    }
    // F6: the byte budget must be checked with the delta's real size at CAPTURE choice, not only at commit.
    // Approving on incoming=0 and rejecting in store_journal freezes the chain: every later turn pays a
    // doomed capture+staging write and never falls back to the whole write.  This is the caller rule.
    {
        ConversationDiskCache c;
        check(c.open(root.string(), 32u << 20, 60001, error, true, 80, 200000), "open identity 80");
        check(c.store(b, {}, {}, true, 2, 16u << 20, base_writer, error), "store base 3");
        auto serial4 = c.best(std::vector<int32_t>(60009, 1), {}, true).serial;
        auto ids = b; ids.push_back(2);
        auto r = rows_for(60008, 60009);
        const bool app = c.store_journal(ids, {}, {}, true, serial4, 60008, {r, r}, (1u << 20) + (2u << 18), small_writer(1u << 19), error);
        check(app, ("0.5 MiB delta appended" + (error.empty() ? std::string() : ": " + error)).c_str());
        // stage-0 base 4 MiB: budget half = 2 MiB; committed stage-0 deltas now 0.5 MiB, and the commit's
        // own extensible re-check passed because its estimate (1.5 MiB) stayed under the half.
        auto next = ids; next.push_back(3);
        const int64_t from = (int64_t) ids.size();
        check(c.extensible(next, {}, true, from, 0) != nullptr, "capture-time rule sees only committed deltas");
        check(c.extensible(next, {}, true, from, (7u << 18)) == nullptr, "F6: real delta bytes exceed the budget");
        // The caller now takes the whole-write path; it replaces the entry and the chain starts over.
        auto wide = next; wide.resize(60500, 7);
        check(c.store(wide, {}, {}, true, 2, 16u << 20, base_writer, error), "whole write after budget miss");
        check(c.size() == 1, "the frozen chain is erased by the whole write");
        auto later = wide; later.push_back(8);   // best() needs a strict prefix query
        const auto hit = c.best(later, {}, true);
        const auto* e4 = c.find(hit.serial);
        check(e4 && !e4->journal() && e4->live.ids == wide, "whole write replaced the frozen chain");
        check(c.extensible(later, {}, true, (int64_t) wide.size(), 100) != nullptr, "entry extends again after compaction");
    }
    // F4 merge: seg0 (a complete capture) plus two deltas, later wins where they overlap.  One layer with an
    // indexer plus a draft layer whose indexer is empty in every segment; this geometry has page_size == idx_block.
    auto fill = [](ConversationBuffer& b, size_t bytes, char c) {
        b.resize(bytes);
        b.visit(0, bytes, [&](uint8_t* p, size_t n, size_t) { std::memset(p, c, n); return true; });
    };
    auto layer = [&](int64_t cells, int64_t row_base, int64_t pooled_rows, char c) {
        ConversationKv kv;
        kv.format = 0; kv.cells = cells; kv.heads = 2; kv.head_dim = 256; kv.page_size = 4;
        kv.pooled_rows = pooled_rows; kv.idx_dim = 3; kv.row_base = row_base;
        fill(kv.k, (size_t) cells * 8, c); fill(kv.v, (size_t) cells * 16, char(c + 1));
        fill(kv.pooled, (size_t) pooled_rows * 12, char(c + 2));   // the row stride is idx_dim * 4 = 12 bytes
        return kv;
    };
    auto image = [](size_t ids, std::vector<ConversationCheckpoint> checks, ConversationKv kv0, ConversationKv kv1) {
        SavedConversation s;
        s.layer_lo = 0; s.layer_hi = 4; s.cvec = true;
        s.live.ids.assign(ids, 1);
        s.checkpoints = std::move(checks);
        s.kv = {std::move(kv0), std::move(kv1)};
        return s;
    };
    ConversationCheckpoint heavy, light;
    heavy.ids.assign(8, 7);
    heavy.gdn.assign(64, 'g');
    light.ids = heavy.ids;      // same id prefix, no state: the lightweight checkpoint of policy A-prime
    auto seg0 = [&] { return image(60, {heavy}, layer(64, 0, 16, 'A'), layer(64, 0, 0, 'a')); };
    auto seg1 = [&] { return image(64, {light}, layer(8, 56, 2, 'B'), layer(8, 56, 0, 'b')); };
    auto seg2 = [&] { return image(68, {light}, layer(8, 64, 2, 'C'), layer(8, 64, 0, 'c')); };
    const auto cell_at = [](const ConversationKv& kv, size_t row) {
        std::string out;
        kv.k.visit(row * 8, 8, [&](const uint8_t* p, size_t n, size_t) { out.assign((const char*) p, n); return true; });
        return out;
    };
    const auto pooled_at = [](const ConversationKv& kv, size_t row) {
        std::string out;
        kv.pooled.visit(row * 12, 12, [&](const uint8_t* p, size_t n, size_t) { out.assign((const char*) p, n); return true; });
        return out;
    };
    {
        // Happy path: a complete base plus two deltas; the later segment shadows the earlier one where they meet.
        std::vector<SavedConversation> segs;
        segs.push_back(seg0()); segs.push_back(seg1()); segs.push_back(seg2());
        SavedConversation m;
        check(conversation_journal_merge(m, std::move(segs), error), "a base and two deltas merge");
        check(m.kv[0].cells == 72 && m.kv[0].row_base == 0 && m.kv[0].pooled_rows == 18, "merged extent");
        check(m.kv[1].cells == 72 && m.kv[1].pooled_rows == 0, "the merged draft layer keeps no indexer rows");
        check(m.kv[0].k.size() == 72 * 8 && m.kv[0].pooled.size() == 18 * 12, "merged payload sizes");
        check(m.live.ids.size() == 68, "live ids come from the newest segment");
        check(m.checkpoints.size() == 1 && m.checkpoints[0].gdn == heavy.gdn, "checkpoint bytes come from the base");
        check(cell_at(m.kv[0], 0) == std::string(8, 'A') && cell_at(m.kv[0], 55) == std::string(8, 'A'), "base rows kept");
        check(cell_at(m.kv[0], 56) == std::string(8, 'B') && cell_at(m.kv[0], 63) == std::string(8, 'B'), "delta 1 lands");
        check(cell_at(m.kv[0], 64) == std::string(8, 'C') && cell_at(m.kv[0], 71) == std::string(8, 'C'), "delta 2 lands");
        check(pooled_at(m.kv[0], 13) == std::string(12, char('A' + 2)), "base indexer rows kept");
        check(pooled_at(m.kv[0], 14) == std::string(12, char('B' + 2)), "delta 1 indexer rows land");
        check(pooled_at(m.kv[0], 16) == std::string(12, char('C' + 2)), "the later delta shadows the base indexer rows");
        check(pooled_at(m.kv[0], 17) == std::string(12, char('C' + 2)), "the last delta's own indexer rows land");
        char buf[32];
        check(m.kv[0].k.read(buf, 63 * 8, 16) && buf[7] == 'B' && buf[8] == 'C', "one read crossing a segment seam");
        check(m.kv[0].pooled.read(buf, 15 * 12, 24) && buf[11] == char('B' + 2) && buf[12] == char('C' + 2),
              "one indexer read crossing a segment seam");
    }
    {   // A single segment is the v1 case: taken as it stands.
        std::vector<SavedConversation> one;
        one.push_back(seg0());
        SavedConversation m;
        check(conversation_journal_merge(m, std::move(one), error) && m.kv[0].cells == 64, "single segment passes through");
    }
    {   // Refusals: a hole in the extent, indexer rows missing, a base that is not complete, a geometry break.
        std::vector<SavedConversation> segs;
        segs.push_back(seg0()); segs.push_back(seg1());
        segs.push_back(image(68, {light}, layer(4, 68, 1, 'C'), layer(4, 68, 0, 'c')));
        SavedConversation m;
        check(!conversation_journal_merge(m, std::move(segs), error), "a hole in the extent is refused");
    }
    {
        std::vector<SavedConversation> segs;
        segs.push_back(seg0()); segs.push_back(seg1());
        segs.push_back(image(68, {light}, layer(8, 64, 1, 'C'), layer(8, 64, 0, 'c')));   // cells advance, one row short
        SavedConversation m;
        check(!conversation_journal_merge(m, std::move(segs), error), "missing indexer rows are refused");
    }
    {
        auto base = seg0();
        base.kv[0].row_base = 8;
        std::vector<SavedConversation> segs;
        segs.push_back(std::move(base)); segs.push_back(seg1());
        SavedConversation m;
        check(!conversation_journal_merge(m, std::move(segs), error), "a base segment with a row base is refused");
    }
    {
        auto d = seg1();
        d.kv[0].idx_dim = 4;
        std::vector<SavedConversation> segs;
        segs.push_back(seg0()); segs.push_back(std::move(d));
        SavedConversation m;
        check(!conversation_journal_merge(m, std::move(segs), error), "a segment with another geometry is refused");
    }
    fs::remove_all(root);
    std::puts("conversation_journal_test passed");
}
