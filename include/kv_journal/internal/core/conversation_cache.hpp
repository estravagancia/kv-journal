// SPDX-License-Identifier: MIT
// CPU-only ownership and matching policy for --serve's parked conversations.
// Token equality, image identity, and steering mode are all required for reuse.
#pragma once

#include "kv_journal/internal/core/conversation_buffer.hpp"
#include "kv_journal/internal/kernels/qsa.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <cstdio>
#include <memory>
#include <string_view>
#include <system_error>
#include <type_traits>
#include <utility>
#include <vector>

#if defined(__GLIBC__)
#include <malloc.h>
#endif

namespace kv_journal::core {

/// #5697: hands the memory this process freed back to the system where the C library keeps it in its heap (glibc:
/// malloc_trim, every arena; freed pages inside the heap are released, not only its top).  MemAvailable, which the
/// RAM gates read, counts only what was handed back.  False where there is no such call (Windows, macOS, musl: their
/// allocators return large blocks on free).  Costs a walk over the heap's free chunks: call it when RAM is short.
inline bool release_free_heap() {
#if defined(__GLIBC__)
    ::malloc_trim(0);
    return true;
#else
    return false;
#endif
}

struct ConversationImageKey {
    int64_t start = 0;
    uint64_t hash = 0;
    bool operator==(const ConversationImageKey&) const = default;
};

struct ConversationCheckpoint {
    std::vector<int32_t> ids;
    std::vector<ConversationImageKey> imgs;
    std::vector<uint8_t> gdn, ple, tails, dead, block_pos;
    uint64_t used = 0; // upstream root-pinned/LRU checkpoint retention
    // STRATA_CKPT_VRAM_SLOTS: the tag of the device copy of `gdn` (0: none).  Set by conversation_checkpoint_save, the
    // only writer of a checkpoint's GDN bytes besides a whole copy (which keeps them equal, so it keeps the tag).
    uint64_t dev_tag = 0;
    // A shared-prefix pin (the request key pin=N): this checkpoint is the read-only prefix many suffix queries branch
    // from, so retention never evicts it (conv_cache.hpp) and a parked conversation holding it stays parked.  A run-time
    // mark only: it is not in the session file, a request that pins the same prefix again sets it.
    bool pinned = false;
    // --prefill-pipe on a layer split: the plan a prompt segment [from, to) is read in - its chunk (0: none), the loan
    // its buffers were laid out for (which experts the prompt reads in place and which it streams: that sets bits
    // too), the pipe value it was planned with, whether it is one chunk and whether the plan changed the buffers'
    // chunks.  A periodic checkpoint taken inside such a segment keeps it, so a read that goes on from there reads the
    // rest in the same chunks with the same loan.  Run-time only, like `pinned` (a layer split saves no session files).
    struct PromptPlan {
        int64_t chunk = 0, from = -1, to = -1, lend = 0;
        double pipe = 0.0;
        bool single = false, chunked = false;
    } plan;
    // Ordinary layer-split checkpoints retain each device's running state.
    // Whole-session parking is currently single-GPU and rejects these parts.
    std::vector<ConversationCheckpoint> stage_parts;

