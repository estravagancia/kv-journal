// SPDX-License-Identifier: MIT-0
#include "kv_journal/kv_journal.hpp"

#include <cstdio>
#include <string>

int main(int argc, char** argv) {
    const std::string path = argc > 1 ? argv[1] : "snapshot.bin";
    kv_journal::Snapshot snapshot;
    snapshot.geometry.fill(0);
    snapshot.layer_lo = 0;
    snapshot.layer_hi = 1;
    snapshot.live.ids = {1, 2, 3, 4};
    snapshot.live.gdn = {1, 2, 3, 4};
    snapshot.cvec = true;

    kv_journal::Identity identity{1, 1};
    std::string error;
    size_t bytes = 0;
    if (!kv_journal::write_snapshot(path, snapshot, identity, error, &bytes)) {
        std::fprintf(stderr, "write failed: %s\n", error.c_str());
        return 1;
    }

    kv_journal::Snapshot loaded;
    if (!kv_journal::read_snapshot(path, identity, loaded, error, &bytes)) {
        std::fprintf(stderr, "read failed: %s\n", error.c_str());
        return 1;
    }
    std::printf("wrote and read %zu bytes, %zu tokens\n", bytes, loaded.live.ids.size());
    return 0;
}
