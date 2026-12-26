# Credits, provenance and licenses

Attribution source: `CREDITOS.md` of the Strata notes repository
([github.com/estravagancia/strata-notas-rx9070xt](https://github.com/estravagancia/strata-notas-rx9070xt)),
which records who made which piece.

## Strata

- **Strata** (engine, server, utilities): [github.com/Niko1221/Strata](https://github.com/Niko1221/Strata),
  MIT License, © Niko1221 and the Strata contributors. The license text is
  reproduced in `LICENSES/Strata-MIT.txt`.

## CacheKV (kinoyu-ai)

- The base disk-cache layer (the persistent `ConversationDiskCache` of 299 lines
  and its `STKVIX` index, plus the associated disk tests) comes from
  **kinoyu-ai**'s fork
  [github.com/kinoyu-ai/Strata-CacheKV-kinoyu](https://github.com/kinoyu-ai/Strata-CacheKV-kinoyu),
  as recorded in `CREDITOS.md`. That fork inherits Strata's MIT License.
- The asynchronous disk transfer was ported from that fork with a local change
  ("wait instead of skip"); the port and the journal work below are ours.

## Journal KV

- The **Journal KV** feature (design, code and gates) is original work of the
  author of the Strata notes (`estravagancia`), with no external provenance,
  according to `CREDITOS.md`. In the notes tree it is carried as patches on top
  of Strata; its files remain under Strata's MIT license there.
- The files under `include/strata/` and `src/conversation_file.cpp` were
  extracted from the local-only `Strata-upstream` clone on this machine,
  branch `local/kvjournal-0236` (commit `a3f930bf8`, not published), which
  includes both the Strata base and the Journal KV
  work. They are covered by Strata's MIT License (`LICENSES/Strata-MIT.txt`).

## This repository

- New material original to this project — `include/kv_journal/`,
  `src/kv_journal*.cpp`, `examples/`, `tools/`, `cmake/`, new tests and docs —
  is released under MIT-0; see `LICENSE-MIT-0`.
- Local modifications to the extracted files (within files that remain under
  Strata's MIT notice):
  - `include/strata/core/conversation_disk.hpp`: `recover()` skips entries from
    another build compatibility and leaves them on disk instead of deleting them;
    `recover_staging()` validates and commits a pending asynchronous transfer
    after a crash (F4), and `recover()` ignores `async-pending`.
  - `include/strata/core/conversation_disk_async.hpp`: writes a durable
    `async-pending/manifest.bin` before staging the stage files (F4).

## External projects mentioned, not included

- No code from LMCache, vLLM, SGLang or other external projects is included in
  this repository. They are cited by URL in `docs/COMPARISON.md` as references
  for comparison only.

This notice records provenance and attribution; it is not legal advice.