    size_t bytes() const {
        size_t n = ids.capacity() * sizeof(int32_t) + imgs.capacity() * sizeof(ConversationImageKey) +
               gdn.capacity() + ple.capacity() + tails.capacity() + dead.capacity() + block_pos.capacity() +
               stage_parts.capacity() * sizeof(ConversationCheckpoint);
        for (const auto& part : stage_parts) n += part.bytes();
        return n;
    }
};

// Identity-layout K/V pages and completed indexer rows. For streamed layers the
// source is the authoritative host pool, NOT the replaceable VRAM slots.
struct ConversationKv {
    int format = 0;
    int64_t cells = 0, heads = 0, head_dim = 0, page_size = 0, pooled_rows = 0, idx_dim = 0;
    // journal-kv (session file v2): logical rows this layer's payload starts at.  0 for a complete image (v1 files
    // carry no row_base and read as 0); a delta segment carries only [row_base, row_base + cells).
    int64_t row_base = 0;
    ConversationBuffer k, v, k_scale, v_scale, pooled;
    // STRATA_PARK_VRAM_MIB: the tag this layer's parts were recorded under in the park's VRAM slot (0: none).  Set by
    // conversation_kv_save; a restore that finds the slot copies from it instead of from the buffers above.
    uint64_t dev_tag = 0;
    // STRATA_PARK_VRAM_MIB: set while a background copy fills the buffers above from the slot; its deleter waits for
    // that copy and releases the slot.  This layer's own token (not shared): the layers outlive their image when they
    // are retained for the next park (ConversationCache::retain), and go in any order.  Last member: it goes before
    // any buffer.
    std::shared_ptr<void> pending;
    size_t bytes() const {
        return k.bytes() + v.bytes() + k_scale.bytes() + v_scale.bytes() + pooled.bytes();
    }
};

struct ConversationKvReuse {
    std::vector<ConversationKv> kv;
    // Original image extent for validation, and the earliest subsequent rewrite.
    int64_t captured_tokens = 0, unchanged_tokens = 0;
    // With a layer split: the later stages' own retained K/V, one per stage, same extents (empty: none)
    std::vector<ConversationKvReuse> stages;
    // The conversation the image was captured from (the first stage's only): a park reuses it only for the prefix it
    // shares with the conversation then in the main session (a batch slot may have replaced that session's K/V since).
    std::vector<int32_t> ids;
#ifdef STRATA_WITH_LOOP
    // Loop execution mode compatibility key (0 when --loop-adapter is off; prevents cross-mode K/V reuse).
    uint64_t loop_key = 0;
#endif
    size_t bytes() const {
        size_t n = kv.capacity() * sizeof(ConversationKv) + stages.capacity() * sizeof(ConversationKvReuse) +
                   ids.capacity() * sizeof(int32_t);
        for (const auto& layer : kv) n += layer.bytes();
        for (const auto& s : stages) n += s.bytes();
        return n;
    }
};

/// Layer-split parking: each running checkpoint holds the first stage's state and, in `stage_parts`, one part per
/// later stage; a parked conversation keeps them in one image per stage.  `split` MOVES the checkpoints apart (no
/// running state is copied): the complete ones (a part for each of `stages` stages) into `stage0` and `parts[k]`,
/// every part carrying the checkpoint's ids / images / LRU stamp, the others aside; `merge` puts them back in their
/// original order.  merge(split(x)) == x.
struct ConversationCheckpointSplit {
    std::vector<ConversationCheckpoint> stage0;
    std::vector<std::vector<ConversationCheckpoint>> parts;   ///< [stage][checkpoint]
    std::vector<ConversationCheckpoint> rest;                 ///< not split (no complete set of stage parts)
    std::vector<bool> complete;                               ///< per original position: in stage0/parts or in rest
};

inline ConversationCheckpointSplit conversation_checkpoints_split(std::vector<ConversationCheckpoint>&& checks,
                                                                  size_t stages) {
    ConversationCheckpointSplit out;
    out.parts.resize(stages);
    out.complete.reserve(checks.size());
    size_t whole = 0;
    for (const auto& c : checks) {
        const bool complete = c.stage_parts.size() == stages;
        out.complete.push_back(complete);
        whole += complete ? 1 : 0;
    }
    out.stage0.reserve(whole);
    out.rest.reserve(checks.size() - whole);
    for (auto& parts : out.parts) parts.reserve(whole);
    // Allocate and copy identity metadata before moving any running state.
    // If allocation fails, every input checkpoint remains usable by the caller.
    for (const auto& c : checks) {
        if (c.stage_parts.size() != stages) continue;
        for (size_t k = 0; k < stages; ++k) {
            ConversationCheckpoint part;
            part.ids = c.ids; part.imgs = c.imgs; part.used = c.used; part.pinned = c.pinned;
            out.parts[k].push_back(std::move(part));
        }
    }
    size_t w = 0;
    for (auto& c : checks) {
        if (c.stage_parts.size() != stages) { out.rest.push_back(std::move(c)); continue; }
        for (size_t k = 0; k < stages; ++k) {
            auto& dst = out.parts[k][w];
            auto& src = c.stage_parts[k];
            dst.gdn = std::move(src.gdn); dst.dev_tag = src.dev_tag; dst.ple = std::move(src.ple);
            dst.tails = std::move(src.tails); dst.dead = std::move(src.dead);
            dst.block_pos = std::move(src.block_pos);
        }
        c.stage_parts.clear();
        out.stage0.push_back(std::move(c));
        ++w;
    }
    checks.clear();
    return out;
}

/// false (and `out` empty) when the parts do not line up: a stage with another number of checkpoints, or a part
/// whose ids differ from its checkpoint's.
inline bool conversation_checkpoints_merge(ConversationCheckpointSplit&& split, std::vector<ConversationCheckpoint>& out) {
    out.clear();
    for (const auto& p : split.parts)
        if (p.size() != split.stage0.size()) return false;
    size_t whole = 0, other = 0;
    for (bool c : split.complete) (c ? whole : other) += 1;
    if (!split.complete.empty() && (whole != split.stage0.size() || other != split.rest.size())) return false;
    if (split.complete.empty()) split.complete.assign(split.stage0.size(), true);   // a restored image: all whole
    for (size_t j = 0; j < split.stage0.size(); ++j)
        for (const auto& p : split.parts)
            if (p[j].ids != split.stage0[j].ids) return false;
    size_t w = 0, r = 0;
    for (bool c : split.complete) {
        if (!c) { out.push_back(std::move(split.rest[r++])); continue; }
        ConversationCheckpoint cp = std::move(split.stage0[w]);
        for (auto& p : split.parts) cp.stage_parts.push_back(std::move(p[w]));
        ++w;
        out.push_back(std::move(cp));
    }
    return true;
}

/// #2518: the checkpoints a slot carries for `live` - every one whose tokens are a strict prefix of it, in the
/// order given.  The retained checkpoints are a chain (each a prefix of the next), and a request that branches
/// inside the conversation resumes from the point it shares, which is usually NOT the longest checkpoint: the
/// deepest one diverges before it.  Keeping only the longest left the slot with nothing such a request could
/// start from.  An image prompt is not matched again by tokens alone, so it carries none.
inline std::vector<ConversationCheckpoint> conversation_checkpoints_prefixing(
        const std::vector<ConversationCheckpoint>& checks, const std::vector<int32_t>& live, bool image) {
    std::vector<ConversationCheckpoint> out;
    if (image) return out;
    for (const ConversationCheckpoint& c : checks)
        if (c.ids.size() < live.size() && std::equal(c.ids.begin(), c.ids.end(), live.begin()))
            out.push_back(c);
    return out;
}


struct SavedConversation {
    // Runtime compatibility only; NOT a model/weights identity or disk schema.
    std::array<int64_t, 18> geometry{};
    // The session's layer carve the image was captured from ([0, n_layers) on one GPU); restore requires the same.
    int64_t layer_lo = 0, layer_hi = 0;
    ConversationCheckpoint live;
    std::vector<ConversationCheckpoint> checkpoints;
    std::vector<ConversationKv> kv; // main layers followed by the draft layer
    bool cvec = true;
#ifdef STRATA_WITH_LOOP
    uint64_t loop_key = 0; // looped adapter execution mode key (0 = stock, 1 = T=1 bypass, >=2 = looped config hash)
#endif
    // with a layer split, the later stages' own images, one per stage, in stage order
    std::vector<SavedConversation> stage_images;
    // STRATA_PARK_ASYNC: set while a background copy fills this image's K/V; its deleter waits for that copy, and as
    // one of the last members it runs before any buffer is freed (whichever copy of the image goes last)
    std::shared_ptr<void> pending;
    // STRATA_CKPT_ASYNC: the same for the background copy that fills `live.gdn` (the park's running state)
    std::shared_ptr<void> live_pending;

    /// Holds a pinned shared prefix (see ConversationCheckpoint::pinned): the parked-conversation budget keeps it.
    bool pinned() const {
        for (const auto& c : checkpoints) if (c.pinned) return true;
        return false;
    }

