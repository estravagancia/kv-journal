// SPDX-License-Identifier: MIT-0
// F4 resumable recovery: an asynchronous transfer interrupted by process death leaves a
// durable manifest + stage files; the next persistent open validates and commits a complete
// transfer, and discards an incomplete one without touching previous entries.
#include "kv_journal/internal/core/conversation_disk.hpp"
#include "kv_journal/internal/core/conversation_disk_async.hpp"
#include "kv_journal/internal/core/conversation_file.hpp"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <vector>

using namespace kv_journal::core;
namespace fs = std::filesystem;

static void check(bool ok, const char* message) {
    if (!ok) {
        std::fprintf(stderr, "FAIL %s\n", message);
        std::exit(1);
    }
}

static SavedConversation make_snapshot(int64_t tokens, int64_t from, uint8_t tag, bool base) {
    SavedConversation s;
    s.geometry.fill(3);
    s.layer_lo = 0;
    s.layer_hi = 2;
    s.live.ids.resize(static_cast<size_t>(tokens));
    for (int64_t i = 0; i < tokens; ++i) s.live.ids[static_cast<size_t>(i)] = static_cast<int32_t>(i + 1);
    s.live.gdn = {1, 2, 3, 4};
    s.cvec = true;
    if (base) s.live.ple.assign(1u << 19, 0x5A);
    const int64_t cells = base ? tokens : tokens - from;
    ConversationKv k;
    k.format = 4;
    k.cells = cells;
    k.heads = 1;
    k.head_dim = 4;
    k.page_size = 4;
    k.pooled_rows = cells / 4;
    k.idx_dim = 4;
    k.row_base = base ? 0 : from;
    k.k.resize(static_cast<size_t>(cells) * 8192, tag);
    k.pooled.resize(static_cast<size_t>(cells) * 4, tag);
    s.kv.push_back(std::move(k));
    return s;
}

