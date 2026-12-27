# kv-journal

**A memory notebook for local AI conversations.** A language model "thinks" a
conversation into an internal state (the KV cache). This library saves that
state to disk so that coming back to a conversation resumes it instead of
recomputing it from scratch.

- Instead of rewriting the whole state every turn, it keeps one full image and
  appends small change-pages (a journal), with hard caps so reloading stays
  cheap: measured on this library, restoring a full 32-part chain costs
  +0.33 ms over reading one whole image (one machine, seeded data — see
  "Measured limits").
- Safe by default: integrity and identity checks (a saved state is only
  reused for the same model and configuration), nothing written by another
  build is ever deleted, and an interrupted save is completed, or discarded
  whole rather than half-applied, on the next start — those failure boundaries
  are exercised by fault-injection tests (`src/kv_journal_fault_test.cpp`,
  `src/conversation_journal_test.cpp`).
- What it is *not*: not an AI engine, not a GPU accelerator, and not a
  competitor to LMCache/vLLM/SGLang — honest comparison in
  `docs/COMPARISON.md`. Nor a drop-in production dependency with performance
  reproducible on your hardware: the only measured numbers are for this
  library on one machine (see "Measured limits"), and independent external
  validation is still an open item (`docs/EXTERNAL-TEST.md`). For whom it
  *is*: understand or reimplement a recoverable, integrity-checked KV journal
  with hard limits and fault tests — full positioning in `docs/QUE-APORTA.en.md`.

Plain-language explanation of what it contributes: in
[English](docs/QUE-APORTA.en.md) or [Spanish](docs/QUE-APORTA.md).

## What this repository is

Standalone seed of the KV conversation journal extracted from the
`local/kvjournal-0236` branch of Strata (F0; local-only branch, not
accessible from the internet). It contains the session-file
codec, journal/disk cache headers and their CPU-only tests.

## Status