    size_t bytes() const {
        size_t n = live.bytes() + checkpoints.capacity() * sizeof(ConversationCheckpoint) +
                   kv.capacity() * sizeof(ConversationKv);
        for (const auto& s : stage_images) n += s.bytes();
        for (const auto& c : checkpoints) n += c.bytes();
        for (const auto& k : kv) n += k.bytes();
        return n;
    }
};
// journal-kv F4: merge one stage's chain — segment 0 (the complete image) plus its delta segments, each read
// separately (stream_kv keeps their payload on disk) — into one image: the newest segment's running state, the
// base segment's checkpoints (the chain's pinned identity), and a composite K/V serving logical rows [0, extent)
// by routing each row to the last segment covering it (later wins: a delta re-captures less than a page of the
// previous tail, and the indexer's moving spare row belongs to the newest image).  Requires page_size ==
// idx_block, the geometry this engine runs: the v2 header's row_base then locates the indexer rows too.  Any
// geometry, identity, extent or hole mismatch is refused rather than restored wrong.  Pure host-side
// composition: each merged layer buffer is a file-backed reader, so nothing is copied and no whole K/V is
// materialized; the merged image validates and restores like a whole capture.
inline bool conversation_journal_merge(SavedConversation& merged, std::vector<SavedConversation>&& segments,
                                std::string& error) {
    auto refuse = [&error](const char* why) {
        error = std::string("journal merge: ") + why;
        return false;
    };
    if (segments.empty()) return refuse("no segments");
    if (segments.size() == 1) { merged = std::move(segments.front()); return true; }
    const auto shapes = kv_journal::kernels::qsa_real_shapes();
    // The delta headers carry row_base in cells; the indexer's rows are located by it only when one page is one
    // indexer block (the geometry this engine runs: qsa_real_shapes page_size 4, idx_block 4).
    if (shapes.page_size != shapes.idx_block) return refuse("page_size must equal idx_block");
    auto cbuf = [](const ConversationKv& k, size_t i) -> const ConversationBuffer& {
        return i == 0 ? k.k : i == 1 ? k.v : i == 2 ? k.k_scale : i == 3 ? k.v_scale : k.pooled;
    };
    auto mbuf = [](ConversationKv& k, size_t i) -> ConversationBuffer& {
        return i == 0 ? k.k : i == 1 ? k.v : i == 2 ? k.k_scale : i == 3 ? k.v_scale : k.pooled;
    };
    for (size_t s = 0; s < segments.size(); ++s) {
        const auto& b = segments[s];
        if (!b.stage_images.empty()) return refuse("a segment carries stage parts");
        if (b.kv.size() != segments[0].kv.size()) return refuse("segments carry a different number of layers");
        if (s == 0) continue;
        if (b.geometry != segments[0].geometry || b.layer_lo != segments[0].layer_lo ||
            b.layer_hi != segments[0].layer_hi || b.cvec != segments[0].cvec)
            return refuse("segments disagree on the session or its layers");
#ifdef STRATA_WITH_LOOP
        if (b.loop_key != segments[0].loop_key) return refuse("segments disagree on the loop key");
#endif
    }
    // Keep every segment alive behind the composite readers; their payload stays where it was read.
    auto holder = std::make_shared<std::vector<SavedConversation>>(std::move(segments));
    SavedConversation out;
    out.geometry = (*holder)[0].geometry;
    out.layer_lo = (*holder)[0].layer_lo; out.layer_hi = (*holder)[0].layer_hi;
    out.cvec = (*holder)[0].cvec;
#ifdef STRATA_WITH_LOOP
    out.loop_key = (*holder)[0].loop_key;
#endif
    // The chain's checkpoint identity and heavy bytes come from the base segment (a delta carries ids/images
    // only); the running state is the newest segment's, the only one that can carry it.  Moved out of the holder:
    // nothing behind the readers touches them.
    out.checkpoints = std::move((*holder)[0].checkpoints);
    out.live = std::move((*holder).back().live);
    out.live_pending = std::move((*holder).back().live_pending);
    out.kv.resize(holder->size() ? (*holder)[0].kv.size() : 0);
    for (size_t j = 0; j < (*holder)[0].kv.size(); ++j) {
        const ConversationKv& b0 = (*holder)[0].kv[j];
        if (b0.row_base != 0) return refuse("the base segment is not a complete image");
        int64_t prev_base = -1;
        for (size_t s = 1; s < holder->size(); ++s) {
            const auto& d = (*holder)[s].kv[j];
            if (d.format != b0.format || d.heads != b0.heads || d.head_dim != b0.head_dim ||
                d.page_size != b0.page_size || d.idx_dim != b0.idx_dim)
                return refuse("a segment's layer geometry differs");
            if (d.row_base < prev_base) return refuse("segments are out of order");
            if (d.cells <= 0) return refuse("an empty delta segment");
            prev_base = d.row_base;
        }
        int64_t cells_end = b0.cells, pooled_end = 0;
        for (const auto& seg : *holder) {
            const auto& d = seg.kv[j];
            if (d.row_base % shapes.idx_block) return refuse("a row base is not an indexer block boundary");
            cells_end = std::max(cells_end, d.row_base + d.cells);
            // A layer whose indexer is empty in every segment (the draft layer of some captures) keeps no rows: its
            // row base must not invent any.
            if (d.pooled_rows) pooled_end = std::max(pooled_end, d.row_base / shapes.idx_block + d.pooled_rows);
        }
        // A layer that has an indexer must have one row per completed page of the merged extent: a delta that
        // advances cells without carrying its rows leaves garbage rows in the pool, so refuse it here rather than
        // letting conversation_kv_validate reject the image at restore.
        if (pooled_end && (size_t) pooled_end * shapes.idx_block < (size_t) cells_end)
            return refuse("the chain leaves indexer rows missing");
        ConversationKv& m = out.kv[j];
        m.format = b0.format; m.heads = b0.heads; m.head_dim = b0.head_dim;
        m.page_size = b0.page_size; m.idx_dim = b0.idx_dim;
        m.cells = cells_end; m.pooled_rows = pooled_end; m.row_base = 0; m.dev_tag = 0;
        for (size_t i = 0; i < 5; ++i) {
            const bool pooled = i == 4;
            const size_t rows0 = pooled ? (size_t) b0.pooled_rows : (size_t) b0.cells;
            if (!rows0) {   // the draft layer's indexer is legitimately empty; a K/V payload may not be
                if (!pooled) return refuse("the base segment has no K/V rows");
                for (const auto& seg : *holder)
                    if (cbuf(seg.kv[j], i).size() || seg.kv[j].pooled_rows)
                        return refuse("a layer without indexer rows carries one");
                continue;
            }
            const size_t bytes0 = cbuf(b0, i).size();
            if (!bytes0) {   // a part this capture format does not carry (the scale buffers of an f16 image): the
                for (const auto& seg : *holder)  // merged layer carries none either, and no reader is installed.
                    if (cbuf(seg.kv[j], i).size()) return refuse("a segment carries a part the base has none of");
                continue;
            }
            if (bytes0 % rows0) return refuse("the base payload is not row-aligned");
            const size_t stride = bytes0 / rows0;
            if (pooled && stride != (size_t) b0.idx_dim * 4) return refuse("an indexer row's width differs");
            struct Piece { size_t begin, end, src, seg; };
            std::vector<Piece> pieces;
            size_t total = 0;
            for (size_t s = 0; s < holder->size(); ++s) {
                const auto& d = (*holder)[s].kv[j];
                const int64_t rb = pooled ? d.row_base / shapes.idx_block : d.row_base;
                if (rb < 0) return refuse("a negative row base");
                const size_t rows = pooled ? (size_t) d.pooled_rows : (size_t) d.cells;
                const size_t bytes = cbuf(d, i).size();
                if (bytes != rows * stride) return refuse("a segment's payload differs from its rows");
                const size_t a = (size_t) rb * stride, bnd = a + bytes;
                // Later wins: an incoming segment shadows whatever it overlaps (the indexer's re-captured spare
                // row is the usual case), keeping the unshadowed heads and tails of the earlier pieces.
                std::vector<Piece> kept;
                for (const auto& p : pieces) {
                    if (p.end <= a || p.begin >= bnd) { kept.push_back(p); continue; }
                    if (p.begin < a) kept.push_back({p.begin, a, p.src, p.seg});
                    if (p.end > bnd) kept.push_back({bnd, p.end, p.src + (bnd - p.begin), p.seg});
                }
                pieces = std::move(kept);
                pieces.push_back({a, bnd, 0, s});
                total = std::max(total, bnd);
            }
            std::sort(pieces.begin(), pieces.end(), [](const Piece& x, const Piece& y) { return x.begin < y.begin; });
            size_t at = 0;
            for (const auto& p : pieces) {
                if (p.begin != at || p.end <= p.begin) return refuse("the chain leaves a hole");
                at = p.end;
            }
            mbuf(m, i).file_backed(total, [holder, j, i, pieces](size_t off, void* p, size_t n) {
                auto* outp = static_cast<uint8_t*>(p);
                while (n) {
                    const Piece* hit = nullptr;
                    for (const auto& pc : pieces)
                        if (pc.begin <= off && off < pc.end) { hit = &pc; break; }
                    if (!hit) return false;
                    const size_t take = std::min(n, hit->end - off);
                    auto cbuf2 = [](const ConversationKv& k, size_t i2) -> const ConversationBuffer& {
                        return i2 == 0 ? k.k : i2 == 1 ? k.v : i2 == 2 ? k.k_scale : i2 == 3 ? k.v_scale : k.pooled;
                    };
                    if (!cbuf2((*holder)[hit->seg].kv[j], i).read(outp, hit->src + (off - hit->begin), take)) return false;
                    outp += take; off += take; n -= take;
                }
                return true;
            });
        }
    }
    merged = std::move(out);
    return true;
}



/// `c` holds the state `ids` (with `images`) describes, or a continuation of it: its tokens start with `ids` and
/// its pictures below ids.size() are exactly `images`.  What an idle batch slot holds is then parked already (or
/// a longer continuation is), so the slot need not park it again before an admission overwrites it.
template<class Token>
bool conversation_covers(const ConversationCheckpoint& c, const std::vector<Token>& ids,
                         const std::vector<ConversationImageKey>& images) {
    const size_t n = ids.size();
    if (n == 0 || c.ids.size() < n) return false;
    for (size_t i = 0; i < n; ++i)
        if ((int64_t) c.ids[i] != (int64_t) ids[i]) return false;
    size_t j = 0;
    for (const auto& image : c.imgs) {
        if (image.start >= (int64_t) n) continue;
        if (j == images.size() || !(images[j++] == image)) return false;
    }
    return j == images.size();
}

template<class Token>
int64_t conversation_prefix(const ConversationCheckpoint& c, const std::vector<Token>& prompt,
                            const std::vector<ConversationImageKey>& images) {
    const size_t n = c.ids.size();
    // The last prompt token always starts the next verify window.
    if (n == 0 || n >= prompt.size() || !std::equal(c.ids.begin(), c.ids.end(), prompt.begin())) return 0;
    size_t j = 0;
    for (const auto& image : images) {
        if (image.start >= (int64_t) n) continue;
        if (j == c.imgs.size() || !(c.imgs[j++] == image)) return 0;
    }
    if (j != c.imgs.size()) return 0;
    return (int64_t) n;
}

inline constexpr int conversation_cache_swap_default_block_mib = 0;
inline bool parse_conversation_cache_swap_block_mib(std::string_view text, int& mib) {
    if (text.empty()) return false;
    for (const char c : text) if (c < '0' || c > '9') return false;
    int64_t value = 0;
    const auto result = std::from_chars(text.data(), text.data() + text.size(), value);
    if (result.ec != std::errc{} || result.ptr != text.data() + text.size() || value < 0 || value > 256) return false;
    mib = (int) value;
    return true;
}

// The parser bounds this value; zero leaves the original switch/retain path alone.
inline constexpr size_t conversation_cache_swap_block_bytes(int mib) {
    return (size_t) mib << 20;
}

class ConversationCache {
public:
    struct Match {
        size_t index = 0;
        int64_t tokens = 0;
        bool live = false;
        uint64_t serial = 0;   // the entry's identity; its index shifts when entries before it go
    };

