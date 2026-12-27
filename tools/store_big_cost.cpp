// SPDX-License-Identifier: MIT-0
// Measures store() of ONE whole snapshot (the shape a motor writes on eviction) at
// the sizes observed live on 2026-12-27, with the same payload bytes as the engine's
// parked entries (~33,760 B/token geometry: 1.29/2.04/2.36/5.06 GB).  One process
// per size, fresh store directory, single store each: this isolates library cost
// from the engine.  CPU only, no model.  Seeded data.
// Ad-hoc tool (not in CMakeLists): build with
//   g++ -O2 -std=c++20 -Iinclude tools/store_big_cost.cpp src/kv_journal.cpp src/conversation_file.cpp -o kvj_store_bench
// Run: kvj_store_bench <tokens>
#include "kv_journal/kv_journal.hpp"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <unistd.h>
#include <vector>

namespace fs = std::filesystem;
using namespace kv_journal;

int main(int argc, char** argv) {
    const int64_t tokens = argc > 1 ? std::atoll(argv[1]) : 38330;
    if (tokens < 1024) { std::fprintf(stderr, "tokens >= 1024\n"); return 2; }
    Snapshot s;
    s.geometry.fill(3);
    s.layer_lo = 0;
    s.layer_hi = 2;
    s.live.ids.resize(static_cast<size_t>(tokens));
    for (int64_t i = 0; i < tokens; ++i) s.live.ids[static_cast<size_t>(i)] = static_cast<Token>(i + 1);
    s.live.gdn = {1, 2, 3, 4};
    s.live.ple.assign(4u << 20, 0x5A);                       // 4 MiB, as in chain_cost geometry
    // Engine shape (what the exercise's adapter actually sends): one KvLayer per model
    // layer group, small enough to serialize completely.  A single giant layer silently
    // loses its KV section (anomaly found 2026-12-27, minimal repro in
    // /tmp/opencode/probe_dbg.cpp) and would understate every measure.
    // heads*head_dim*page = 2104 B/cell per layer x 16 layers = 33,664 B/token, plus
    // 16 B pooled + ids + 4 MiB ple ~= the 33,760 B/token of the engine's first entry
    // (1,294,232,816 B / 38,330 tokens).
    uint64_t x = 0x243F6A8885A308D3ull;   // splitmix64: incompressible like real int8 KV
    auto rnd = [&](size_t n) {
        std::vector<uint8_t> v(n);
        for (auto& b : v) { x += 0x9E3779B97F4A7C15ull; uint64_t z = x;
            z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull; z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
            b = static_cast<uint8_t>(z ^ (z >> 31)); }
        return v;
    };
    uint64_t payload = s.live.ple.size() + s.live.ids.size() * 4 + 262144;
    for (int part = 0; part < 16; ++part) {
        KvLayer layer;
        layer.format = 4;
        layer.cells = tokens;
        layer.heads = 1;
        layer.head_dim = 2104;
        layer.page_size = 1;
        layer.pooled_rows = tokens / 4;
        layer.idx_dim = 4;
        layer.row_base = 0;
        layer.k = rnd(static_cast<size_t>(tokens) * 2104);
        layer.pooled = rnd(static_cast<size_t>(tokens) * 4);
        payload += static_cast<uint64_t>(layer.k.size()) + layer.pooled.size();
        s.kv.push_back(std::move(layer));
    }
    s.layer_hi = 15;

    const auto root = fs::path("/tmp/opencode") / ("kvj-store-bench-" + std::to_string(getpid()));
    fs::remove_all(root);
    fs::create_directories(root);
    fs::permissions(root, fs::perms::owner_all);  // el guard del paquete exige 0700
    DiskCache::Options options;
    options.budget = 13ull << 30;   // above every case, no guard pressure
    options.min_tokens = 1024;    // same value the exercise's engine used
    options.persistent = true;
    options.compatibility = 11;
    options.max_tokens = 300000;
    const Identity identity{7, 8};
    DiskCache cache;
    std::string error;
    if (!cache.open(root.string(), options, error)) { std::fprintf(stderr, "open: %s\n", error.c_str()); return 1; }
    const auto t0 = std::chrono::steady_clock::now();
    if (!cache.store(s, identity, payload, error)) { std::fprintf(stderr, "store: %s\n", error.c_str()); return 1; }
    const auto t1 = std::chrono::steady_clock::now();
    cache.close();
    double ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
    uint64_t on_disk = 0;
    for (const auto& e : fs::recursive_directory_iterator(root))
        if (e.is_regular_file()) on_disk += e.file_size();
    fs::remove_all(root);
    std::printf("tokens=%lld payload=%llu store_ms=%.1f on_disk=%llu GB_per_s=%.2f\n",
                (long long)tokens, (unsigned long long)payload, ms,
                (unsigned long long)on_disk,
                ms > 0 ? (double)on_disk / (ms / 1000.0) / 1e9 : 0.0);
    return 0;
}
