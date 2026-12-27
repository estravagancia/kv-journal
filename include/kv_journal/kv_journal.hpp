// SPDX-License-Identifier: MIT-0
// Public API of the kv-journal core.
//
// The types in this header are owned by kv-journal: no Strata engine type is
// part of the public surface.  This first slice covers single-image session
// files (write/read/validate) and merging a base image with its delta segments.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace kv_journal {

using Token = int32_t;

struct ImageKey {
    int64_t start = 0;
    uint64_t hash = 0;
    bool operator==(const ImageKey&) const = default;
};

struct KvLayer {
    int format = 0;
    int64_t cells = 0, heads = 0, head_dim = 0, page_size = 0, pooled_rows = 0, idx_dim = 0;
    int64_t row_base = 0; // delta segments only; 0 for a complete image
    std::vector<uint8_t> k, v, k_scale, v_scale, pooled;
};

struct Checkpoint {
    std::vector<Token> ids;
    std::vector<ImageKey> imgs;
    std::vector<uint8_t> gdn, ple, tails, dead, block_pos;
    uint64_t used = 0;
    // This prefix is shared by more than one conversation (the end of a system prompt, a
    // document many queries branch from): `store` keeps a marked boundary in preference to a
    // deeper checkpoint that belongs to a single conversation. Runtime-only, like the engine's
    // own pin: the flag itself is not written to disk, the boundary it selected is.
    bool shared = false;
};

struct Snapshot {
    std::array<int64_t, 18> geometry{};
    int64_t layer_lo = 0, layer_hi = 0;
    Checkpoint live;
    std::vector<Checkpoint> checkpoints;
    std::vector<KvLayer> kv; // main layers followed by the draft layer
    bool cvec = true;
    // Prefix lengths of this conversation that OTHER conversations share (the end of a
    // system prompt, a document many queries branch from): each one is a prefix of
    // `live.ids`, so a boundary costs 8 bytes in the index instead of a stored checkpoint,
    // and another conversation that starts the same way can resume from it after a restart.
    // `Options` bounds how many are kept and how far apart they must be. Restore one with
    // `merged_chain(..., to_rows = length)`. See docs/PREFIX-REUSE.md.
    std::vector<int64_t> shared_prefixes;
    // Additional layer-split stages, written as separate stage files.
    std::vector<Snapshot> stage_images;
};

struct Identity {
    uint64_t model = 0, config = 0;
};

enum class Error {
    none = 0,
    invalid = 1, // corrupt, wrong identity/geometry, or refused by the format
    storage = 2, // no space on disk
    memory = 3,  // RAM preflight or allocation failed
    io = 4,      // permissions, flush, rename, or another I/O failure
};

struct Status {
    Error error = Error::none;
    bool published = false;
    bool dir_flush_unsupported = false;
};

const char* error_name(Error error) noexcept;

// Writes a complete snapshot atomically (temporary file, flush, rename).
// On failure `out` is untouched; see Status for a post-rename flush failure.
bool write_snapshot(const std::string& path, const Snapshot& snapshot, const Identity& identity,
                    std::string& error, size_t* bytes = nullptr, Status* status = nullptr);

// Validates and reads a snapshot, replacing `out` only on success.
bool read_snapshot(const std::string& path, const Identity& identity, Snapshot& out,
                   std::string& error, size_t* bytes = nullptr, Status* status = nullptr);

// Merges a base snapshot followed by delta snapshots into one complete image.
// Segments must describe the same session/layers and form a contiguous chain.
bool merge_segments(Snapshot& merged, std::vector<Snapshot> segments, std::string& error);

// Persistent disk cache with journal append and whole-write compaction.
class DiskCache {
public:
    struct Options {
        uint64_t budget = 0;
        int64_t min_tokens = 0;
        bool persistent = false;
        uint64_t compatibility = 0;
        uint64_t max_tokens = 1048576;
        // Bounds for Snapshot::shared_prefixes (docs/PREFIX-REUSE.md): at most this many
        // boundaries per entry, and each kept one at least this many tokens from the next
        // (the deepest is always kept first, then the next one at least `min_shared_spacing`
        // above it). Both are write-time policy: they never invalidate an entry.
        size_t max_shared_prefixes = 16;
        int64_t min_shared_spacing = 1024;
        // Optional namespace: isolates this cache under <root>/namespaces/<name>
        // with its own lock, index and entries, so several consumers/arms can
        // share a parent directory without discarding each other's cache.
        // Allowed characters: letters, digits, '.', '_', '-'; must not be "." or "..".
        std::string name_space;
    };
    struct Segment {
        int64_t row_base = 0;
        int64_t cells = 0;
        uint64_t bytes = 0;
    };
    struct Entry {
        uint64_t serial = 0, used = 0, bytes = 0;
        bool cvec = true;
        std::vector<Token> live_ids;
        std::vector<ImageKey> live_imgs;
        bool is_journal = false;
        std::vector<std::vector<Segment>> chain;
    };
    struct Match {
        uint64_t serial = 0;
        int64_t tokens = 0;
        bool live = false;
    };

    DiskCache();
    ~DiskCache();
    DiskCache(const DiskCache&) = delete;
    DiskCache& operator=(const DiskCache&) = delete;
    DiskCache(DiskCache&&) noexcept;
    DiskCache& operator=(DiskCache&&) noexcept;

    bool open(const std::string& root, const Options& options, std::string& error);
    void close();
    bool is_open() const;
    bool enabled() const;
    bool wants(size_t tokens) const;
    uint64_t bytes() const;
    size_t size() const;

    Match best(const std::vector<Token>& ids, const std::vector<ImageKey>& imgs, bool cvec) const;
    std::optional<Entry> find(uint64_t serial) const;
    std::string segment_path(uint64_t serial, size_t stage, size_t index) const;

    // Whole write: stores a complete snapshot (one file per stage).  This is
    // also the compaction path: once complete it replaces superseded entries.
    bool store(const Snapshot& snapshot, const Identity& identity, uint64_t estimate,
               std::string& error, bool mirror = true);

    // Appends delta segment files to the entry `base_serial`, extending it
    // from `from_tokens`.  `rows` carries one (row_base, cells) pair per stage.
    bool append(uint64_t base_serial, int64_t from_tokens,
                const std::vector<std::pair<int64_t, int64_t>>& rows,
                const Snapshot& delta, const Identity& identity, uint64_t estimate,
                std::string& error, bool mirror = true);

    void touch(uint64_t serial);
    void erase(uint64_t serial, const char* reason = "erase");
    void clear();
    void guard(uint64_t serial);
    void unguard();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// Reads the segments of an entry's chain in order (base first, then deltas),
// grouped per stage.  A non-journal entry returns one stage with its single
// base segment; `segments_by_stage` is only replaced on success.
bool read_chain(const DiskCache& cache, uint64_t serial, const Identity& identity,
                std::vector<std::vector<Snapshot>>& segments_by_stage, std::string& error);

// Restores an entry as one complete image: reads its chain and merges every
// stage (stage 0 is the body, further stages come back as `stage_images`).
// With a positive `to_rows`, every layer's KV rows are clipped to that count
// (the partial-prefix reuse case): buffers must be row-aligned or the call
// fails clearly; `live`/`checkpoints` are not clipped, prefix coverage stays
// with `best()`.  This materializes buffers in RAM (~size-per-token times the
// rows read); the block-view reader remains a future optimization behind the
// same signature.  `merged` is only replaced on success.
bool merged_chain(const DiskCache& cache, uint64_t serial, const Identity& identity,
                  Snapshot& merged, std::string& error, int64_t to_rows = -1);

} // namespace kv_journal
