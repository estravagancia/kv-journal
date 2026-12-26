// SPDX-License-Identifier: MIT-0
// Boundaries of the disk-index commit (26-12 review): an injected failure at the index's own write, at
// the temp's fsync, at the rename, or at the folder flush must leave a consistent pair of memory and
// disk - either the old index stays authoritative and the new segments are rolled back, or (folder
// cannot flush, EINVAL) the commit stands, exactly like Publisher::publish() for session files.  Also
// two reader invariants: a v2 index whose stages end at different extents is refused, and a delta row
// count that would overflow int64_t in the writer's continuity sums is rejected before any arithmetic.
#include "strata/core/conversation_disk.hpp"

#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using namespace strata::core;
namespace fs = std::filesystem;

static void check(bool ok, const char* message) {
    if (!ok) {
        std::fprintf(stderr, "FAIL %s\n", message);
        std::exit(1);
    }
}

static std::string slurp(const fs::path& p) {
    std::ifstream f(p, std::ios::binary); return std::string(std::istreambuf_iterator<char>(f), {});
}

static void write_payload(const fs::path& p, size_t bytes) {
    std::ofstream f(p, std::ios::binary); f << std::string(bytes, 'x');
    check(bool(f), "payload wrote"); f.close();
    fs::permissions(p, fs::perms::owner_read | fs::perms::owner_write);
}

static auto base_writer() {
    return [](const std::string& file, size_t, size_t& n, std::string&) {
        std::ofstream f(file, std::ios::binary); f << std::string(4u << 20, 'A'); n = 4u << 20;
        const bool ok = bool(f); f.close();
        fs::permissions(file, fs::perms::owner_read | fs::perms::owner_write); return ok;
    };
}
static auto small_writer(size_t bytes) {
    return [bytes](const std::string& file, size_t, size_t& n, std::string&) {
        std::ofstream f(file, std::ios::binary); f << std::string(bytes, 'c'); n = bytes;
        const bool ok = bool(f); f.close();
        fs::permissions(file, fs::perms::owner_read | fs::perms::owner_write); return ok;
    };
}

// A persistent cache over its own fresh root, with one two-stage base entry of 60008 tokens.
struct Fixture {
    fs::path root;
    uint64_t serial = 0;
    std::string error;
    std::vector<int32_t> ids;    // 60008 tokens: the stored base
    std::vector<int32_t> ids2;   // 60010 tokens: a continuing conversation
    std::vector<std::pair<int64_t, int64_t>> rows{{60008, 4}, {60008, 4}};

    explicit Fixture(const char* name) {
        root = fs::temp_directory_path() / (std::string("kv-journal-fault-") + name + "-" + std::to_string(getpid()));
        fs::remove_all(root); fs::create_directory(root); fs::permissions(root, fs::perms::owner_all);
        ConversationDiskCache c;
        check(c.open((root / "store").string(), 32u << 20, 60001, error, true, 77, 200000), "open store");
        ids.assign(60008, 1);
        check(c.store(ids, {}, {}, true, 2, 16u << 20, base_writer(), error), "store base");
        ids2 = ids; ids2.push_back(2); ids2.push_back(3);   // a continuing conversation, strictly longer
        serial = c.best(ids2, {}, true).serial;
        check(serial != 0, "base stored");
    }

    // run store_journal once with one write() step failing (nullptr = none); 60008: the base's live
    // length.  The fault is armed only around store_journal: open() itself syncs the cache root and
    // would otherwise fail before any index byte is written.
    bool append(const char* fault_step = nullptr, int fault_err = 0,
                std::vector<std::pair<int64_t, int64_t>> rows_in = {}) {
        ConversationDiskCache c;
        if (!c.open((root / "store").string(), 32u << 20, 60001, error, true, 77, 200000)) return false;
        disk_index::set_injected_fault(fault_step, fault_err);
        const bool r = c.store_journal(ids2, {}, {}, true, serial, 60008,
                                       rows_in.empty() ? rows : rows_in, 1000, small_writer(100), error);
        disk_index::set_injected_fault(nullptr, 0);
        return r;
    }
    fs::path entry_dir() {
        ConversationDiskCache c;
        check(c.open((root / "store").string(), 32u << 20, 60001, error, true, 77, 200000), "reopen fixture");
        const auto* e = c.find(serial);
        check(e != nullptr, "base entry present");
        return e->dir;
    }    void cleanup() { fs::remove_all(root); }
};