    ConversationCache(size_t budget, size_t slots, int64_t min_tokens = 0)
        : budget_(budget), slots_(slots), min_tokens_(min_tokens) {}
    bool enabled() const { return budget_ != 0 && slots_ != 0; }
    /// `--conversation-cache-min-tokens`: whether a conversation of this length is worth one of `slots`.  Every
    /// parked conversation costs a whole slot whatever its length, so a client that interleaves short side requests
    /// with one long conversation spends the cache on the side requests and evicts the long one (oldest first) -
    /// exactly the reuse it wanted.  0 parks every conversation, whatever its size.
    bool wants(int64_t tokens) const { return min_tokens_ <= 0 || tokens >= min_tokens_; }
    size_t bytes() const { return bytes_ + reuse_.bytes(); }
    /// STRATA_PARK_SEGPOOL_MIB: the segment pool whose idle (resident, unused) bytes count against this cache's budget
    /// beside the images: make_room() gives them back BEFORE the budget could push an image out, so the pool never causes
    /// an eviction, a refused park or a failed RAM check that the cache would not have had without it.  Not owned; the
    /// pool outlives the cache.  bytes() stays the images' (what the logs and every caller have always meant).
    void set_pool(SegmentPoolBudget* pool) { pool_ = pool; }
    /// The SSD tier (P2 of the cache admission design): a conversation the budget or the RAM gate evicts is handed to `sink`
    /// instead of being destroyed (its RAM is freed when the sink returns).  Not for the copies drop_superseded() drops (the
    /// outgoing chain holds them) or for clear() (#879: after non-finite logits nothing is kept).  Empty: as before.
    void set_evict_sink(std::function<void(SavedConversation&&)> sink) { sink_ = std::move(sink); }
    size_t pool_idle_bytes() const { return pool_ != nullptr ? pool_->idle_bytes() : 0; }
    /// What the cache holds in RAM: its images, the retained K/V and the pool's idle bytes
    size_t resident_bytes() const { return bytes() + pool_idle_bytes(); }
    size_t size() const { return entries_.size(); }
    size_t evictions() const { return evictions_; }
    // the longest parked conversation, in tokens (--kv-grow keeps the K/V that long while it could be restored)
    int64_t longest_tokens() const {
        int64_t n = 0;
        for (const auto& e : entries_) n = std::max<int64_t>(n, (int64_t) e.live.ids.size());
        return n;
    }

