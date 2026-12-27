// Cross-version reader (objective B / B2): opens a root written by the OTHER
// library version and reads the entry back through the hand-rolled path only
// (find + segment_path + read_snapshot + merge_segments), the subset shared by
// v0.1.3 and the renamed branch.  Verifies row contents and hashes the files.
#include "xver_img.hpp"

#include <algorithm>
#include <filesystem>

namespace fs = std::filesystem;
using namespace xver;

int main(int argc, char** argv) {
    if (argc < 3) {
        std::fprintf(stderr, "usage: %s <root> <label>\n", argv[0]);
        return 1;
    }
    const std::string root = argv[1], label = argv[2];
    DiskCache cache;
    DiskCache::Options opt;
    opt.budget = 64ull << 30;
    opt.persistent = true;
    opt.name_space = kNamespace;
    std::string error;
    if (!cache.open(root, opt, error)) {
        std::fprintf(stderr, "open: %s\n", error.c_str());
        return 1;
    }
    std::vector<Token> probe;
    for (int64_t i = 0; i < kBaseTokens + kDeltaRows + 1; ++i) probe.push_back(static_cast<Token>(i + 1));
    uint64_t serial = cache.best(probe, {}, true).serial;
    if (!serial) { // diagnostic fallback: was the entry indexed at all?
        for (uint64_t s = 1; s <= 20; ++s)
            if (cache.find(s)) {
                std::fprintf(stderr, "diag: find(%llu) exists but best() missed it\n", (unsigned long long)s);
                serial = s;
                break;
            }
    }
    if (!serial) {
        std::fprintf(stderr, "XVER-READ-FAIL %s: no entry\n", label.c_str());
        return 1;
    }
    const auto entry = *cache.find(serial);
    // Segment counts: from chain when the library exposes it, otherwise probe
    // (a v1-style entry has one file per stage; a journal entry adds one delta).
    const size_t stages = std::max<size_t>(1, entry.chain.size());
    std::vector<std::vector<Snapshot>> segments_by_stage(stages);
    for (size_t stage = 0; stage < stages; ++stage) {
        size_t count = entry.chain.empty() ? 0 : entry.chain[stage].size();
        if (count == 0)
            while (!cache.segment_path(serial, stage, count).empty() &&
                   fs::exists(cache.segment_path(serial, stage, count)))
                ++count;
        for (size_t index = 0; index < count; ++index) {
            const std::string path = cache.segment_path(serial, stage, index);
            Snapshot seg;
            if (!read_snapshot(path, kIdentity, seg, error)) {
                std::fprintf(stderr, "XVER-READ-FAIL %s: %s: %s\n", label.c_str(), path.c_str(), error.c_str());
                return 1;
            }
            segments_by_stage[stage].push_back(std::move(seg));
        }
    }
    for (size_t stage = 0; stage < stages; ++stage)
        for (size_t i = 0; i < segments_by_stage[stage].size(); ++i)
            std::fprintf(stderr, "stage%zu segment[%zu]: cells=%lld row_base=%lld\n", stage, i,
                         (long long)segments_by_stage[stage][i].kv[0].cells,
                         (long long)segments_by_stage[stage][i].kv[0].row_base);
    // Merge per stage (same grouping as merged_chain), then re-attach stages.
    Snapshot merged;
    std::vector<Snapshot> stage_images;
    for (size_t stage = 0; stage < stages; ++stage) {
        Snapshot image;
        if (!merge_segments(image, std::move(segments_by_stage[stage]), error)) {
            std::fprintf(stderr, "XVER-READ-FAIL %s: merge stage %zu: %s\n", label.c_str(), stage, error.c_str());
            return 1;
        }
        if (stage == 0) merged = std::move(image);
        else stage_images.push_back(std::move(image));
    }
    merged.stage_images = std::move(stage_images);
    const int64_t rows = kBaseTokens + kDeltaRows;
    bool ok = merged.kv.size() == 1 && merged.stage_images.size() == 1 &&
              merged.stage_images[0].kv.size() == 1 && merged.kv[0].cells == rows;
    for (int64_t row = 0; ok && row < rows; ++row) {
        const uint8_t tag = row < kBaseTokens ? 1 : 2;
        ok = ok && merged.kv[0].k[static_cast<size_t>(row) * 8192] == tag &&
             merged.kv[0].v[static_cast<size_t>(row) * 8192] == static_cast<uint8_t>(tag ^ 0x11) &&
             merged.stage_images[0].kv[0].k[static_cast<size_t>(row) * 8192] == tag;
    }
    uint64_t total = 0;
    for (const auto& e : fs::recursive_directory_iterator(root)) {
        if (e.is_regular_file()) total ^= fnv(e.path().string());
    }
    std::printf("XVER-READ-%s %s serial=%llu rows=%lld total=%016llx\n", ok ? "OK" : "FAIL", label.c_str(),
                (unsigned long long)serial, (long long)rows, (unsigned long long)total);
    return ok ? 0 : 1;
}
