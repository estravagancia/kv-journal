// Boundary-selection policy of the disk layer (`docs/PREFIX-REUSE.md` §3, P1-a).  The
// engine marks its shared prefix (`pinned`), and the session-file path prefers that mark
// when choosing the one checkpoint to keep; the disk path used to take the deepest by size
// and dropped the shared prefix at the RAM/disk boundary.  This shows both halves at the
// internal level: which checkpoint an entry keeps, and what a different conversation that
// shares the marked root then gets from `best()`.
//
// Before the fix (v0.2.0): `persistado: 1 checkpoint(s)  len=38 pinned=0`, and the new
// chat returns `tokens=0`.  After this change: `len=16 pinned=0` (the mark itself is not
// persisted - the boundary it chose is) and the new chat returns `tokens=16`.  (The
// "after reopen" line stays 0 here because this probe writes placeholder stage files,
// which the reopen pass quarantines; the checkpoint-selection question is answered in the
// same session.)
//
// Build and run:  cmake --build <build> --target kv_journal_pin_policy_probe
//                 ./<build>/kv_journal_pin_policy_probe
#include "internal/core/conversation_disk.hpp"

#include <fstream>
#include <sys/wait.h>
#include <cstdlib>
using namespace kv_journal::core;
namespace fs = std::filesystem;

static ConversationCheckpoint ck(size_t n, bool pinned) {
    ConversationCheckpoint c;
    for (size_t i = 0; i < n; ++i) c.ids.push_back((int32_t)(i + 1));
    c.used = n;
    c.pinned = pinned;
    return c;
}

int main() {
    const auto root = fs::temp_directory_path() / ("kvj-pin-probe-" + std::to_string(getpid()));
    fs::remove_all(root);
    fs::create_directory(root);
    fs::permissions(root, fs::perms::owner_all);
    std::string error;
    auto writer = [](const std::string& file, size_t, size_t& bytes, std::string&) {
        std::ofstream f(file); f << std::string(64, 'x'); bytes = 64; return bool(f);
    };

    std::vector<int32_t> ids(40, 1);
    for (int i = 0; i < 40; ++i) ids[i] = i + 1;
    // Cadena como la deja el motor con --prompt-cache: root del system prompt (16, PINNED)
    // y un checkpoint periodico mas profundo (38, no pinned).
    std::vector<ConversationCheckpoint> checks{ck(16, true), ck(38, false)};

    {
        ConversationDiskCache cache;
        if (!cache.open(root.string(), 1 << 20, 40, error, true, 0, 1048576)) { std::printf("open: %s\n", error.c_str()); return 1; }
        if (!cache.store(ids, {}, checks, true, 1, 64, writer, error)) { std::printf("store: %s\n", error.c_str()); return 1; }
        std::vector<int32_t> longer = ids;
        longer.push_back(41);
        const auto e = cache.find(cache.best(longer, {}, true).serial);
        std::printf("persistado: %zu checkpoint(s)", e ? e->checkpoints.size() : 0);
        if (e) for (const auto& c : e->checkpoints) std::printf("  len=%zu pinned=%d", c.ids.size(), (int)c.pinned);
        std::printf("\n");
        // Misma sesion, sin reapertura (para que la validacion de payloads no enmascare la
        // respuesta): una conversacion DISTINTA que comparte el root de 16 tokens.
        std::vector<int32_t> q;
        for (int i = 0; i < 16; ++i) q.push_back(i + 1);
        for (int i = 0; i < 9; ++i) q.push_back(500 + i);
        const auto m = cache.best(q, {}, true);
        std::printf("chat nuevo, comparte el root (16) -> best(): serial=%llu tokens=%lld live=%d\n",
                    (unsigned long long)m.serial, (long long)m.tokens, (int)m.live);
    }
    {   // reabierto: misma pregunta, por si la validacion de payloads cambia algo
        ConversationDiskCache cache;
        if (!cache.open(root.string(), 1 << 20, 40, error, true, 0, 1048576)) { std::printf("reopen: %s\n", error.c_str()); return 1; }
        std::vector<int32_t> q;
        for (int i = 0; i < 16; ++i) q.push_back(i + 1);           // el mismo system prompt
        for (int i = 0; i < 9; ++i) q.push_back(500 + i);          // y una pregunta nueva
        const auto m = cache.best(q, {}, true);
        std::printf("tras reapertura, mismo chat nuevo          -> best(): serial=%llu tokens=%lld live=%d\n",
                    (unsigned long long)m.serial, (long long)m.tokens, (int)m.live);
    }
    fs::remove_all(root);
    return 0;
}