// Reopen and report how many entries survive validation.
static size_t reopen_entries(const fs::path& root) {
    ConversationDiskCache c; std::string err;
    if (!c.open((root / "store").string(), 32u << 20, 60001, err, true, 77, 200000)) {
        std::fprintf(stderr, "reopen failed: %s\n", err.c_str());
        return 999;
    }
    return c.size();
}

// Hand-built v2 index (mirrors the writer's byte layout; the magic constant is copied on purpose: the
// point of the test is what an INDEPENDENT writer would produce).  The two stage chains end at 104 and
// at (104 + extra_cells - 4): with extra_cells 4 both stages agree; anything else disagrees.
static std::vector<uint8_t> craft_index(uint64_t serial, int64_t last_delta_cells) {
    const uint64_t magic_v2 = 0x00325849564B5453ull;
    const auto build = [&](uint64_t bytes_field) {
        disk_index::Codec c;
        c.put(magic_v2); c.put(77ull); c.put(serial); c.put(1ull); c.put(1ull); c.put(2ull);
        c.put(bytes_field);
        c.put(4ull); for (uint32_t t = 1; t <= 4; ++t) c.put(t, 4); c.put(0ull);   // live checkpoint
        c.put(0ull);                                                                // no extra checkpoints
        for (int64_t cells : {int64_t(4), last_delta_cells}) {                     // two stages
            c.put(2ull);
            c.put(0ull); c.put(100ull); c.put(200ull);
            c.put(100ull); c.put(cells); c.put(100ull);
        }
        c.put(disk_index::hash(c.b, c.b.size()));
        return std::move(c.b);
    };
    const uint64_t total = uint64_t(build(0).size()) + 200 + 100 + 200 + 100;
    return build(total);
}