Published: [github.com/estravagancia/kv-journal](https://github.com/estravagancia/kv-journal)
(public tags `v0.*`, current series `v0.3.x`; newest: see the repo's tags page). Development stays local-first: commits and pushes happen only
with the maintainer's explicit decision.

- F0 from the branch: target `kv_journal` without the engine or `generate.cpp`.
- Public header `include/kv_journal/kv_journal.hpp` with kv-journal-owned types:
  `Snapshot`, `KvLayer`, `Checkpoint`, `ImageKey`, `Identity`, `Status`.
- First public operations: `write_snapshot`, `read_snapshot` (full validation)
  and `merge_segments` (base + delta chain).
- `DiskCache`: persistent disk cache with whole `store`, journal `append`
  (delta segments), lookup (`best`, `find`), reclaim (`touch`, `erase`,
  `clear`, `guard`/`unguard`) and compaction by a later whole write.
- `kv_journal_consumer_test`: Strata-style consumer flow using only the public
  API (two-stage persistent cache, delta appends until the compaction guard,
  restore by merging the on-disk chain, restart, whole-write compaction).
- `kv_journal_chain_test`: seeded-data chain test — 31 deltas + base = the
  32-segment cap, refusal beyond it, full restore by merging every file, and
  page-overlap semantics (later segment wins). No timings claimed on a shared
  machine.
- `DiskCache::Options::name_space`: isolates a cache under
  `<root>/namespaces/<name>` (own lock, index and entries), so arms/consumers
  sharing a parent directory do not discard each other's cache.
- F2: namespaced caches, caller-supplied identity (`Identity` + `compatibility`)
  and "not use is not delete" — an entry from another build is skipped and left
  intact on disk for the build that wrote it (`kv_journal_keep_test`).
- `tools/chain_cost.cpp` (`kv_journal_chain_cost`) measures chain restore:
  seeded 4 MiB base, read+merge of 1..32 segment files. Raw output in
  `docs/measurements/2026-12-26-chain-restore.txt` (32-file chain 1.61 ms vs
  1.28 ms for one whole snapshot of the same final state; ~11 us per extra
  segment vs the whole image; public API materializes buffers, so indicative only).
- F4: an interrupted asynchronous transfer leaves a durable manifest and stage
  files; the next persistent open validates them and commits a complete transfer
  (journal delta or whole snapshot), while an incomplete one is discarded with a
  log line (`kv_journal_recovery_test`). Byte-level resumption of a stage cut
  mid-write is not possible without the in-RAM bytes and is not claimed.
- The journal already runs integrated in the local-only `Strata-upstream` clone
  on this machine (branch `local/kvjournal-0236`, not published); this
  repository is the standalone extraction and does not need a Strata adapter.
- The tests run on CPU without a GPU or model.

## Measured limits

Only one number is measured so far, and it is for this library on one machine
(Ryzen 7 9800X3D, local disk), not for the Strata engine:

- Chain restore (seeded 4 MiB base, 4 tokens per segment, 7 reps, median):
  1 file 1.128 ms; 2 files 1.092 ms; 9 files 1.203 ms; 17 files 1.347 ms;
  32 files 1.606 ms; one whole 128-token image 1.278 ms. The 32-file chain
  costs +0.33 ms (~11 us per extra segment vs the whole image). The guard (32 segments including
  the base, or half the base bytes) bounds this overhead.
- Caveat: the public API materializes K/V buffers in `std::vector`; the engine
  restore path is file-backed. No end-to-end TTFT/throughput benchmark with a
  model or GPU has been run, so no claim is made about where this wins or loses
  against engine-integrated caches.
- Reproduce with `tools/run-bench.sh` (needs a clean window, no engine
  resident); method and raw data in `docs/BENCHMARK.md` and
  `docs/measurements/`. Comparison scope and non-goals: `docs/COMPARISON.md`.

## Build, test and install

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j$(nproc)
ctest --test-dir build --output-on-failure
cmake --install build --prefix /path/to/prefix
```

An installed consumer uses `find_package(kv_journal REQUIRED)` and links
`kv_journal::kv_journal`.

To verify the distributed package end-to-end on your own machine (clean clone → build →
ctest → install → external consumer, with a shareable log): `bash tools/external-check.sh`
— see `docs/EXTERNAL-TEST.md`.

## Platform

The persistent disk cache requires **Linux**: on other platforms
`ConversationDiskCache::open()` fails with an explicit error, and the index
read/write and recovery are compiled out (`#if defined(__linux__)` in
`include/strata/core/conversation_disk_index.hpp`), so nothing persists.
(Non-Linux builds are not exercised here — the CI of this project is Linux.)
Session files are little-endian IEEE-754: `conversation_file.cpp` places
`static_assert`s on `std::endian::native` and `std::numeric_limits` so a
portable writer never silently mis-reads them. Publishing durability uses
`fsync` + `rename` + directory `fsync`; a filesystem that cannot flush a
folder (e.g. `fsync` returns `EINVAL`) is tolerated and reported
(`dir_flush_unsupported`) rather than treated as data loss.

## Docs

- `docs/ARCHITECTURE.md` — layers, licensing, journal/disk flow.
- `docs/API.md` — public types and operations.
- `docs/STATUS.md` — phases, tests, measurements, pending work.
- `docs/BENCHMARK.md` — reproducible chain-restore benchmark.
- `docs/COMPARISON.md` — honest comparison with LMCache/vLLM/SGLang.
- `docs/PROVENANCE.md` — auditable provenance: what is ours and what is not.
- `docs/QUE-APORTA.md` — what it contributes, in plain Spanish for non-technical readers.
- `docs/QUE-APORTA.en.md` — English translation of the same explanation (the Spanish original rules).
- `docs/CHANGELOG.md` — dated development log.
- `docs/EXTERNAL-TEST.md` — how to verify the published package on your own machine (one command).
- `docs/measurements/2026-12-26-chain-restore.txt` — raw chain-restore numbers.

## Quick example

```cpp
#include "kv_journal/kv_journal.hpp"

kv_journal::Snapshot snapshot;
snapshot.live.ids = {1, 2, 3, 4};
kv_journal::Identity identity{1, 1};
std::string error;
if (!kv_journal::write_snapshot("snapshot.bin", snapshot, identity, error)) {
    // error has the reason
}
```

A compilable example is in `examples/roundtrip.cpp`.

## Layout

- `include/strata/...`: headers copied from the F0 target.
- `src/conversation_file.cpp`: session-file codec.
- `src/*_test.cpp`: CPU tests.

## Credits, license and provenance

- **Strata** (engine, server, utilities): [github.com/Niko1221/Strata](https://github.com/Niko1221/Strata),
  MIT, © Niko1221 and the Strata contributors (`LICENSES/Strata-MIT.txt`).
- **CacheKV base disk cache**: [kinoyu-ai/Strata-CacheKV-kinoyu](https://github.com/kinoyu-ai/Strata-CacheKV-kinoyu),
  MIT (inherits Strata's); our work on top is the port with a local change and
  the journal layer.
- **Journal KV** (design, code and gates): original work of the author of the
  Strata notes (`estravagancia`), no external provenance, per `CREDITOS.md` of
  [strata-notas-rx9070xt](https://github.com/estravagancia/strata-notas-rx9070xt).
  Detailed audit of what is ours and what is not: `docs/PROVENANCE.md`; plain
  explanation of what it contributes: `docs/QUE-APORTA.md`
  ([English](docs/QUE-APORTA.en.md)).
- Extraction branch: `local/kvjournal-0236` at `a3f930bf8` (local-only
  `Strata-upstream` clone on this machine, not published).
  Extracted files remain under Strata's MIT; new material in this repo is
  released under **MIT-0** (`LICENSE-MIT-0`). The root `LICENSE` summarizes
  both licenses and every source file carries an `SPDX-License-Identifier`
  header stating which one applies. See `NOTICE.md` for full credits and
  local modifications. No third-party code from other projects was added;
  LMCache/vLLM/SGLang are cited as references only (`docs/COMPARISON.md`).