static bool wait_for(const fs::path& dir, const std::vector<std::string>& names) {
    for (int i = 0; i < 500; ++i) {
        bool all = true;
        for (const auto& name : names)
            if (!fs::exists(dir / name)) all = false;
        if (all) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return false;
}

int main() {
    const auto root = fs::temp_directory_path() / ("kv-journal-recovery-test-" + std::to_string(getpid()));
    fs::remove_all(root);
    fs::create_directory(root);
    fs::permissions(root, fs::perms::owner_all);

    const uint64_t budget = 32u << 20;
    const uint64_t compatibility = 77;
    const uint64_t max_tokens = 128;
    const SessionFileIdentity identity{55, 66};
    std::string error;
    uint64_t base_serial = 0;
    {
        ConversationDiskCache cache;
        check(cache.open(root.string(), budget, 4, error, true, compatibility, max_tokens), "open base cache");
        check(cache.store(std::vector<int32_t>{1, 2, 3, 4}, {}, {}, true, 1, 4u << 20,
                          [&](const std::string& path, size_t, size_t& bytes, std::string& why) {
                              return session_file_write(path, make_snapshot(4, 0, 7, true), identity, bytes, why);
                          },
                          error, true),
              "store base");
        base_serial = cache.best(std::vector<int32_t>{1, 2, 3, 4, 5}, {}, true).serial;
        check(base_serial == 1, "base serial");
    }
    const auto staging = root / "persistent" / "async-pending";

    // 1) Journal delta staged completely, process dies before poll() commits it.
    {
        const pid_t pid = fork();
        check(pid >= 0, "fork journal");
        if (pid == 0) {
            ConversationDiskCache cache;
            std::string err;
            if (!cache.open(root.string(), budget, 4, err, true, compatibility, max_tokens)) _exit(2);
            ConversationDiskAsync async(cache);
            SessionWriteOptions wo;
            if (!async.submit_journal(make_snapshot(8, 4, 9, false), identity, base_serial, 4, {{4, 4}},
                                      65536, wo, true, err))
                _exit(3);
            if (!wait_for(staging, {"manifest.bin", "0.bin"})) _exit(4);
            _exit(0);
        }
        int status = 0;
        check(waitpid(pid, &status, 0) == pid && WIFEXITED(status) && WEXITSTATUS(status) == 0,
              "child staged journal delta");
    }
    check(fs::exists(staging / "manifest.bin") && fs::exists(staging / "0.bin"),
          "complete staged transfer left on disk");

    {
        ConversationDiskCache cache;
        check(cache.open(root.string(), budget, 4, error, true, compatibility, max_tokens),
              "reopen recovers journal delta");
        check(cache.size() == 1, "still one entry");
        const auto* entry = cache.find(base_serial);
        check(entry && entry->chain.size() == 1 && entry->chain[0].size() == 2,
              "journal chain extended by recovery");
        check(entry->live.ids.size() == 8, "journal ids extended");
        check(!fs::exists(staging), "staging removed after commit");

        SavedConversation base, delta, merged;
        size_t bytes = 0;
        check(session_file_read(entry->files[0], identity, base, bytes, error), "read base");
        const auto delta_path = ConversationDiskCache::segment_path(*entry, 0, 1);
        check(session_file_read(delta_path.string(), identity, delta, bytes, error), "read recovered delta");
        check(conversation_journal_merge(merged, {std::move(base), std::move(delta)}, error), "merge recovered chain");
        check(merged.kv[0].cells == 8 && merged.kv[0].k.size() == 8 * 8192, "merged extent after recovery");
        uint8_t b0 = 0, b4 = 0;
        check(merged.kv[0].k.read(&b0, 0, 1) && merged.kv[0].k.read(&b4, 4 * 8192, 1), "merged reads");
        check(b0 == 7 && b4 == 9, "merged rows come from base and recovered delta");
    }

    // 2) Whole two-stage transfer staged completely, process dies before poll().
    {
        const pid_t pid = fork();
        check(pid >= 0, "fork whole");
        if (pid == 0) {
            ConversationDiskCache cache;
            std::string err;
            if (!cache.open(root.string(), budget, 4, err, true, compatibility, max_tokens)) _exit(2);
            ConversationDiskAsync async(cache);
            SavedConversation full = make_snapshot(12, 0, 11, false);
            SavedConversation stage = make_snapshot(12, 0, 12, false);
            stage.layer_lo = 4;
            stage.layer_hi = 8;
            full.stage_images.push_back(std::move(stage));
            SessionWriteOptions wo;
            if (!async.submit(full, identity, 4u << 20, wo, true, err)) _exit(3);
            if (!wait_for(staging, {"manifest.bin", "0.bin", "1.bin"})) _exit(4);
            _exit(0);
        }
        int status = 0;
        check(waitpid(pid, &status, 0) == pid && WIFEXITED(status) && WEXITSTATUS(status) == 0,
              "child staged whole snapshot");
    }
    {
        ConversationDiskCache cache;
        check(cache.open(root.string(), budget, 4, error, true, compatibility, max_tokens),
              "reopen recovers whole snapshot");
        check(cache.size() == 1, "whole recovery supersedes journal entry");
        const auto match = cache.best(std::vector<int32_t>{1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13}, {}, true);
        check(match.serial != 0 && match.tokens == 12, "recovered whole entry discoverable");
        const auto* entry = cache.find(match.serial);
        check(entry && entry->chain.empty() && entry->files.size() == 2 && entry->live.ids.size() == 12,
              "recovered whole entry shape");
        SavedConversation part;
        size_t bytes = 0;
        check(session_file_read(entry->files[1], identity, part, bytes, error), "read recovered second stage");
        check(!fs::exists(staging), "staging removed after whole commit");
    }

    // 3) Incomplete transfer (stage 1 not published): discarded without touching existing entries.
    {
        const pid_t pid = fork();
        check(pid >= 0, "fork incomplete");
        if (pid == 0) {
            ConversationDiskCache cache;
            std::string err;
            if (!cache.open(root.string(), budget, 4, err, true, compatibility, max_tokens)) _exit(2);
            ConversationDiskAsync async(cache);
            SavedConversation full = make_snapshot(16, 0, 21, false);
            SavedConversation stage = make_snapshot(16, 0, 22, false);
            stage.layer_lo = 4;
            stage.layer_hi = 8;
            full.stage_images.push_back(std::move(stage));
            SessionWriteOptions wo;
            int phases = 0;
            wo.phase = [&](const char*, uint64_t) {
                // stage 0: flush, publish; stage 1: flush -> die before publishing stage 1.
                if (++phases == 3) _exit(0);
            };
            if (!async.submit(full, identity, 4u << 20, wo, true, err)) _exit(3);
            for (;;) std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
        int status = 0;
        check(waitpid(pid, &status, 0) == pid && WIFEXITED(status) && WEXITSTATUS(status) == 0,
              "child died mid-transfer");
    }
    check(fs::exists(staging) && fs::exists(staging / "manifest.bin") && fs::exists(staging / "0.bin") &&
              !fs::exists(staging / "1.bin"),
          "incomplete transfer left on disk");
    {
        ConversationDiskCache cache;
        check(cache.open(root.string(), budget, 4, error, true, compatibility, max_tokens),
              "reopen discards incomplete transfer");
        check(cache.size() == 1, "no partial entry committed");
        const auto match = cache.best(std::vector<int32_t>{1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13}, {}, true);
        check(match.serial != 0 && match.tokens == 12, "previous entry intact");
        check(!fs::exists(staging), "incomplete staging removed");
    }

    fs::remove_all(root);
    std::puts("kv_journal_recovery_test passed");
    return 0;
}