    // Retain only the restored K/V buffers, not duplicate running checkpoints.
    // This optimization never evicts a parked conversation to make itself fit.
    // `stage_kv`: with a layer split, the later stages' restored K/V (one per stage), retained with the first's.
    // `ids`: the conversation the K/V belongs to (take_reuse_for refuses it for any other; none: never reused).
    void retain(std::vector<ConversationKv>&& kv, int64_t tokens,
#ifdef STRATA_WITH_LOOP
                std::vector<std::vector<ConversationKv>>&& stage_kv = {}, std::vector<int32_t> ids = {},
                uint64_t loop_key = 0) {
#else
                std::vector<std::vector<ConversationKv>>&& stage_kv = {}, std::vector<int32_t> ids = {}) {
#endif
        reuse_ = {};
#ifdef STRATA_WITH_LOOP
        ConversationKvReuse candidate{std::move(kv), tokens, tokens, {}, std::move(ids), loop_key};
        for (auto& k : stage_kv) candidate.stages.push_back(ConversationKvReuse{std::move(k), tokens, tokens, {}, {}, loop_key});
#else
        ConversationKvReuse candidate{std::move(kv), tokens, tokens, {}, std::move(ids)};
        for (auto& k : stage_kv) candidate.stages.push_back(ConversationKvReuse{std::move(k), tokens, tokens, {}, {}});
#endif
        if (enabled() && candidate.bytes() <= budget_ - bytes_) reuse_ = std::move(candidate);
    }
    void limit_reuse(int64_t first_dirty) {
        reuse_.unchanged_tokens = std::min(reuse_.unchanged_tokens, first_dirty);
        for (auto& s : reuse_.stages) s.unchanged_tokens = std::min(s.unchanged_tokens, first_dirty);
        if (reuse_.unchanged_tokens <= 0) reuse_ = {};
    }
    ConversationKvReuse take_reuse() { return std::exchange(reuse_, {}); }
    // The retained K/V for parking `live`: limited to the prefix `live` shares with the conversation it was captured
    // from, and nothing when they share none.  Without this a park after a batch slot gave its conversation back to the
    // main session wrote the RESTORED conversation's K/V into the new one's image (#1503, a cross-conversation leak).
    template<class Token>
#ifdef STRATA_WITH_LOOP
    ConversationKvReuse take_reuse_for(const std::vector<Token>& live, uint64_t loop_key = 0) {
#else
    ConversationKvReuse take_reuse_for(const std::vector<Token>& live) {
#endif
        ConversationKvReuse r = std::exchange(reuse_, {});
#ifdef STRATA_WITH_LOOP
        if (r.loop_key != loop_key) return {};
#endif
        const int64_t n = std::min<int64_t>((int64_t) r.ids.size(), (int64_t) live.size());
        int64_t same = 0;
        while (same < n && (int64_t) r.ids[(size_t) same] == (int64_t) live[(size_t) same]) ++same;
        r.unchanged_tokens = std::min(r.unchanged_tokens, same);
        for (auto& st : r.stages) st.unchanged_tokens = std::min(st.unchanged_tokens, same);
        if (r.unchanged_tokens <= 0) return {};
        return r;
    }
    size_t retained_bytes() const { return reuse_.bytes(); }
    int64_t retained_tokens() const { return reuse_.kv.empty() ? 0 : reuse_.unchanged_tokens; }
    // take_reuse_for can use a positive prefix exactly when the first tokens match.
    template<class Token>
#ifdef STRATA_WITH_LOOP
    bool has_reuse_for(const std::vector<Token>& live, uint64_t loop_key = 0) const {
        return retained_tokens() > 0 && reuse_.loop_key == loop_key && !reuse_.ids.empty() && !live.empty() &&
#else
    bool has_reuse_for(const std::vector<Token>& live) const {
        return retained_tokens() > 0 && !reuse_.ids.empty() && !live.empty() &&
#endif
               (int64_t) reuse_.ids.front() == (int64_t) live.front();
    }
    bool can_fit(size_t incoming, size_t held = 0) const {
        return enabled() && held <= budget_ && incoming <= budget_ - held &&
               entries_.size() < slots_ && bytes() <= budget_ - held - incoming;
    }

    template<class Token>
#ifdef STRATA_WITH_LOOP
    Match best(const std::vector<Token>& prompt, const std::vector<ConversationImageKey>& images, bool cvec,
               uint64_t loop_key = 0) const {
#else
    Match best(const std::vector<Token>& prompt, const std::vector<ConversationImageKey>& images, bool cvec) const {
#endif
        Match best;
        // Ties prefer the most recently parked branch. The caller prefers its
        // already-active state when that offers the same prefix length.
        for (size_t i = entries_.size(); i-- > 0;) {
            const auto& e = entries_[i];
#ifdef STRATA_WITH_LOOP
            if (e.cvec != cvec || e.loop_key != loop_key) continue;
#else
            if (e.cvec != cvec) continue;
#endif
            auto consider = [&](const ConversationCheckpoint& c, bool live) {
                const int64_t n = conversation_prefix(c, prompt, images);
                if (n > best.tokens) best = {i, n, live, serials_[i]};
            };
            consider(e.live, true);
            for (const auto& c : e.checkpoints) consider(c, false);
        }
        return best;
    }

    /// A parked conversation holds this state already (its live tokens or one of its checkpoints start with `ids`,
    /// same pictures, same steering): see conversation_covers.  Read-only; no LRU effect.
    template<class Token>
#ifdef STRATA_WITH_LOOP
    bool holds(const std::vector<Token>& ids, const std::vector<ConversationImageKey>& images, bool cvec,
               uint64_t loop_key = 0) const {
#else
    bool holds(const std::vector<Token>& ids, const std::vector<ConversationImageKey>& images, bool cvec) const {
#endif
        for (const auto& e : entries_) {
#ifdef STRATA_WITH_LOOP
            if (e.cvec != cvec || e.loop_key != loop_key) continue;
#else
            if (e.cvec != cvec) continue;
#endif
            if (conversation_covers(e.live, ids, images)) return true;
            for (const auto& c : e.checkpoints)
                if (conversation_covers(c, ids, images)) return true;
        }
        return false;
    }

    SavedConversation take(size_t index) {
        SavedConversation out = std::move(entries_.at(index));
        bytes_ -= out.bytes();
        erase(index);
        return out;
    }

    // A checkpoint inside a parked conversation that a NEW conversation starts with - a sibling subagent sharing the
    // system prompt and tool list, a compacted history - is borrowed: restored from the entry, which stays parked.
    // take() would move the whole conversation into the session and the new request would overwrite everything after
    // that checkpoint, so the other conversation's next turn would read its history again.  A match on the entry's
    // live state or on its deepest checkpoint is the same conversation going on (the deepest one: its client
    // re-rendered the last reply), whose tail is stale: that is still taken.  So is a match that reaches a pinned
    // shared prefix (pin=N): a borrow copies the checkpoints up to the match, and taking it instead keeps one
    // conversation holding the pin, as pin=N expects.
    bool borrows(const Match& m) const {
        if (m.tokens <= 0 || m.live || m.index >= entries_.size() || serials_[m.index] != m.serial) return false;
        size_t deepest = 0;
        for (const auto& c : entries_[m.index].checkpoints) {
            if (c.pinned && (int64_t) c.ids.size() <= m.tokens) return false;
            deepest = std::max(deepest, c.ids.size());
        }
        return (size_t) m.tokens < deepest;
    }
    // The entry with this identity: its index (SIZE_MAX: gone), or the entry itself (nullptr: gone; the pointer is
    // valid until the cache changes).
    size_t index_of(uint64_t serial) const {
        for (size_t i = 0; i < entries_.size(); ++i)
            if (serials_[i] == serial) return i;
        return SIZE_MAX;
    }
    const SavedConversation* find(uint64_t serial) const {
        const size_t i = index_of(serial);
        return i == SIZE_MAX ? nullptr : &entries_[i];
    }
    // While a borrowed entry (the donor) is being restored, parking the outgoing conversation must not evict or drop
    // it: guard() it.  When the outgoing image fits only without it, make_room refuses before evicting anything and
    // guard_blocked() says so: the caller then takes the entry as before, so the conversation that was active a
    // moment ago keeps its place.
    void guard(uint64_t serial) { guarded_ = serial; guard_blocked_ = false; }
    void unguard() { guarded_ = 0; }
    bool guard_blocked() const { return guard_blocked_; }
    size_t borrowed() const { return borrowed_; }
    void count_borrow() { ++borrowed_; }

    // Reserve before allocating a snapshot. held is an incoming image removed
    // with take() but still alive during the exchange; count it against RAM too.
    bool make_room(size_t incoming, size_t held = 0) {
        if (!enabled() || held > budget_ || incoming > budget_ - held) return false;
        auto stays = [&](size_t i) { return entries_[i].pinned() || (guarded_ != 0 && serials_[i] == guarded_); };
        if (guarded_ != 0 && index_of(guarded_) != SIZE_MAX) {
            // with everything else gone, would it fit beside the entries that stay (the guarded donor and any pinned
            // shared prefix)?  If not, evict nothing
            size_t kept = 0, kept_bytes = 0;
            for (size_t i = 0; i < entries_.size(); ++i)
                if (stays(i)) { ++kept; kept_bytes += entries_[i].bytes(); }
            if (kept >= slots_ || kept_bytes > budget_ - held - incoming) { guard_blocked_ = true; return false; }
        }
        {
            // #5697: decide before anything goes.  With every entry that may go gone, would the image fit beside the
            // ones that stay (a pinned shared prefix)?  If not, the park is refused with the cache as it was: before,
            // the loop below evicted every other conversation (and the retained K/V) and then refused anyway.
            size_t kept = 0, kept_bytes = 0;
            for (size_t i = 0; i < entries_.size(); ++i)
                if (stays(i)) { ++kept; kept_bytes += entries_[i].bytes(); }
            if (kept >= slots_ || kept_bytes > budget_ - held - incoming) return false;
        }
        // the pool's idle bytes go first (never an image for them); the decisions below read the images only, so they are
        // the ones the cache makes with no pool
        trim_pool(held + incoming);
        if (bytes() > budget_ - held - incoming) reuse_ = {};
        while (!entries_.empty() && (entries_.size() >= slots_ || bytes_ > budget_ - held - incoming)) {
            // the oldest entry that does not hold a pinned shared prefix leaves; with only pinned ones left the new
            // image does not fit (the caller skips parking it - the pinned prefix is what the queries come back to)
            if (!drop_oldest()) return false;
        }
        trim_pool(held + incoming);   // (an evicted image that lived in the pool left its bytes idle)
        return true;
    }

    // The parked conversation that has gone unused the longest, for the callers that free RAM one entry at a time
    // and read MemAvailable after each (the physical-RAM admission gate in generate.cpp, session_save_reclaim).
    // #5697: a ConversationBuffer's segments are plain allocations of up to 16 MiB; once glibc's dynamic mmap
    // threshold has risen (the first freed segment raises it), they come from the heap, and free() hands back only
    // the heap's top - an entry below a newer one stayed resident and the gate read no change.  So the freed memory
    // is handed back here (release_free_heap).  make_room() drops entries without it: its room is for the image
    // that is allocated right after, which reuses that memory.
    // False when none can go (empty, or only entries that hold a pinned shared prefix are left).
    // A capacity/RAM-pressure eviction can hand ownership to a slower tier. Explicit clear(), poison flushes,
    // take(), and superseded-copy removal never spill. The evicted image no longer counts against the RAM budget.
    void external_park_succeeded() { guard_blocked_ = false; }
    // CacheKV: the disk tier hooks the upstream eviction sink (set_evict_sink) under its old name.
    void set_eviction_sink(std::function<void(SavedConversation&&)> sink) { set_evict_sink(std::move(sink)); }
    bool evict_oldest() {
        if (!drop_oldest()) return false;
        release_free_heap();
        return true;
    }
    /// The bytes the next evict_oldest() frees (0: nothing can go) - for the RAM gate's progress check (evict_for_ram)
    size_t oldest_evictable_bytes() const {
        for (size_t i = 0; i < entries_.size(); ++i)
            if (!entries_[i].pinned() && !(guarded_ != 0 && serials_[i] == guarded_)) return entries_[i].bytes();
        return 0;
    }
    /// #2253 (PR by alanthinker, from Arthur031221's #1394): what evict_oldest() could give back in all - every parked entry
    /// that may go (the same rule as oldest_evictable_bytes: no pinned shared prefix, not the guarded donor).  The RAM gate
    /// evicts nothing when even all of it would leave the park short.
    size_t evictable_bytes() const {
        size_t n = 0;
        for (size_t i = 0; i < entries_.size(); ++i)
            if (!entries_[i].pinned() && !(guarded_ != 0 && serials_[i] == guarded_)) n += entries_[i].bytes();
        return n;
    }

    // #879: every parked conversation (pinned ones too) and the retained K/V go - after non-finite logits any of them
    // may carry the poison.  Returns how many were parked.
    size_t clear() {
        const size_t n = entries_.size();
        entries_.clear();
        serials_.clear();
        bytes_ = 0;
        reuse_ = {};
        return n;
    }

    // The slot count, so a caller that evicts in a loop has a bound it did not invent.
    size_t slots() const { return slots_; }

    // #342: drop the parked entries an outgoing conversation (its live tokens and checkpoint chain) supersedes:
    // the same conversation a turn back, whose DEEPEST checkpoint the outgoing chain still holds, so all it adds
    // is the tail the client rewrote (the reply as it was generated, before the next request re-rendered it) and
    // checkpoints older than that one.  A subagent's successive turns parked one such copy each, and make_room's
    // oldest-first eviction then pushed the parent conversation out after `slots` turns.  An entry without
    // checkpoints, or whose deepest checkpoint the outgoing chain does not hold (another conversation that only
    // shares the system prompt's root with it), is kept.  Returns how many were dropped.
    // An entry whose LIVE tokens are a prefix of (or equal to) `ids` (same pictures, same steering, no pinned shared
    // prefix) is superseded as well: the conversation only appends, so the longer snapshot serves every resume the older
    // one could.  Without this the older snapshots of a long agent conversation (whose deepest checkpoint the new chain
    // does not hold) were evicted oldest-first and spilled to the SSD tier, one whole snapshot per turn, for nothing.
    // `dropped_tokens`, when given, receives the token count of each dropped entry.
    bool live_extended_by(const SavedConversation& e, const std::vector<int32_t>& ids,
                          const std::vector<ConversationImageKey>& images) const {
        const size_t n = e.live.ids.size();
        if (n == 0 || n > ids.size() || e.pinned() || !std::equal(e.live.ids.begin(), e.live.ids.end(), ids.begin())) return false;
        size_t within = 0;
        for (const auto& m : images) if (m.start < (int64_t) n) ++within;
        if (within != e.live.imgs.size()) return false;
        for (const auto& k : e.live.imgs) {
            bool found = false;
            for (const auto& m : images) if (m == k) { found = true; break; }
            if (!found) return false;
        }
        return true;
    }
    size_t drop_superseded(const std::vector<int32_t>& ids, const std::vector<ConversationImageKey>& images,
                           const std::vector<ConversationCheckpoint>& checkpoints, bool cvec,
#ifdef STRATA_WITH_LOOP
                           std::vector<size_t>* dropped_tokens = nullptr, uint64_t loop_key = 0) {
#else
                           std::vector<size_t>* dropped_tokens = nullptr) {
#endif
        auto held = [&](const ConversationCheckpoint& c) {
            if (c.ids == ids && c.imgs == images) return true;
            for (const auto& k : checkpoints)
                if (k.ids == c.ids && k.imgs == c.imgs) return true;
            return false;
        };
        size_t dropped = 0;
        for (size_t i = 0; i < entries_.size();) {
            const auto& e = entries_[i];
            const ConversationCheckpoint* deepest = nullptr;
            for (const auto& c : e.checkpoints)
                if (!deepest || c.ids.size() > deepest->ids.size()) deepest = &c;
#ifdef STRATA_WITH_LOOP
            if (e.cvec == cvec && e.loop_key == loop_key && !(guarded_ != 0 && serials_[i] == guarded_) &&
#else
            if (e.cvec == cvec && !(guarded_ != 0 && serials_[i] == guarded_) &&
#endif
                ((deepest && !deepest->ids.empty() && held(*deepest)) || live_extended_by(e, ids, images))) {
                if (dropped_tokens) dropped_tokens->push_back(e.live.ids.size());
                bytes_ -= e.bytes();
                erase(i);
                ++dropped;
                continue;
            }
            ++i;
        }
        superseded_ += dropped;
        return dropped;
    }
    // A batch slot's chain holds one checkpoint (the one its admission copied in), while the main session's parked copy of the same
    // conversation keeps the whole chain - the root checkpoint at the end of an agent's system prompt and tools among them, the one its
    // next conversations borrow (borrows()).  Parking the slot (#2526) would drop that copy as superseded (#342: the slot's chain holds its
    // deepest checkpoint) and the root with it: every sibling then reads the shared prefix again (#4420, 0.2.6 -> 0.2.7: 323 ms -> 4130 ms
    // for a 5 K-token prefix).  True when drop_superseded(ids, images, checkpoints, cvec) would drop an entry that has a checkpoint the
    // given chain does not hold.  Nothing is changed.
    bool supersedes_richer(const std::vector<int32_t>& ids, const std::vector<ConversationImageKey>& images,
#ifdef STRATA_WITH_LOOP
                           const std::vector<ConversationCheckpoint>& checkpoints, bool cvec,
                           uint64_t loop_key = 0) const {
#else
                           const std::vector<ConversationCheckpoint>& checkpoints, bool cvec) const {
#endif
        auto held = [&](const ConversationCheckpoint& c) {
            if (c.ids == ids && c.imgs == images) return true;
            for (const auto& k : checkpoints)
                if (k.ids == c.ids && k.imgs == c.imgs) return true;
            return false;
        };
        for (size_t i = 0; i < entries_.size(); ++i) {
            const auto& e = entries_[i];
            const ConversationCheckpoint* deepest = nullptr;
            for (const auto& c : e.checkpoints)
                if (!deepest || c.ids.size() > deepest->ids.size()) deepest = &c;
#ifdef STRATA_WITH_LOOP
            if (e.cvec != cvec || e.loop_key != loop_key || !deepest || deepest->ids.empty() || !held(*deepest) ||
#else
            if (e.cvec != cvec || !deepest || deepest->ids.empty() || !held(*deepest) ||
#endif
                (guarded_ != 0 && serials_[i] == guarded_))
                continue;
            for (const auto& c : e.checkpoints)
                if (!held(c)) return true;
        }
        return false;
    }
    size_t superseded() const { return superseded_; }
    /// --conversation-cache-park-gain N: the longest parked entry this conversation's outgoing state supersedes, in
    /// tokens, 0 when it has none.  It is the entry drop_superseded() would remove, so the caller can tell whether a
    /// park now would only rewrite what a turn from now drops: the prefix such an entry holds is this conversation's
    /// prefix, and the conversation only appends, so the copy stays usable for the reuse it was made for.
    size_t parked_prefix_tokens(const std::vector<int32_t>& ids, const std::vector<ConversationImageKey>& images,
#ifdef STRATA_WITH_LOOP
                                const std::vector<ConversationCheckpoint>& checkpoints, bool cvec,
                                uint64_t loop_key = 0) const {
#else
                                const std::vector<ConversationCheckpoint>& checkpoints, bool cvec) const {
#endif
        size_t longest = 0;
        for (const auto& e : entries_) {
#ifdef STRATA_WITH_LOOP
            if (e.cvec != cvec || e.loop_key != loop_key) continue;
#else
            if (e.cvec != cvec) continue;
#endif
            const ConversationCheckpoint* deepest = nullptr;
            for (const auto& c : e.checkpoints)
                if (!deepest || c.ids.size() > deepest->ids.size()) deepest = &c;
            bool holds = deepest && !deepest->ids.empty() && deepest->ids == ids && deepest->imgs == images;
            for (const auto& k : checkpoints)
                if (deepest && !deepest->ids.empty() && !holds && k.ids == deepest->ids && k.imgs == deepest->imgs) holds = true;
            if (holds) longest = std::max(longest, deepest->ids.size());
            else if (live_extended_by(e, ids, images)) longest = std::max(longest, e.live.ids.size());   // (no checkpoint chain to report)
        }
        return longest;
    }

    bool put(SavedConversation&& image, size_t held = 0) {
        const size_t n = image.bytes();
        if (!enabled() || held > budget_ || n > budget_ - held) return false;   // make_room's refusal, first
#ifdef STRATA_WITH_LOOP
        drop_superseded(image.live.ids, image.live.imgs, image.checkpoints, image.cvec, nullptr, image.loop_key);
#else
        drop_superseded(image.live.ids, image.live.imgs, image.checkpoints, image.cvec);
#endif
        if (!make_room(n, held)) return false;
        entries_.push_back(std::move(image));
        serials_.push_back(next_serial_++);
        bytes_ += n;
        return true;
    }

    // Exchange publication must finish every fallible step before removing old entries.
    bool put_exchanged(SavedConversation&& image, size_t held = 0) {
        const size_t n = image.bytes();
        if (!can_fit(n, held)) return false;
        static_assert(std::is_nothrow_move_constructible_v<SavedConversation> &&
                      std::is_nothrow_move_assignable_v<SavedConversation>);
        serials_.push_back(next_serial_);
        try { entries_.push_back(std::move(image)); }
        catch (...) { serials_.pop_back(); throw; }
        // Keep the payload outside the deque: erasing an old entry can move its
        // remaining elements. An entry without checkpoints cannot supersede itself.
        SavedConversation staged = std::move(entries_.back());
        entries_.back().checkpoints.clear();
        try { trim_pool(held + n); }
        catch (...) {
            entries_.pop_back(); serials_.pop_back();
            image = std::move(staged);
            throw;
        }
#ifdef STRATA_WITH_LOOP
        drop_superseded(staged.live.ids, staged.live.imgs, staged.checkpoints, staged.cvec, nullptr, staged.loop_key);
#else
        drop_superseded(staged.live.ids, staged.live.imgs, staged.checkpoints, staged.cvec);
#endif
        entries_.back() = std::move(staged);
        ++next_serial_;
        bytes_ += n;
        return true;
    }

private:
    // gives the pool's idle bytes back as far as images + idle + `incoming` would pass the budget (images alone never
    // need more than the loop in make_room leaves them)
    void trim_pool(size_t incoming_and_held) {
        if (pool_ == nullptr) return;
        const size_t total = bytes() + pool_->idle_bytes();
        if (incoming_and_held > budget_ || total > budget_ - incoming_and_held) pool_->shrink(total - (budget_ - std::min(budget_, incoming_and_held)));
    }
    // evict_oldest() without handing the memory back (make_room's loop)
    bool drop_oldest() {
        // the oldest entry that holds no pinned shared prefix and is not the guarded (borrowed) donor
        for (size_t i = 0; i < entries_.size(); ++i) {
            if (entries_[i].pinned() || (guarded_ != 0 && serials_[i] == guarded_)) continue;
            bytes_ -= entries_[i].bytes();
            SavedConversation victim = sink_ ? std::move(entries_[i]) : SavedConversation{};
            erase(i);
            ++evictions_;
            if (sink_) {   // (its RAM is freed when the sink is done with it; a failed spill just drops the entry)
                try { sink_(std::move(victim)); }
                catch (...) { std::fprintf(stderr, "strata serve: RAM cache spill failed; dropping evicted conversation\n"); }
            }
            return true;
        }
        return false;
    }
    void erase(size_t index) {
        entries_.erase(entries_.begin() + (std::ptrdiff_t) index);
        serials_.erase(serials_.begin() + (std::ptrdiff_t) index);
    }
    size_t budget_ = 0, slots_ = 0, bytes_ = 0, evictions_ = 0, superseded_ = 0, borrowed_ = 0;
    int64_t min_tokens_ = 0;   // --conversation-cache-min-tokens: 0 parks every conversation, whatever its size
    std::deque<SavedConversation> entries_; // least recently active first
    std::deque<uint64_t> serials_;          // entries_[i]'s identity, never reused
    uint64_t next_serial_ = 1, guarded_ = 0;
    bool guard_blocked_ = false;
    ConversationKvReuse reuse_;
    SegmentPoolBudget* pool_ = nullptr;   // STRATA_PARK_SEGPOOL_MIB (not owned)
    std::function<void(SavedConversation&&)> sink_;   // P2: where an evicted conversation goes (set_evict_sink)
};

} // namespace kv_journal::core