int main() {
    // 1) Writer guard: a row count that would overflow the int64_t continuity sums is rejected.
    {
        Fixture f("overflow");
        disk_index::set_injected_fault(nullptr, 0);
        ConversationDiskCache c;
        check(c.open((f.root / "store").string(), 32u << 20, 60001, f.error, true, 77, 200000), "open overflow");
        const auto before = c.bytes();
        check(!c.store_journal(f.ids2, {}, {}, true, f.serial, 60008,
                               {{60008, INT64_MAX}, {60008, INT64_MAX}}, 1000, small_writer(100), f.error),
              "overflowing rows rejected");
        check(c.bytes() == before && c.find(f.serial)->chain.empty(), "overflow left nothing behind");
        f.cleanup();
    }

    // 2) Injected failure at the temp's fsync: the old index stays authoritative, nothing else changed.
    {
        Fixture f("index-flush");
        const auto dir = f.entry_dir();
        const auto index_bin = dir / "index.bin";
        const std::string old_index = slurp(index_bin);
        check(!f.append("index_flush", EIO), "append fails when the index flush fails");
        check(slurp(index_bin) == old_index, "index.bin still the old bytes");
        int temps = 0;
        for (const auto& e : fs::directory_iterator(dir))
            if (e.path().filename().string().rfind(".index-", 0) == 0) ++temps;
        check(temps == 0, "temp index removed after a failed commit");
        check(reopen_entries(f.root) == 1, "reopen keeps the base entry intact");
        f.cleanup();
    }

    // 3) Injected failure at the rename: same rollback, no temp left, old index intact.
    {
        Fixture f("index-rename");
        const auto dir = f.entry_dir();
        const std::string old_index = slurp(dir / "index.bin");
        check(!f.append("index_rename", EIO), "append fails when the index publish fails");
        check(slurp(dir / "index.bin") == old_index, "old index not replaced");
        for (const auto& e : fs::directory_iterator(dir)) {
            const auto n = e.path().filename().string();
            check(n.rfind(".index-", 0) != 0, "no temp left after a failed rename");
        }
        check(reopen_entries(f.root) == 1, "reopen keeps the base entry intact after a failed rename");
        f.cleanup();
    }

    // 4) Folder flush fails with a real error AFTER the rename: the entry is not usable - the rolled
    // back segments are gone but the published index lists them, so the next open discards the whole
    // entry.  Safe (a cache is regenerable), costly: the published/durable split is the v0.2 fix.
    {
        Fixture f("dir-eio");
        check(!f.append("index_dir_flush", EIO), "append reports failure when the folder flush fails");
        check(reopen_entries(f.root) == 0, "the half-published entry is discarded whole, never mixed");
        f.cleanup();
    }

    // 5) Folder cannot be flushed at all (EINVAL): tolerated like Publisher::publish(); the commit stands.
    {
        Fixture f("dir-einval");
        check(f.append("index_dir_flush", EINVAL), "commit stands on a filesystem that cannot flush folders");
        ConversationDiskCache c;
        check(c.open((f.root / "store").string(), 32u << 20, 60001, f.error, true, 77, 200000),
              "reopen after an unflushable folder");
        const auto* e = c.find(f.serial);
        check(e && e->chain.size() == 2 && e->chain[0].size() == 2, "the extended chain persisted");
        f.cleanup();
    }

    // 6) Reader invariant: a hand-built v2 index whose stages end at different extents is refused;
    // the matching twin is accepted.
    {
        const fs::path root = fs::temp_directory_path() / ("kv-journal-fault-mixed-" + std::to_string(getpid()));
        fs::remove_all(root); fs::create_directories(root / "store" / "persistent");
        fs::permissions(root, fs::perms::owner_all);
        fs::permissions(root / "store", fs::perms::owner_all);
        fs::permissions(root / "store" / "persistent", fs::perms::owner_all);
        const auto build_entry = [&](int64_t last_delta_cells) {
            fs::remove_all(root / "store" / "persistent");
            fs::create_directories(root / "store" / "persistent");
            fs::permissions(root / "store" / "persistent", fs::perms::owner_all);
            const auto dir = root / "store" / "persistent" / "42";
            fs::create_directories(dir); fs::permissions(dir, fs::perms::owner_all);
            write_payload(dir / "stage-0.bin", 200); write_payload(dir / "stage-0-seg1.bin", 100);
            write_payload(dir / "stage-1.bin", 200); write_payload(dir / "stage-1-seg1.bin", 100);
            const auto bytes = craft_index(42, last_delta_cells);
            std::ofstream f(dir / "index.bin", std::ios::binary);
            f.write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()));
            f.close();
            fs::permissions(dir / "index.bin", fs::perms::owner_read | fs::perms::owner_write);
        };
        build_entry(8);
        check(reopen_entries(root) == 0, "mixed-stage extents index refused");
        build_entry(4);
        check(reopen_entries(root) == 1, "matching-stage extents index accepted");
        fs::remove_all(root);
    }

    // 7) Injected failure at the index's own write step: the temp is created but no byte of the new
    // index is written; the old index stays authoritative, the temp is removed, and the chain reopens.
    {
        Fixture f("index-write");
        const auto dir = f.entry_dir();
        const std::string old_index = slurp(dir / "index.bin");
        check(!f.append("index_write", EIO), "append fails when the index write fails");
        check(slurp(dir / "index.bin") == old_index, "index.bin still the old bytes after a failed write");
        int temps = 0;
        for (const auto& e : fs::directory_iterator(dir))
            if (e.path().filename().string().rfind(".index-", 0) == 0) ++temps;
        check(temps == 0, "temp index removed after a failed write");
        check(reopen_entries(f.root) == 1, "reopen keeps the base entry intact after a failed index write");
        f.cleanup();
    }

    std::puts("kv_journal_fault_test passed");
    return 0;
}
