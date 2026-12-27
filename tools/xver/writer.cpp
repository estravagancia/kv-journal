// Cross-version writer (objective B / B2): writes one journal entry (whole store
// + one append, two stages) with the library it is linked against, then hashes
// every file it left on disk.  Run once per library version over separate roots:
// identical hashes prove the on-disk format did not change.  Fixture rules are
// the chain test's: the padded base keeps stage-0 above twice the delta bytes,
// or the half-of-base guard compacts instead of journaling.
#include "xver_img.hpp"

#include <filesystem>
#include <map>
#include <string>

namespace fs = std::filesystem;
using namespace xver;

int main(int argc, char** argv) {
    if (argc < 3) {
        std::fprintf(stderr, "usage: %s <root> <label>\n", argv[0]);
        return 1;
    }
    const std::string root = argv[1], label = argv[2];
    fs::remove_all(root);
    fs::create_directories(root);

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
    if (!cache.store(image_for(kBaseTokens, 0, 1, 4u << 20), kIdentity, 8u << 20, error)) {
        std::fprintf(stderr, "store: %s\n", error.c_str());
        return 1;
    }
    // best() so we get the serial the cache assigned.
    std::vector<Token> probe;
    for (int64_t i = 0; i < kBaseTokens + kDeltaRows + 1; ++i) probe.push_back(static_cast<Token>(i + 1));
    const uint64_t serial = cache.best(probe, {}, true).serial;
    if (!serial) {
        std::fprintf(stderr, "no entry after store\n");
        return 1;
    }
    Snapshot delta = image_for(kBaseTokens + kDeltaRows, kBaseTokens, 2);
    if (!cache.append(serial, kBaseTokens, {{kBaseTokens, kDeltaRows}, {kBaseTokens, kDeltaRows}}, delta,
                      kIdentity, 2u << 20, error)) {
        std::fprintf(stderr, "append: %s\n", error.c_str());
        return 1;
    }
    cache.close();

    std::map<std::string, uint64_t> hashes;
    uint64_t total = 0;
    for (const auto& e : fs::recursive_directory_iterator(root)) {
        if (!e.is_regular_file()) continue;
        const std::string rel = fs::relative(e.path(), root).string();
        const uint64_t h = fnv(e.path().string());
        hashes[rel] = h;
        total ^= h;
    }
    for (const auto& [rel, h] : hashes) std::printf("%s %016llx\n", rel.c_str(), (unsigned long long)h);
    std::printf("XVER-WROTE %s serial=%llu total=%016llx\n", label.c_str(), (unsigned long long)serial,
                (unsigned long long)total);
    return 0;
}
