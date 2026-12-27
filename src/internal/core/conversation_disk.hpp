// SPDX-License-Identifier: MIT
#pragma once
// Disposable by default; optional restart-persistent tier. Only matching metadata stays in RAM.
#include "internal/core/conversation_cache.hpp"
#include "internal/core/conversation_disk_index.hpp"
#include "internal/core/conversation_file.hpp"
#include <filesystem>
#include <functional>
#include <cstdio>
#include <stdexcept>
#include <string>
#include <algorithm>
#if defined(__linux__)
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace kv_journal::core {
// kv-journal F4: manifest of an asynchronous transfer in the staging directory.  Written durably
// before the stage files; if the process dies before the transfer is committed, a later
// persistent open validates every stage file and commits the transfer instead of dropping it.
namespace staging_manifest {
inline constexpr uint64_t magic = 0x314e414d504a564bull; // "KVJPMAN1"
inline constexpr uint64_t version = 1;
struct Info {
    bool journal = false, mirror = false;
    uint64_t estimate = 0, base_serial = 0;
    int64_t from_tokens = 0;
    std::vector<std::pair<int64_t, int64_t>> rows;
    uint64_t model = 0, config = 0;
    uint64_t stages = 0;
};
inline std::vector<uint8_t> encode(const Info& m) {
    disk_index::Codec c;
    c.put(magic); c.put(version); c.put(m.journal ? 1 : 0); c.put(m.mirror ? 1 : 0);
    c.put(m.estimate); c.put(m.base_serial); c.put((uint64_t) m.from_tokens);
    c.put(m.rows.size());
    for (const auto& row : m.rows) { c.put((uint64_t) row.first); c.put((uint64_t) row.second); }
    c.put(m.model); c.put(m.config); c.put(m.stages);
    c.put(disk_index::hash(c.b, c.b.size()));
    return std::move(c.b);
}
} // namespace staging_manifest

class ConversationDiskCache {
public:
    // journal-kv: one entry's chain is one complete image (seg0, stage-k.bin) plus delta segments
    // (stage-k-segN.bin, N >= 1), each covering the K/V rows [row_base, row_base + cells) that new
    // tokens added.  Later segments may overlap an earlier one by less than a page; the reader
    // overlays them in order.
    struct Segment {
        int64_t row_base = 0;
        int64_t cells = 0;
        uint64_t bytes = 0;
    };
    struct Entry {
        uint64_t serial = 0, used = 0, bytes = 0;
        bool cvec = true;
        ConversationCheckpoint live;
        std::vector<ConversationCheckpoint> checkpoints;
        std::vector<std::string> files;
        // journal-kv: per stage, its segment chain.  Empty for an entry written whole by store() (v1
        // index, one complete file per stage); non-empty once appends turned it into a journal entry.
        std::vector<std::vector<Segment>> chain;
        // P1-b: lengths of prefixes this entry shares with OTHER conversations, ascending. A
        // length is enough because it is a prefix of live.ids, which the index already stores,
        // so a boundary costs 8 bytes instead of a whole checkpoint. Written only in a v3 index.
        std::vector<int64_t> shared;
        std::filesystem::path dir;
        bool journal() const { return !chain.empty(); }
    };
    struct Match { uint64_t serial = 0; int64_t tokens = 0; bool live = false; };
    ConversationDiskCache() = default;
    ConversationDiskCache(const ConversationDiskCache&) = delete;
    ConversationDiskCache& operator=(const ConversationDiskCache&) = delete;
    ~ConversationDiskCache() { close(); }
    bool open(const std::string& root, uint64_t budget, int64_t min_tokens, std::string& error,
              bool persistent = false, uint64_t compatibility = 0, uint64_t max_tokens = 1048576,
              size_t max_shared = 16, int64_t min_shared_spacing = 1024) {
        close();
        if (root.empty() || !budget) return true;
#if defined(__linux__)
        try {
            namespace fs = std::filesystem;
            fs::path base(root);
            if (fs::create_directories(base)) fs::permissions(base, fs::perms::owner_all);
            struct stat st{};
            if (::lstat(root.c_str(), &st) || !S_ISDIR(st.st_mode) || st.st_uid != ::getuid() || (st.st_mode & 0022))
                throw std::runtime_error("cache root must be an owned directory without group/other write access");
            lock_ = ::open((base / ".lock").c_str(), O_RDWR | O_CREAT | O_NOFOLLOW | O_CLOEXEC, 0600);
            if (lock_ < 0 || ::flock(lock_, LOCK_EX | LOCK_NB))
                throw std::runtime_error("cache root is unavailable or already used by another engine");
            for (const auto& item : fs::directory_iterator(base))
                if (item.path().filename().string().rfind("run-", 0) == 0) {
                    fs::remove_all(item.path());
                    std::fprintf(stderr, "strata serve: disk cache: removed stale %s\n", item.path().filename().c_str());
                }
            persistent_ = persistent; compatibility_ = compatibility; max_tokens_ = max_tokens;
            run_ = base / (persistent ? "persistent" : "run-" + std::to_string(::getpid()));
            if (fs::exists(fs::symlink_status(run_))) {
                struct stat rs{};
                if (::lstat(run_.c_str(), &rs) || !S_ISDIR(rs.st_mode) || rs.st_uid != ::getuid() || (rs.st_mode & 0022))
                    throw std::runtime_error("persistent cache directory ownership/type");
            } else if (!fs::create_directory(run_)) throw std::runtime_error("create cache directory");
            fs::permissions(run_, fs::perms::owner_all);
            if (!persistent_) std::filesystem::remove_all(staging_path());
            budget_ = budget; min_tokens_ = min_tokens;
            max_shared_ = max_shared > 64 ? 64 : max_shared;         // the read side refuses more
            min_shared_spacing_ = min_shared_spacing < 1 ? 1 : min_shared_spacing;
            if (persistent_) {
                disk_index::sync_dir(base);
                recover();
                recover_staging();
            }
            return true;
        } catch (const std::exception& e) { error = e.what(); close(); return false; }
#else
        error = "the disposable disk cache currently requires Linux";
        return false;
#endif
    }
    bool persistent() const { return persistent_; }
    bool enabled() const { return budget_ != 0; }
    bool wants(size_t n) const { return enabled() && n >= (uint64_t) min_tokens_; }
    uint64_t bytes() const { return bytes_; }
    size_t size() const { return entries_.size(); }
    const Entry* find(uint64_t serial) const {
        for (const auto& e : entries_) if (e.serial == serial) return &e;
        return nullptr;
    }
    template<class Token> Match best(const std::vector<Token>& ids, const std::vector<ConversationImageKey>& imgs,
                                     bool cvec) const {
        Match m; uint64_t last = 0;
        if (!enabled()) return m;
        for (const auto& e : entries_) {
            if (e.cvec != cvec) continue;
            auto consider = [&](const ConversationCheckpoint& cp, bool live) {
                const auto n = conversation_prefix(cp, ids, imgs);
                if (n > m.tokens || (n > 0 && n == m.tokens && e.used > last)) {
                    m = {e.serial, n, live}; last = e.used;
                }
            };
            consider(e.live, true);
            for (const auto& cp : e.checkpoints) consider(cp, false);
            // P1-b: length-only shared prefixes. Valid because they are prefixes of live.ids,
            // which the index stores; same rule as a checkpoint - the query must be strictly
            // longer than the boundary, its last token opens the next verify window.
            for (const auto n : e.shared) {
                if (n <= m.tokens || n <= 0 || (size_t)n >= ids.size() || (size_t)n > e.live.ids.size()) continue;
                if (!std::equal(e.live.ids.begin(), e.live.ids.begin() + (size_t)n, ids.begin())) continue;
                m = {e.serial, n, false}; last = e.used;
            }
        }
        return m;
    }
    void guard(uint64_t serial) { guarded_ = serial; }
    void unguard() { guarded_ = 0; }
    // journal-kv: the file of one segment of a stage's chain (segment 0 is the complete base image).
    static std::filesystem::path segment_path(const Entry& e, size_t stage, size_t index) {
        const auto dir = e.dir;
        return stage < e.files.size() && index == 0 ? std::filesystem::path(e.files[stage])
            : dir / ("stage-" + std::to_string(stage) + "-seg" + std::to_string(index) + ".bin");
    }
    void touch(uint64_t serial) {
        for (auto& e : entries_) if (e.serial == serial) {
            e.used = ++clock_;
            if (persistent_) try { write_index(e); } catch(const std::exception& x) {
                std::fprintf(stderr,"strata serve: disk cache: LRU index update failed: %s\n",x.what());
            }
        }
    }
    void set_prefer_keep(std::function<bool(const Entry&)> keep) { prefer_keep_ = std::move(keep); }
    // P1-b: normalize the boundary lengths a caller declares for this conversation. They are
    // usable without storing their ids because they are prefixes of live.ids, which the index
    // already records; what must be bounded is how many, so a long conversation cannot
    // re-grow the index this feature exists to keep small.
    std::vector<int64_t> normalise_shared(const std::vector<int64_t>& in, int64_t live_tokens) const {
        std::vector<int64_t> all;
        for (const auto n : in) if (n > 0 && n < live_tokens) all.push_back(n);
        std::sort(all.begin(), all.end());
        all.erase(std::unique(all.begin(), all.end()), all.end());
        // Keep the deepest boundary, then the next one at least min_shared_spacing_ below it.
        std::vector<int64_t> kept;
        for (auto it = all.rbegin(); it != all.rend(); ++it)
            if (kept.empty() || kept.front() - *it >= min_shared_spacing_) kept.insert(kept.begin(), *it);
        if (kept.size() > max_shared_) kept.erase(kept.begin(), kept.end() - (ptrdiff_t)max_shared_);
        if (kept.size() != all.size())
            std::fprintf(stderr, "strata serve: persistent disk cache: shared prefixes trimmed %zu -> %zu"
                               " (spacing %lld, cap %zu)\n", all.size(), kept.size(),
                         (long long)min_shared_spacing_, max_shared_);
        return kept;
    }
    Entry* entry_for(const std::vector<int32_t>& ids, const std::vector<ConversationImageKey>& imgs,
                     const std::vector<ConversationCheckpoint>& checks, bool cvec) {
        const auto* cp = session_checkpoint(checks);
        for (auto& e : entries_) if(e.cvec==cvec && e.live.ids==ids && e.live.imgs==imgs &&
            ((!cp && e.checkpoints.empty()) || (cp && e.checkpoints.size()==1 &&
             e.checkpoints[0].ids==cp->ids && e.checkpoints[0].imgs==cp->imgs))) return &e;
        return nullptr;
    }
    bool contains(const std::vector<int32_t>& ids, const std::vector<ConversationImageKey>& imgs,
                  const std::vector<ConversationCheckpoint>& checks, bool cvec) {
        if (auto* e = entry_for(ids, imgs, checks, cvec)) { touch(e->serial); return true; }
        return false;
    }
    void erase(uint64_t serial, const char* reason) {
        for (auto it = entries_.begin(); it != entries_.end(); ++it) if (it->serial == serial) {
            std::error_code ec;
            std::filesystem::remove_all(it->dir, ec);
            if (ec) {
                budget_ = 0;
                std::fprintf(stderr, "strata serve: disk cache disabled: cannot remove entry (%s)\n", ec.message().c_str());
            }
            std::fprintf(stderr, "strata serve: disk cache: removed %zu tokens, %llu bytes (%s)\n",
                         it->live.ids.size(), (unsigned long long) it->bytes, reason);
            bytes_ -= it->bytes; entries_.erase(it);
            if (persistent_ && !ec) try { disk_index::sync_dir(run_); } catch (const std::exception& x) {
                std::fprintf(stderr,"strata serve: disk cache: deletion flush failed: %s\n",x.what());
            }
            return;
        }
    }
    void clear() { while (!entries_.empty()) erase(entries_.back().serial, "flush"); }
    // Main-thread reservation includes an in-flight asynchronous group.
    std::filesystem::path staging_path() const { return run_ / "async-pending"; }
    bool reserve(uint64_t estimate, std::string& error) {
        if (!enabled()) { error = "disk cache disabled"; return false; }
        if (estimate > budget_) { error = "snapshot exceeds disk budget"; return false; }
        while (bytes_ > budget_ - estimate && !entries_.empty()) {
            auto oldest = entries_.end();
            for (auto it = entries_.begin(); it != entries_.end(); ++it) {
                if (it->serial == guarded_) continue;
                const bool keep = prefer_keep_ && prefer_keep_(*it);
                const bool old_keep = oldest != entries_.end() && prefer_keep_ && prefer_keep_(*oldest);
                if (oldest == entries_.end() || (old_keep && !keep) || (keep == old_keep && it->used < oldest->used)) oldest = it;
            }
            if (oldest == entries_.end()) { error = "no room beside incoming conversation"; return false; }
            erase(oldest->serial, "LRU capacity");
            if (!enabled()) { error = "disk eviction failed"; return false; }
        }
        return true;
    }
    // writer(file, stage, bytes, error). No entry is visible until every stage succeeds.
    bool store(const std::vector<int32_t>& ids, const std::vector<ConversationImageKey>& imgs,
               const std::vector<ConversationCheckpoint>& checks, bool cvec, size_t stages, uint64_t estimate,
               const std::function<bool(const std::string&, size_t, size_t&, std::string&)>& writer,
               std::string& error, bool mirror = false, std::vector<int64_t> shared = {}) {
        if (!enabled() || (!mirror && !wants(ids.size()))) return false;
        if (!shared.empty()) shared = normalise_shared(shared, (int64_t)ids.size());
        if (persistent_ && contains(ids, imgs, checks, cvec)) {
            // Re-parking the same conversation rewrites nothing, but its shared head can be
            // declared after the first park: update the boundary list in place then.
            if (!shared.empty())
                if (auto* e = entry_for(ids, imgs, checks, cvec)) { e->shared = shared; write_index(*e); }
            return true;
        }
        std::filesystem::path pending;
        try {
            // The index this entry ends with records ids at 4 bytes each plus one session checkpoint, and it is
            // fully determined before any snapshot byte is written: reserve it up front instead of hoping the
            // snapshot's per-stage margin covers it (store_journal already reserves exactly this; a whole write
            // above ~130k tokens failed here with "disk index exceeded reservation").
            if (persistent_) {
                Entry probe; probe.cvec = cvec;
                probe.live.ids = ids; probe.live.imgs = imgs;
                if (const auto* cp = session_checkpoint(checks)) {
                    probe.checkpoints.emplace_back();
                    probe.checkpoints.back().ids = cp->ids; probe.checkpoints.back().imgs = cp->imgs;
                }
                probe.shared = shared;   // the index size depends on it: include it in the reservation
                // Only value-bearing fields (serial, used, files.size, bytes) differ from the real index, and
                // their widths are constant, so this size is exact; +64 covers any format drift.
                estimate += index_bytes(probe).size() + 64;
            }
            if (!reserve(estimate, error)) return false;
            Entry e; e.serial = ++serial_; e.used = ++clock_; e.cvec = cvec;
            e.live.ids = ids; e.live.imgs = imgs;
            if (const auto* cp = session_checkpoint(checks)) {
                e.checkpoints.emplace_back(); e.checkpoints.back().ids = cp->ids; e.checkpoints.back().imgs = cp->imgs;
            }
            e.shared = shared;
            pending = run_ / std::to_string(e.serial);
            if (!std::filesystem::create_directory(pending)) throw std::runtime_error("cache entry directory exists");
            std::filesystem::permissions(pending,std::filesystem::perms::owner_all); e.dir = pending;
            for (size_t k = 0; k < stages; ++k) {
                auto path = (pending / ("stage-" + std::to_string(k) + ".bin")).string();
                size_t bytes = 0;
                if (!writer(path, k, bytes, error)) throw std::runtime_error(error);
                if (bytes > estimate - e.bytes) throw std::runtime_error("snapshot exceeded reservation");
                e.bytes += bytes; e.files.push_back(std::move(path));
            }
            if (persistent_) {
                const auto index_size = index_bytes(e).size();
                if (index_size > estimate - e.bytes) throw std::runtime_error("disk index exceeded reservation");
                e.bytes += index_size;
                write_index(e);
                disk_index::sync_dir(run_);
            }
            // Replace an identical or strictly extended saved branch only after the new one is complete.
            std::vector<uint64_t> replaced;
            for (const auto& old : entries_) if (old.cvec == cvec && old.serial != guarded_) {
                auto covered = [&](const ConversationCheckpoint& cp) {
                    return conversation_covers(e.live, cp.ids, cp.imgs) ||
                        std::any_of(e.checkpoints.begin(), e.checkpoints.end(), [&](const auto& c) {
                            return conversation_covers(c, cp.ids, cp.imgs);
                        });
                };
                if (covered(old.live) && std::all_of(old.checkpoints.begin(), old.checkpoints.end(), covered))
                    replaced.push_back(old.serial);
            }
            for (auto serial : replaced) erase(serial, "superseded");
            if (!enabled()) throw std::runtime_error("disk eviction failed");
            const auto added = e.bytes;
            entries_.push_back(std::move(e)); bytes_ += added;
            return true;
        } catch (const std::exception& e) {
            error = e.what();
            if (!pending.empty()) { std::error_code ec; std::filesystem::remove_all(pending, ec); }
            return false;
        }
    }
    // journal-kv: the entry a delta may extend, or null.  Same cvec; the entry's live ids a strict prefix of
    // the new ones (an edit or rewind is not a prefix, and falls back to a whole write); the same images on
    // the shared prefix; every checkpoint it holds still covered; and room under the compaction rule (more
    // than 32 segments, or the deltas past half the base, rewrite the entry whole).  `incoming` is the
    // delta's expected bytes, so the rule is checked before the capture is worth taking.
    // `why`, optional, names the first rule that refused: an A/B of the journal cannot tell what ran
    // from the whole-write fallback alone, which was silent for every rule but the byte budget one.
    const Entry* extensible(const std::vector<int32_t>& ids, const std::vector<ConversationImageKey>& imgs,
                            bool cvec, int64_t from_tokens, uint64_t incoming = 0, std::string* why = nullptr) const {
        auto refuse = [why](const std::string& r) { if (why && why->empty()) *why = r; };
        if (!enabled() || from_tokens < 1 || (int64_t) ids.size() <= from_tokens)
            { refuse("the split point is not inside the conversation"); return nullptr; }
        const Entry* hit = nullptr;
        bool length_seen = false;
        for (const auto& e : entries_) {
            if ((int64_t) e.live.ids.size() != from_tokens) continue;
            length_seen = true;
            if (e.serial == guarded_) { refuse("journal base entry is in use"); continue; }
            if (e.cvec != cvec) { refuse("journal base entry has different steering"); continue; }
            if (!std::equal(e.live.ids.begin(), e.live.ids.end(), ids.begin()))
                { refuse("the conversation does not extend the entry"); continue; }
            // Images anchored in the shared prefix must be the same list; one anchored past it is new.
            std::vector<ConversationImageKey> shared;
            for (const auto& im : imgs) if (im.start < from_tokens) shared.push_back(im);
            if (e.live.imgs != shared) { refuse("images differ on the shared prefix"); continue; }
            bool covered = true;
            for (const auto& cp : e.checkpoints)
                if (!conversation_covers(e.live, cp.ids, cp.imgs)) { covered = false; break; }
            if (!covered) { refuse("a checkpoint of the base entry is no longer covered"); continue; }
            if (chain_segments(e) + 1 > journal_max_segments)
                { refuse("the entry's chain already holds " + std::to_string(journal_max_segments) + " segments"); continue; }
            const uint64_t base = chain_base_bytes(e);
            if (!base) { refuse("the base entry reports no size"); continue; }
            if (chain_delta_bytes(e) + incoming > base / 2)
                { refuse("the entry's deltas pass half of its base"); continue; }
            if (!hit || e.used > hit->used) hit = &e;
        }
        if (!hit && why && why->empty() && !length_seen) *why = "no disk entry holds this conversation's prefix";
        return hit;
    }
    // journal-kv: the same choice with no known split point: every entry whose conversation is a strict prefix of
    // `ids` is a candidate, and `from_tokens` comes back as the winner's own length.
    const Entry* extensible_prefix(const std::vector<int32_t>& ids, const std::vector<ConversationImageKey>& imgs,
                                   bool cvec, int64_t& from_tokens, uint64_t incoming = 0,
                                   std::string* why = nullptr) const {
        const Entry* best = nullptr;
        for (const auto& e : entries_) {
            const int64_t n = (int64_t) e.live.ids.size();
            if (n < 1 || n >= (int64_t) ids.size()) continue;
            const Entry* cand = extensible(ids, imgs, cvec, n, incoming, why);
            if (cand && (!best || cand->used > best->used)) { best = cand; from_tokens = n; }
        }
        if (!best && why && why->empty()) *why = "no disk entry holds this conversation's prefix";
        return best;
    }
    // journal-kv: append one delta segment per stage to an existing complete entry.  Only the appended
    // bytes are reserved and the base file is never rewritten; `rows` carries each stage's (row_base, cells)
    // of the delta.  The writer renames each segment into the entry directory, and the v2 index is rewritten
    // after every stage landed: a cut before that leaves segment files the index does not list, which
    // recover() removes, so the previous chain stays whole.
    bool store_journal(const std::vector<int32_t>& ids, const std::vector<ConversationImageKey>& imgs,
                       const std::vector<ConversationCheckpoint>& checks, bool cvec, uint64_t base_serial,
                       int64_t from_tokens, const std::vector<std::pair<int64_t, int64_t>>& rows,
                       uint64_t estimate,
                       const std::function<bool(const std::string&, size_t, size_t&, std::string&)>& writer,
                       std::string& error, bool mirror = false, std::vector<int64_t> shared = {}) {
        if (!enabled() || (!mirror && !wants(ids.size()))) return false;
        if (persistent_ && contains(ids, imgs, checks, cvec)) return true;
        if (!shared.empty()) shared = normalise_shared(shared, (int64_t)ids.size());
        Entry* p = nullptr;
        for (auto& e : entries_) if (e.serial == base_serial) p = &e;
        if (!p) { error = "journal base entry is gone"; return false; }
        if (p->serial == guarded_) { error = "journal base entry is in use"; return false; }
        const Entry* ok = extensible(ids, imgs, cvec, from_tokens, estimate);
        if (!ok || ok->serial != base_serial) { error = "journal base entry cannot be extended"; return false; }
        const size_t stages = p->files.size();
        if (stages < 1 || rows.size() != stages) { error = "journal stage count differs"; return false; }
        const int64_t base_cells = ((from_tokens + journal_page - 1) / journal_page) * journal_page;
        int64_t extent = -1;
        for (size_t k = 0; k < stages; ++k) {
            const int64_t rb = rows[k].first, cells = rows[k].second;
            if (cells <= 0 || rb < 0 || cells > INT64_MAX - rb ||   // the sums below must not overflow
                (rb != base_cells && rb != base_cells - journal_page) ||
                rb + cells < base_cells) { error = "journal delta rows do not continue the chain"; return false; }
            if (extent < 0) extent = rb + cells;
            else if (rb + cells != extent) { error = "journal stages disagree on the extent"; return false; }
        }
        {
            const uint64_t prev = guarded_;
            guarded_ = base_serial;
            const bool room = reserve(estimate, error);
            guarded_ = prev;
            if (!room) return false;
        }
        const size_t first = chain_segments(*p);
        if (first + 1 > journal_max_segments) { error = "journal compaction due"; return false; }
        std::vector<std::string> written;
        std::vector<uint64_t> sizes(stages, 0);
        Entry old = *p;                          // rollback copy (kept only until the commit lands)
        try {
            uint64_t added = 0;
            for (size_t k = 0; k < stages; ++k) {
                const auto dest = (p->dir / ("stage-" + std::to_string(k) + "-seg" + std::to_string(first) + ".bin")).string();
                size_t bytes = 0;
                if (!writer(dest, k, bytes, error)) throw std::runtime_error(error.empty() ? "journal segment write failed" : error);
                if (bytes == 0 || bytes > estimate - added) throw std::runtime_error("journal segment exceeded reservation");
                written.push_back(dest); sizes[k] = bytes; added += bytes;
            }
            if (chain_delta_bytes(old) + sizes[0] > chain_base_bytes(old) / 2) throw std::runtime_error("journal compaction due");
            Entry next = old;
            std::vector<std::vector<Segment>> chain(stages);
            for (size_t k = 0; k < stages; ++k) {
                if (old.chain.empty()) {
                    std::error_code ec;
                    const auto size0 = (uint64_t) std::filesystem::file_size(old.files[k], ec);
                    if (ec || !size0) throw std::runtime_error("journal base file is unreadable");
                    chain[k].push_back({0, base_cells, size0});
                } else {
                    if (old.chain[k].size() != first) throw std::runtime_error("journal chain changed under the capture");
                    chain[k] = old.chain[k];
                }
                chain[k].push_back({rows[k].first, rows[k].second, sizes[k]});
            }
            std::swap(next.chain, chain);
            next.live.ids = ids; next.live.imgs = imgs;
            next.checkpoints.clear();
            if (const auto* cp = session_checkpoint(checks)) {
                next.checkpoints.emplace_back();
                next.checkpoints.back().ids = cp->ids; next.checkpoints.back().imgs = cp->imgs;
            }
            // An append may declare the shared head of the conversation it extends; the
            // boundaries a whole write stored stay unless this call names new ones.
            if (!shared.empty()) next.shared = shared;
            next.used = ++clock_;
            uint64_t total = persistent_ ? index_bytes(next).size() : 0;
            for (const auto& st : next.chain) for (const auto& seg : st) total += seg.bytes;
            if (total > old.bytes + estimate) throw std::runtime_error("journal entry exceeded reservation");
            next.bytes = total;
            disk_index::WriteStatus published;
            if (persistent_) published = write_index(next);
            bytes_ = bytes_ - old.bytes + next.bytes;
            *p = std::move(next);
            if (persistent_ && !published.durable) { error = "index published but directory flush failed"; return false; }
            // The entries the extended conversation now covers go, exactly as a whole store would drop them.
            std::vector<uint64_t> replaced;
            for (const auto& other : entries_) if (other.serial != base_serial && other.serial != guarded_ && other.cvec == cvec) {
                auto covered = [&](const ConversationCheckpoint& cp) {
                    return conversation_covers(p->live, cp.ids, cp.imgs) ||
                        std::any_of(p->checkpoints.begin(), p->checkpoints.end(), [&](const auto& c) {
                            return conversation_covers(c, cp.ids, cp.imgs);
                        });
                };
                if (covered(other.live) && std::all_of(other.checkpoints.begin(), other.checkpoints.end(), covered))
                    replaced.push_back(other.serial);
            }
            for (auto serial : replaced) erase(serial, "superseded");
            return true;
        } catch (const std::exception& e) {
            error = e.what();
            *p = std::move(old);
            for (const auto& file : written) {
                std::error_code ec; std::filesystem::remove(file, ec);
            }
            return false;
        }
    }
    // kv-journal F4: after a crash, a persistent open validates the staged transfer and commits it
    // through the normal store/store_journal path (atomic renames + index rewrite); an incomplete or
    // corrupt transfer is removed with a log line, never committed partially.
    void recover_staging() {
#if defined(__linux__)
        namespace fs = std::filesystem;
        const auto dir = staging_path();
        std::error_code ec;
        if (!fs::exists(dir, ec)) return;
        auto drop = [&](const std::string& why) {
            std::fprintf(stderr, "strata serve: disk cache: discard pending transfer: %s\n", why.c_str());
            std::error_code e2;
            fs::remove_all(dir, e2);
        };
        try {
            auto c = disk_index::read(dir / "manifest.bin");
            const auto size = c.b.size();
            c.at = size - 8;
            const auto checksum = c.get();
            c.b.resize(size - 8);
            c.at = 0;
            if (disk_index::hash(c.b, c.b.size()) != checksum) throw std::runtime_error("manifest checksum");
            if (c.get() != staging_manifest::magic) throw std::runtime_error("manifest magic");
            if (c.get() != staging_manifest::version) throw std::runtime_error("manifest version");
            const bool journal = c.get() != 0;
            const bool mirror = c.get() != 0;
            const uint64_t estimate = c.get();
            const uint64_t base_serial = c.get();
            const int64_t from_tokens = (int64_t) c.get();
            const uint64_t row_count = c.get();
            if (row_count > 16) throw std::runtime_error("manifest rows");
            std::vector<std::pair<int64_t, int64_t>> rows;
            for (uint64_t i = 0; i < row_count; ++i) {
                const auto rb = (int64_t) c.get();
                const auto cells = (int64_t) c.get();
                rows.push_back({rb, cells});
            }
            const SessionFileIdentity ident{c.get(), c.get()};
            const uint64_t stages = c.get();
            if (stages < 1 || stages > 8) throw std::runtime_error("manifest stages");
            if (c.at != c.b.size()) throw std::runtime_error("manifest trailing bytes");

            std::vector<SavedConversation> parts;
            for (uint64_t k = 0; k < stages; ++k) {
                SavedConversation part;
                size_t bytes = 0;
                std::string err;
                const auto path = (dir / (std::to_string(k) + ".bin")).string();
                if (!session_file_read(path, ident, part, bytes, err))
                    throw std::runtime_error("stage " + std::to_string(k) + " invalid: " + err);
                parts.push_back(std::move(part));
            }
            const SavedConversation& main = parts[0];
            for (uint64_t k = 1; k < stages; ++k) {
                if (parts[k].live.ids != main.live.ids || parts[k].live.imgs != main.live.imgs ||
                    parts[k].cvec != main.cvec || parts[k].geometry != main.geometry)
                    throw std::runtime_error("stage metadata differs");
            }
            auto rename_stage = [&](const std::string& dest, size_t k, size_t& bytes, std::string& error) {
                std::error_code e2;
                fs::rename(dir / (std::to_string(k) + ".bin"), dest, e2);
                if (e2) { error = e2.message(); return false; }
                bytes = (size_t) fs::file_size(dest, e2);
                if (e2) { error = e2.message(); return false; }
                return true;
            };
            std::string error;
            const bool ok = journal
                ? store_journal(main.live.ids, main.live.imgs, main.checkpoints, main.cvec, base_serial,
                                from_tokens, rows, estimate, rename_stage, error, mirror)
                : store(main.live.ids, main.live.imgs, main.checkpoints, main.cvec, stages, estimate,
                        rename_stage, error, mirror);
            if (!ok) { drop("commit failed: " + error); return; }
            std::error_code e3;
            fs::remove_all(dir, e3);
            std::fprintf(stderr, "strata serve: persistent disk cache: recovered pending %s (%zu tokens)\n",
                         journal ? "journal segment" : "whole snapshot", main.live.ids.size());
        } catch (const std::exception& x) {
            drop(x.what());
        }
#endif
    }
private:
    // journal-kv: chain shapes of an entry (a v1 entry is one segment whose rows start at 0 and whose
    // cells the base image itself carries; its file size is read on demand, only when extending).
    static size_t chain_segments(const Entry& e) { return e.chain.empty() ? 1 : e.chain[0].size(); }
    static uint64_t chain_delta_bytes(const Entry& e) {
        uint64_t n = 0;
        if (!e.chain.empty()) for (size_t i = 1; i < e.chain[0].size(); ++i) n += e.chain[0][i].bytes;
        return n;
    }
    uint64_t chain_base_bytes(const Entry& e) const {
        if (!e.chain.empty()) return e.chain[0][0].bytes;
        if (e.files.empty()) return 0;
        std::error_code ec;
        const auto n = std::filesystem::file_size(e.files[0], ec);
        return ec ? 0 : (uint64_t) n;
    }
    // journal-kv: a chain with >= 1 segment per stage is written with the v2 index (it carries the
    // chain); the default path keeps the v1 bytes exactly as before.
    static constexpr uint64_t index_magic_v1 = 0x31584944564b5453ull;
    static constexpr uint64_t index_magic_v2 = 0x00325849564b5453ull;   // "STKVIX2"
    static constexpr uint64_t index_magic_v3 = 0x00335849564b5453ull;   // "STKVIX3"
    static constexpr uint64_t index_magic_v4 = 0x00345849564b5453ull;   // "STKVIX4"
    static constexpr size_t journal_max_segments = 32;                  // compact at 33
    static constexpr int64_t journal_page = 4;                          // one KV page = qsa_real_shapes().page_size
    static const ConversationCheckpoint* session_checkpoint(const std::vector<ConversationCheckpoint>& checks) {
        // Same policy as the session-file path: with a pinned shared prefix in the chain, that
        // is the boundary the next conversations want, and a deeper periodic checkpoint past it
        // belongs to one conversation only. Without a pin this is the deepest, as before.
        return session_deepest_checkpoint(checks);
    }
    void close() noexcept {
        entries_.clear();
        if (!run_.empty()) {
            if (!persistent_) { std::error_code ec; std::filesystem::remove_all(run_, ec); }
            run_.clear();
        }
#if defined(__linux__)
        if (lock_ >= 0) { ::close(lock_); lock_ = -1; }
#endif
        budget_ = bytes_ = serial_ = clock_ = guarded_ = 0;
        persistent_ = false; prefer_keep_ = {};
        max_shared_ = 16; min_shared_spacing_ = 1024;
    }
    std::vector<uint8_t> index_bytes(const Entry& e) const {
        disk_index::Codec c;
        const bool chain = !e.chain.empty();
        const bool shared = !e.shared.empty();
        // The magic states which records follow, as v1/v2 already do: v3 adds the shared-prefix
        // record, v4 that record and the journal chain. Without boundaries the bytes stay v1/v2,
        // so an entry that does not use the feature stays readable by a library predating it.
        c.put(shared ? (chain ? index_magic_v4 : index_magic_v3) : (chain ? index_magic_v2 : index_magic_v1));
        c.put(compatibility_); c.put(e.serial); c.put(e.used);
        c.put(e.cvec ? 1 : 0); c.put(e.files.size()); c.put(e.bytes);
        c.checkpoint(e.live); c.put(e.checkpoints.size());
        for(const auto& cp:e.checkpoints)c.checkpoint(cp);
        if (chain) for (const auto& stage : e.chain) {
            c.put(stage.size());
            for (const auto& seg : stage) { c.put((uint64_t)seg.row_base); c.put((uint64_t)seg.cells); c.put(seg.bytes); }
        }
        if (shared) { c.put(e.shared.size()); for (const auto n : e.shared) c.put((uint64_t)n); }
        c.put(disk_index::hash(c.b,c.b.size()));return std::move(c.b);
    }
    disk_index::WriteStatus write_index(const Entry& e) const {
#if defined(__linux__)
        return disk_index::write_status(e.dir / "index.bin", index_bytes(e));
#else
        (void)e; return disk_index::WriteStatus{};
#endif
    }
    void recover() {
#if defined(__linux__)
        namespace fs=std::filesystem;
        uint64_t metadata=0;
        for(const auto& item:fs::directory_iterator(run_)) {
            if(item.path().filename()=="async-pending") continue; // kv-journal F4: recover_staging() handles it
            if(item.path().filename().string().rfind("quarantine-", 0) == 0) continue; // already quarantined on a previous open
            try {
                struct stat st{};
                if(::lstat(item.path().c_str(),&st)||!S_ISDIR(st.st_mode)||st.st_uid!=::getuid()||(st.st_mode&0022))
                    throw std::runtime_error("entry type/owner");
                auto c=disk_index::read(item.path()/"index.bin");
                const auto index_size=c.b.size();
                if(metadata+index_size>disk_index::max_bytes || entries_.size()>=4096)
                    throw std::runtime_error("index memory limit");
                c.at=c.b.size()-8;const auto checksum=c.get();c.b.resize(c.b.size()-8);c.at=0;
                if(disk_index::hash(c.b,c.b.size())!=checksum)throw std::runtime_error("index checksum");
                const auto magic=c.get();
                if(magic!=index_magic_v1 && magic!=index_magic_v2 && magic!=index_magic_v3 && magic!=index_magic_v4)
                    throw std::runtime_error("different model/build/configuration");
                // kv-journal F2: an entry from another model/build/configuration is not used by this
                // open, but it is NOT deleted: it stays on disk for the build that wrote it.  Reserve
                // its serial from the directory name so a new entry cannot collide with it.
                if(c.get()!=compatibility_) {
                    const auto name=item.path().filename().string();
                    if(!name.empty() && name.find_first_not_of("0123456789")==std::string::npos) {
                        try {
                            const auto other=std::stoull(name);
                            if(other && other!=UINT64_MAX) serial_=std::max(serial_,static_cast<uint64_t>(other));
                        } catch(const std::exception&) {}
                    }
                    std::fprintf(stderr,"strata serve: persistent disk cache: skip %s (different model/build/configuration), kept on disk\n",name.c_str());
                    continue;
                }
                const bool chain=magic==index_magic_v2||magic==index_magic_v4;
                const bool has_shared=magic==index_magic_v3||magic==index_magic_v4;
                Entry e;e.serial=c.get();e.used=c.get();const auto mode=c.get();const auto stages=c.get();e.bytes=c.get();
                if(!e.serial || e.serial==UINT64_MAX || e.used==UINT64_MAX || mode>1 || stages<1 || stages>8 ||
                   item.path().filename()!=std::to_string(e.serial))throw std::runtime_error("index geometry");
                e.cvec=mode!=0;e.dir=item.path();c.checkpoint(e.live,max_tokens_);
                if(e.live.ids.empty())throw std::runtime_error("empty entry");
                auto n=c.get();if(n>1)throw std::runtime_error("index checkpoint count");e.checkpoints.resize((size_t)n);
                for(auto& cp:e.checkpoints)c.checkpoint(cp,max_tokens_);
                if(chain) {
                    e.chain.resize(stages);
                    int64_t chain_extent = -1;   // the writer ends every stage at the same extent: check it here too
                    for(size_t k=0;k<stages;++k) {
                        auto count=c.get();
                        if(count<1 || count>journal_max_segments)throw std::runtime_error("journal segment count");
                        int64_t end=-1;
                        for(uint64_t i=0;i<count;++i) {
                            Segment seg;seg.row_base=(int64_t)c.get();seg.cells=(int64_t)c.get();seg.bytes=c.get();
                            if(seg.cells<=0 || seg.row_base<0 || seg.row_base>(int64_t)max_tokens_ ||
                               seg.cells>(int64_t)max_tokens_-seg.row_base)throw std::runtime_error("journal segment rows");
                            if(i==0) {
                                if(seg.row_base!=0)throw std::runtime_error("journal chain does not start at row 0");
                            } else if(seg.row_base!=end && seg.row_base!=end-journal_page) {
                                throw std::runtime_error("journal chain is not continuous");
                            }
                            if(seg.row_base+seg.cells<end)throw std::runtime_error("journal chain shrinks");
                            end=seg.row_base+seg.cells;
                            e.chain[k].push_back(seg);
                        }
                        if(e.chain[k].back().row_base+e.chain[k].back().cells!=end)
                            throw std::runtime_error("journal chain extent");
                        if(chain_extent<0) chain_extent=end;
                        else if(end!=chain_extent) throw std::runtime_error("journal stages disagree on the extent");
                    }
                }
                if(has_shared) {                     // P1-b: boundary lengths, ascending
                    const auto count=c.get();
                    if(count<1 || count>64)throw std::runtime_error("shared prefix count");
                    int64_t previous=0;
                    for(uint64_t i=0;i<count;++i) {
                        const int64_t n=(int64_t)c.get();
                        if(n<=previous || n>=(int64_t)e.live.ids.size())throw std::runtime_error("shared prefix length");
                        previous=n;e.shared.push_back(n);
                    }
                }
                if(c.at!=c.b.size())throw std::runtime_error("trailing disk index bytes");
                uint64_t total=index_size;
                std::vector<std::string> committed{e.dir/"index.bin"};
                for(size_t k=0;k<stages;++k) {
                    const auto segs=chain?e.chain[k].size():1;
                    for(size_t i=0;i<segs;++i) {
                        auto path=e.dir/(i==0?"stage-"+std::to_string(k)+".bin"
                                              :"stage-"+std::to_string(k)+"-seg"+std::to_string(i)+".bin");
                        struct stat part{};
                        if(::lstat(path.c_str(),&part)||!S_ISREG(part.st_mode)||part.st_nlink!=1||part.st_uid!=::getuid()||
                           (part.st_mode&0022)||part.st_size<=0 || (uint64_t)part.st_size>UINT64_MAX-total)
                            throw std::runtime_error("missing/invalid stage file");
                        if(chain && (uint64_t)part.st_size!=e.chain[k][i].bytes)
                            throw std::runtime_error("journal segment size");
                        total+=(uint64_t)part.st_size;committed.push_back(path.string());
                        if(i==0)e.files.push_back(path.string());
                    }
                }
                for(const auto& file:fs::directory_iterator(e.dir)) {
                    const auto name=file.path().filename().string();
                    if(name.rfind(".index-",0)==0) {fs::remove_all(file.path());continue;}
                    if(name=="index.bin" ||
                       std::find(committed.begin(),committed.end(),file.path().string())!=committed.end()) continue;
                    // A cut between the segment rename and the index rewrite leaves files the index does not
                    // list: drop them, the committed chain stays whole.
                    if(chain && name.rfind("stage-",0)==0 && name.find("-seg")!=std::string::npos) {
                        std::error_code ec;fs::remove(file.path(),ec);
                        std::fprintf(stderr,"strata serve: persistent disk cache: dropped uncommitted segment %s\n",name.c_str());
                        continue;
                    }
                    throw std::runtime_error("uncommitted file in entry");
                }
                if(total!=e.bytes || total>budget_)throw std::runtime_error("entry size/budget");
                if(total>UINT64_MAX-bytes_)throw std::runtime_error("cache size overflow");
                bytes_+=total;serial_=std::max(serial_,e.serial);clock_=std::max(clock_,e.used);
                metadata+=index_size;entries_.push_back(std::move(e));
            } catch(const std::exception& x) {
                std::fprintf(stderr,"strata serve: persistent disk cache: quarantine %s: %s\n",item.path().filename().c_str(),x.what());
                const auto quarantined = run_ / ("quarantine-" + item.path().filename().string() + "-" + std::to_string(::getpid()));
                std::error_code ec; fs::rename(item.path(), quarantined, ec);
                if (ec) { std::fprintf(stderr,"strata serve: persistent disk cache: quarantine failed, removing %s\n", item.path().filename().c_str()); fs::remove_all(item.path()); }
            }
        }
        while(bytes_>budget_ && !entries_.empty()) {
            auto oldest=std::min_element(entries_.begin(),entries_.end(),[](const auto& a,const auto& b){return a.used<b.used;});
            erase(oldest->serial,"startup LRU capacity");
        }
        std::fprintf(stderr,"strata serve: persistent disk cache: indexed %zu entries, %llu bytes; payloads validated on reuse\n",
                     entries_.size(),(unsigned long long)bytes_);
#endif
    }
    bool persistent_ = false;
    uint64_t compatibility_ = 0, max_tokens_ = 1048576;
    std::function<bool(const Entry&)> prefer_keep_;
    // P1-b caps, set in open(): at most max_shared_ boundaries per entry, each at least
    // min_shared_spacing_ tokens from the next one. A long conversation could otherwise
    // declare thousands and re-grow the index this feature keeps cheap.
    size_t max_shared_ = 16;
    int64_t min_shared_spacing_ = 1024;
    int lock_ = -1;
    std::filesystem::path run_;
    std::vector<Entry> entries_;
    uint64_t budget_ = 0, bytes_ = 0, serial_ = 0, clock_ = 0, guarded_ = 0;
    int64_t min_tokens_ = 60001;
};
} // namespace kv_journal::core
