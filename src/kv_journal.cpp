// SPDX-License-Identifier: MIT-0
#include "kv_journal/kv_journal.hpp"

#include "internal/core/conversation_cache.hpp"
#include "internal/core/conversation_disk.hpp"
#include "internal/core/conversation_file.hpp"

#include <cstring>
#include <filesystem>
#include <memory>
#include <utility>

namespace kv_journal {
namespace {

using namespace kv_journal::core;

ConversationBuffer to_buffer(const std::vector<uint8_t>& bytes) {
    ConversationBuffer buffer;
    if (bytes.empty()) return buffer;
    buffer.resize(bytes.size());
    buffer.visit(0, bytes.size(), [&](uint8_t* dst, size_t n, size_t at) {
        std::memcpy(dst, bytes.data() + at, n);
        return true;
    });
    return buffer;
}

bool from_buffer(const ConversationBuffer& buffer, std::vector<uint8_t>& out, std::string& error) {
    out.resize(buffer.size());
    if (!out.empty() && !buffer.read(out.data(), 0, out.size())) {
        if (error.empty()) error = "kv_journal: read of a snapshot buffer failed";
        out.clear();
        return false;
    }
    return true;
}

ConversationCheckpoint to_internal(const Checkpoint& in) {
    ConversationCheckpoint out;
    out.ids = in.ids;
    for (const auto& image : in.imgs) out.imgs.push_back({image.start, image.hash});
    out.gdn = in.gdn;
    out.ple = in.ple;
    out.tails = in.tails;
    out.dead = in.dead;
    out.block_pos = in.block_pos;
    out.used = in.used;
    out.pinned = in.shared;
    return out;
}

bool from_internal(const ConversationCheckpoint& in, Checkpoint& out) {
    out.ids = in.ids;
    out.imgs.clear();
    out.imgs.reserve(in.imgs.size());
    for (const auto& image : in.imgs) out.imgs.push_back({image.start, image.hash});
    out.gdn = in.gdn;
    out.ple = in.ple;
    out.tails = in.tails;
    out.dead = in.dead;
    out.block_pos = in.block_pos;
    out.used = in.used;
    out.shared = in.pinned;
    return true;
}

ConversationKv to_internal(const KvLayer& in) {
    ConversationKv out;
    out.format = in.format;
    out.cells = in.cells;
    out.heads = in.heads;
    out.head_dim = in.head_dim;
    out.page_size = in.page_size;
    out.pooled_rows = in.pooled_rows;
    out.idx_dim = in.idx_dim;
    out.row_base = in.row_base;
    out.k = to_buffer(in.k);
    out.v = to_buffer(in.v);
    out.k_scale = to_buffer(in.k_scale);
    out.v_scale = to_buffer(in.v_scale);
    out.pooled = to_buffer(in.pooled);
    return out;
}

bool from_internal(const ConversationKv& in, KvLayer& out, std::string& error) {
    out.format = in.format;
    out.cells = in.cells;
    out.heads = in.heads;
    out.head_dim = in.head_dim;
    out.page_size = in.page_size;
    out.pooled_rows = in.pooled_rows;
    out.idx_dim = in.idx_dim;
    out.row_base = in.row_base;
    return from_buffer(in.k, out.k, error) && from_buffer(in.v, out.v, error) &&
           from_buffer(in.k_scale, out.k_scale, error) && from_buffer(in.v_scale, out.v_scale, error) &&
           from_buffer(in.pooled, out.pooled, error);
}

SavedConversation to_internal(const Snapshot& in) {
    SavedConversation out;
    out.geometry = in.geometry;
    out.layer_lo = in.layer_lo;
    out.layer_hi = in.layer_hi;
    out.live = to_internal(in.live);
    out.checkpoints.reserve(in.checkpoints.size());
    for (const auto& checkpoint : in.checkpoints) out.checkpoints.push_back(to_internal(checkpoint));
    out.kv.reserve(in.kv.size());
    for (const auto& layer : in.kv) out.kv.push_back(to_internal(layer));
    out.cvec = in.cvec;
    out.stage_images.reserve(in.stage_images.size());
    for (const auto& stage : in.stage_images) out.stage_images.push_back(to_internal(stage));
    return out;
}

bool from_internal(const SavedConversation& in, Snapshot& out, std::string& error) {
    out.geometry = in.geometry;
    out.layer_lo = in.layer_lo;
    out.layer_hi = in.layer_hi;
    from_internal(in.live, out.live);
    out.checkpoints.clear();
    out.checkpoints.reserve(in.checkpoints.size());
    for (const auto& checkpoint : in.checkpoints) {
        Checkpoint converted;
        from_internal(checkpoint, converted);
        out.checkpoints.push_back(std::move(converted));
    }
    out.kv.clear();
    out.kv.reserve(in.kv.size());
    for (const auto& layer : in.kv) {
        KvLayer converted;
        if (!from_internal(layer, converted, error)) return false;
        out.kv.push_back(std::move(converted));
    }
    out.cvec = in.cvec;
    out.stage_images.clear();
    out.stage_images.reserve(in.stage_images.size());
    for (const auto& stage : in.stage_images) {
        Snapshot converted;
        if (!from_internal(stage, converted, error)) return false;
        out.stage_images.push_back(std::move(converted));
    }
    return true;
}

Error to_public(SessionError error) {
    switch (error) {
        case SessionError::none: return Error::none;
        case SessionError::invalid: return Error::invalid;
        case SessionError::storage: return Error::storage;
        case SessionError::memory: return Error::memory;
        case SessionError::io: return Error::io;
    }
    return Error::io;
}

} // namespace

const char* error_name(Error error) noexcept {
    switch (error) {
        case Error::none: return "none";
        case Error::invalid: return "invalid";
        case Error::storage: return "storage";
        case Error::memory: return "memory";
        case Error::io: return "io";
    }
    return "io";
}

bool write_snapshot(const std::string& path, const Snapshot& snapshot, const Identity& identity,
                    std::string& error, size_t* bytes, Status* status) {
    error.clear();
    SessionStatus internal_status;
    size_t written = 0;
    const SavedConversation image = to_internal(snapshot);
    const bool ok = session_file_write(path, image, {identity.model, identity.config}, written, error,
                                       {}, &internal_status);
    if (bytes) *bytes = written;
    if (status) *status = {to_public(internal_status.error), internal_status.published,
                           internal_status.dir_flush_unsupported};
    return ok;
}

bool read_snapshot(const std::string& path, const Identity& identity, Snapshot& out,
                   std::string& error, size_t* bytes, Status* status) {
    error.clear();
    SessionStatus internal_status;
    size_t read = 0;
    SavedConversation parsed;
    const bool ok = session_file_read(path, {identity.model, identity.config}, parsed, read, error,
                                      {}, &internal_status);
    if (bytes) *bytes = read;
    if (status) *status = {to_public(internal_status.error), internal_status.published,
                           internal_status.dir_flush_unsupported};
    if (!ok) return false;
    Snapshot converted;
    if (!from_internal(parsed, converted, error)) return false;
    out = std::move(converted);
    return true;
}

bool merge_segments(Snapshot& merged, std::vector<Snapshot> segments, std::string& error) {
    error.clear();
    if (segments.empty()) {
        error = "kv_journal: merge requires at least one segment";
        return false;
    }
    std::vector<SavedConversation> internal;
    internal.reserve(segments.size());
    for (auto& segment : segments) internal.push_back(to_internal(segment));
    SavedConversation result;
    if (!conversation_journal_merge(result, std::move(internal), error)) return false;
    Snapshot converted;
    if (!from_internal(result, converted, error)) return false;
    merged = std::move(converted);
    return true;
}

struct DiskCache::Impl {
    ConversationDiskCache cache;
};

DiskCache::DiskCache() : impl_(std::make_unique<Impl>()) {}
DiskCache::~DiskCache() = default;
DiskCache::DiskCache(DiskCache&&) noexcept = default;
DiskCache& DiskCache::operator=(DiskCache&&) noexcept = default;

namespace {

bool valid_namespace(const std::string& name) {
    if (name.empty() || name == "." || name == "..") return false;
    for (char c : name) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                        (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-';
        if (!ok) return false;
    }
    return true;
}

} // namespace

bool DiskCache::open(const std::string& root, const Options& options, std::string& error) {
    error.clear();
    std::string effective_root = root;
    if (!options.name_space.empty()) {
        if (!valid_namespace(options.name_space)) {
            error = "kv_journal: invalid namespace name";
            return false;
        }
        if (!root.empty()) {
            namespace fs = std::filesystem;
            effective_root = (fs::path(root) / "namespaces" / options.name_space).string();
        }
    }
    return impl_->cache.open(effective_root, options.budget, options.min_tokens, error, options.persistent,
                             options.compatibility, options.max_tokens, options.max_shared_prefixes,
                             options.min_shared_spacing);
}

void DiskCache::close() { impl_ = std::make_unique<Impl>(); }
bool DiskCache::is_open() const { return impl_->cache.enabled(); }
bool DiskCache::enabled() const { return impl_->cache.enabled(); }
bool DiskCache::wants(size_t tokens) const { return impl_->cache.wants(tokens); }
uint64_t DiskCache::bytes() const { return impl_->cache.bytes(); }
size_t DiskCache::size() const { return impl_->cache.size(); }

DiskCache::Match DiskCache::best(const std::vector<Token>& ids, const std::vector<ImageKey>& imgs,
                                 bool cvec) const {
    std::vector<ConversationImageKey> internal_imgs;
    internal_imgs.reserve(imgs.size());
    for (const auto& image : imgs) internal_imgs.push_back({image.start, image.hash});
    const auto match = impl_->cache.best(ids, internal_imgs, cvec);
    return {match.serial, match.tokens, match.live};
}

std::optional<DiskCache::Entry> DiskCache::find(uint64_t serial) const {
    const auto* entry = impl_->cache.find(serial);
    if (!entry) return std::nullopt;
    Entry out;
    out.serial = entry->serial;
    out.used = entry->used;
    out.bytes = entry->bytes;
    out.cvec = entry->cvec;
    out.live_ids = entry->live.ids;
    out.live_imgs.reserve(entry->live.imgs.size());
    for (const auto& image : entry->live.imgs) out.live_imgs.push_back({image.start, image.hash});
    out.is_journal = entry->journal();
    out.chain.reserve(entry->chain.size());
    for (const auto& stage : entry->chain) {
        std::vector<Segment> segments;
        segments.reserve(stage.size());
        for (const auto& segment : stage)
            segments.push_back({segment.row_base, segment.cells, segment.bytes});
        out.chain.push_back(std::move(segments));
    }
    return out;
}

std::string DiskCache::segment_path(uint64_t serial, size_t stage, size_t index) const {
    const auto* entry = impl_->cache.find(serial);
    if (!entry || stage >= entry->files.size()) return {};
    return ConversationDiskCache::segment_path(*entry, stage, index).string();
}

bool DiskCache::store(const Snapshot& snapshot, const Identity& identity, uint64_t estimate,
                      std::string& error, bool mirror) {
    error.clear();
    std::vector<SavedConversation> parts;
    parts.reserve(1 + snapshot.stage_images.size());
    parts.push_back(to_internal(snapshot));
    for (const auto& stage : snapshot.stage_images) parts.push_back(to_internal(stage));

    std::vector<ConversationImageKey> imgs;
    imgs.reserve(snapshot.live.imgs.size());
    for (const auto& image : snapshot.live.imgs) imgs.push_back({image.start, image.hash});
    std::vector<ConversationCheckpoint> checks;
    checks.reserve(snapshot.checkpoints.size());
    for (const auto& checkpoint : snapshot.checkpoints) checks.push_back(to_internal(checkpoint));

    const SessionFileIdentity file_identity{identity.model, identity.config};
    return impl_->cache.store(
        snapshot.live.ids, imgs, checks, snapshot.cvec, parts.size(), estimate,
        [&](const std::string& path, size_t stage, size_t& bytes, std::string& why) {
            if (stage >= parts.size()) {
                why = "kv_journal: stage index out of range";
                return false;
            }
            SessionStatus status;
            const bool ok = session_file_write(path, parts[stage], file_identity, bytes, why, {}, &status);
            if (!ok && why.empty()) why = "kv_journal: session file write failed";
            return ok;
        },
        error, mirror, snapshot.shared_prefixes);
}

bool DiskCache::append(uint64_t base_serial, int64_t from_tokens,
                       const std::vector<std::pair<int64_t, int64_t>>& rows,
                       const Snapshot& delta, const Identity& identity, uint64_t estimate,
                       std::string& error, bool mirror) {
    error.clear();
    std::vector<SavedConversation> parts;
    parts.reserve(1 + delta.stage_images.size());
    parts.push_back(to_internal(delta));
    for (const auto& stage : delta.stage_images) parts.push_back(to_internal(stage));

    std::vector<ConversationImageKey> imgs;
    imgs.reserve(delta.live.imgs.size());
    for (const auto& image : delta.live.imgs) imgs.push_back({image.start, image.hash});
    std::vector<ConversationCheckpoint> checks;
    checks.reserve(delta.checkpoints.size());
    for (const auto& checkpoint : delta.checkpoints) checks.push_back(to_internal(checkpoint));

    const SessionFileIdentity file_identity{identity.model, identity.config};
    return impl_->cache.store_journal(
        delta.live.ids, imgs, checks, delta.cvec, base_serial, from_tokens, rows, estimate,
        [&](const std::string& path, size_t stage, size_t& bytes, std::string& why) {
            if (stage >= parts.size()) {
                why = "kv_journal: stage index out of range";
                return false;
            }
            SessionStatus status;
            const bool ok = session_file_write(path, parts[stage], file_identity, bytes, why, {}, &status);
            if (!ok && why.empty()) why = "kv_journal: session file write failed";
            return ok;
        },
        error, mirror, delta.shared_prefixes);
}

void DiskCache::touch(uint64_t serial) { impl_->cache.touch(serial); }
void DiskCache::erase(uint64_t serial, const char* reason) { impl_->cache.erase(serial, reason); }
void DiskCache::clear() { impl_->cache.clear(); }
void DiskCache::guard(uint64_t serial) { impl_->cache.guard(serial); }
void DiskCache::unguard() { impl_->cache.unguard(); }

namespace {

// Clips one row-major buffer to `to_rows` rows.  An empty buffer passes
// through: it is absent data, not a shorter one.  A buffer whose size is not
// a whole number of rows cannot be cut at a row boundary: refuse, don't guess.
bool clip_rows(std::vector<uint8_t>& buffer, int64_t rows, int64_t to_rows, const std::string& what,
               std::string& error) {
    if (buffer.empty() || rows <= 0) return true;
    if (buffer.size() % static_cast<size_t>(rows) != 0) {
        error = what + ": buffer is not row-aligned, cannot clip to a row count";
        return false;
    }
    buffer.resize(static_cast<size_t>(to_rows) * (buffer.size() / static_cast<size_t>(rows)));
    return true;
}

bool clip_image_rows(Snapshot& image, int64_t to_rows, size_t stage, std::string& error) {
    for (auto& layer : image.kv) {
        if (layer.cells <= to_rows) continue;
        const std::string what = "merged_chain: stage " + std::to_string(stage) + " layer (cells " +
                                 std::to_string(layer.cells) + ")";
        if (!clip_rows(layer.k, layer.cells, to_rows, what + " k", error)) return false;
        if (!clip_rows(layer.v, layer.cells, to_rows, what + " v", error)) return false;
        if (!clip_rows(layer.k_scale, layer.cells, to_rows, what + " k_scale", error)) return false;
        if (!clip_rows(layer.v_scale, layer.cells, to_rows, what + " v_scale", error)) return false;
        // `pooled_rows` counts indexer rows, one per `page_size` KV rows (merge invariant:
        // page_size == idx_block, conversation_cache.hpp:277), not KV rows.  Clip it to the
        // whole blocks that fit in `to_rows`; a layer with no indexer rows has no pooled
        // buffer to cut.
        if (layer.pooled_rows > 0 && layer.page_size <= 0) {
            error = what + " pooled: no page_size, cannot clip indexer rows";
            return false;
        }
        const int64_t pooled_to_rows = layer.page_size > 0 ? to_rows / layer.page_size : 0;
        if (layer.pooled_rows > pooled_to_rows) {
            if (!clip_rows(layer.pooled, layer.pooled_rows, pooled_to_rows, what + " pooled", error))
                return false;
            layer.pooled_rows = pooled_to_rows;
        }
        layer.cells = to_rows;
    }
    return true;
}

} // namespace

bool read_chain(const DiskCache& cache, uint64_t serial, const Identity& identity,
                std::vector<std::vector<Snapshot>>& segments_by_stage, std::string& error) {
    const auto entry = cache.find(serial);
    if (!entry) {
        error = "read_chain: no entry " + std::to_string(serial);
        return false;
    }
    std::vector<std::vector<Snapshot>> stages;
    stages.resize(entry->chain.empty() ? 1 : entry->chain.size());
    for (size_t stage = 0; stage < stages.size(); ++stage) {
        const size_t count = entry->chain.empty() ? 1 : entry->chain[stage].size();
        for (size_t index = 0; index < count; ++index) {
            const std::string where = "entry " + std::to_string(serial) + " stage " + std::to_string(stage) +
                                      " segment " + std::to_string(index);
            const std::string path = cache.segment_path(serial, stage, index);
            if (path.empty()) {
                error = "read_chain: " + where + " has no path";
                return false;
            }
            Snapshot segment;
            if (!read_snapshot(path, identity, segment, error)) {
                error = "read_chain: " + where + ": " + error;
                return false;
            }
            stages[stage].push_back(std::move(segment));
        }
    }
    segments_by_stage = std::move(stages);
    return true;
}

bool merged_chain(const DiskCache& cache, uint64_t serial, const Identity& identity, Snapshot& merged,
                  std::string& error, int64_t to_rows) {
    if (to_rows == 0) {
        error = "merged_chain: to_rows must be positive, or negative for no clip";
        return false;
    }
    std::vector<std::vector<Snapshot>> stages;
    if (!read_chain(cache, serial, identity, stages, error)) return false;
    Snapshot body;
    std::vector<Snapshot> stage_images;
    for (size_t stage = 0; stage < stages.size(); ++stage) {
        Snapshot image;
        if (!merge_segments(image, std::move(stages[stage]), error)) {
            error = "merged_chain: stage " + std::to_string(stage) + ": " + error;
            return false;
        }
        if (to_rows > 0 && !clip_image_rows(image, to_rows, stage, error)) return false;
        if (stage == 0) body = std::move(image);
        else stage_images.push_back(std::move(image));
    }
    body.stage_images = std::move(stage_images);
    merged = std::move(body);
    return true;
}

} // namespace kv_journal
