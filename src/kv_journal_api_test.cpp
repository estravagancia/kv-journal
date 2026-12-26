// SPDX-License-Identifier: MIT-0
#include "kv_journal/kv_journal.hpp"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>
#include <unistd.h>

namespace fs = std::filesystem;
using namespace kv_journal;

static void check(bool ok, const char* message) {
    if (!ok) {
        std::fprintf(stderr, "FAIL %s\n", message);
        std::exit(1);
    }
}

static Snapshot base_snapshot() {
    Snapshot s;
    s.geometry.fill(7);
    s.layer_lo = 0;
    s.layer_hi = 4;
    s.live.ids = {1, 2, 3, 4, 5, 6, 7, 8};
    s.live.imgs = {{0, 11}, {4, 22}};
    s.live.gdn = {1, 2, 3, 4};
    s.live.used = 42;
    s.checkpoints.push_back(s.live);
    s.checkpoints.back().ids.resize(7);

    KvLayer layer;
    layer.format = 4;
    layer.cells = 8;
    layer.heads = 1;
    layer.head_dim = 4;
    layer.page_size = 4;
    layer.pooled_rows = 2;
    layer.idx_dim = 4;
    layer.k.resize(32);
    for (size_t i = 0; i < layer.k.size(); ++i) layer.k[i] = static_cast<uint8_t>(i);
    layer.pooled.resize(32, 0xAB);
    s.kv.push_back(std::move(layer));
    return s;
}

static Snapshot delta_snapshot() {
    Snapshot s = base_snapshot();
    s.live.ids = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12};
    s.live.used = 99;
    s.checkpoints.clear();
    KvLayer& layer = s.kv[0];
    layer.row_base = 8;
    layer.cells = 4;
    layer.pooled_rows = 1;
    layer.k.resize(16);
    for (size_t i = 0; i < layer.k.size(); ++i) layer.k[i] = static_cast<uint8_t>(100 + i);
    layer.pooled.assign(16, 0xCD);
    return s;
}

int main() {
    const auto dir = fs::temp_directory_path() / ("kv-journal-api-test-" + std::to_string(getpid()));
    fs::remove_all(dir);
    fs::create_directory(dir);
    fs::permissions(dir, fs::perms::owner_all);

    const std::string path = (dir / "session.bin").string();
    const Identity identity{123, 456};
    const Snapshot original = base_snapshot();
    std::string error;
    size_t bytes = 0;
    Status status;
    check(write_snapshot(path, original, identity, error, &bytes, &status), "write snapshot");
    check(bytes > 0 && status.error == Error::none, "write reports bytes and no error");
    check(fs::exists(path), "file exists");

    Snapshot loaded;
    check(read_snapshot(path, identity, loaded, error, &bytes, &status), "read snapshot");
    check(loaded.geometry == original.geometry && loaded.layer_lo == original.layer_lo &&
          loaded.layer_hi == original.layer_hi && loaded.cvec == original.cvec, "metadata roundtrip");
    check(loaded.live.ids == original.live.ids && loaded.live.imgs.size() == original.live.imgs.size() &&
          loaded.live.imgs[1].hash == original.live.imgs[1].hash, "live checkpoint roundtrip");
    check(loaded.checkpoints.size() == 1 && loaded.checkpoints[0].ids == original.checkpoints[0].ids,
          "checkpoint list roundtrip");
    check(loaded.kv.size() == 1 && loaded.kv[0].k == original.kv[0].k &&
          loaded.kv[0].pooled == original.kv[0].pooled && loaded.kv[0].idx_dim == 4, "KV roundtrip");

    Snapshot untouched;
    untouched.live.ids = {77};
    check(!read_snapshot(path, Identity{123, 457}, untouched, error), "wrong identity refused");
    check(untouched.live.ids.size() == 1 && untouched.live.ids[0] == 77, "failed read leaves output untouched");
    check(error.find("identity") != std::string::npos || !error.empty(), "failure carries a reason");

    Snapshot merged;
    check(merge_segments(merged, {base_snapshot(), delta_snapshot()}, error), "merge chain");
    check(merged.live.ids.size() == 12 && merged.live.ids.back() == 12, "merge takes newest live state");
    check(merged.kv.size() == 1 && merged.kv[0].cells == 12 && merged.kv[0].pooled_rows == 3 &&
          merged.kv[0].row_base == 0, "merge computes composite extent");
    check(merged.kv[0].k.size() == 48 && merged.kv[0].k[0] == 0 && merged.kv[0].k[32] == 100 &&
          merged.kv[0].k[47] == 115, "merge routes K rows from both segments");
    check(merged.kv[0].pooled.size() == 48 && merged.kv[0].pooled[32] == 0xCD, "merge routes indexer rows");
    check(merged.checkpoints.size() == 1, "merge keeps base checkpoints");

    Snapshot one;
    check(merge_segments(one, {base_snapshot()}, error), "single segment merge");
    check(one.live.ids == original.live.ids, "single segment identity");
    check(!merge_segments(one, {}, error), "empty chain refused");

    fs::remove_all(dir);
    std::puts("kv_journal_api_test passed");
    return 0;
}
