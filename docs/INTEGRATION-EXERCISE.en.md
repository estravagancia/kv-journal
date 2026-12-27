# Integration exercise: kv-journal in a clean Strata (Dec 26–27, 2026)

Goal: prove the published package is consumable as an **external dependency** from a
clean Strata tree, without touching the library's code and without copying anything
from the original developments. The full plan and the exercise logs live outside the
repository (`~/kv-journal-strata-integration/`); this document is its summary with
the usual auditable pointers.

- Anchor: tag `v0.2.36` of Niko1221/Strata (commit `498e8344`), which has NO KV
  on-disk persistence layer at all: the exercise **adds** one, which is why there is
  no "previous mechanism" to compare against and the two honest baselines are
  recomputation and whole-image via session files.
- Everything written stays out of `origin`: zero changes to engine sources.

## Result by phases (all green)

| Phase | What it demonstrates | Proof |
|---|---|---|
| Environment | clean clone at the anchor SHA | `git rev-parse` probe |
| Install | `v0.1.3` installed under a prefix and found via `find_package` | external consumer `EXTERNAL-OK` first try |
| Adapter | field-by-field `ConversationKv`→`KvLayer` conversion, include rule checked mechanically green | `libkvj_adapter.a`; **0 API couplings** |
| Flow | store → append×2 → close → reopen → discover → read → merge → bytes using engine types | `KVJ-FLOW-OK tokens=16 chain=3+3 stages=2 bytes verified` |
| Recovery | k1's five checks: chains after restart, identity, compatibility, corruption, abrupt termination | 5/5 (`P5-ALL-OK`) |
| Measurement | incremental chain vs whole image per turn | table below |
| Portability | repeat adapter+flow against `v0.2.44` | `ConversationKv` block identical between anchors; adapter unchanged; `KVJ-FLOW-OK` |

## Measurements (clean window; synthetic geometry as in `measurements/2026-12-26-chain-restore.txt`; persistence ≠ inference, no model)

Shape: 2048-token prompt + 7 decode turns of 128 (total 2944), two stages.

| path | write per turn | steady-state disk | restore (median of 7 reps) |
|---|---|---|---|
| journal chain | 39.2 ms base + ~0.8 ms per delta (~2.1 MB) | 65,231,056 B | 35.3 ms (8+8 segments) |
| whole image | 31–40 ms every turn (~50 MB) | 65,107,112 B | 9.8 ms (1+1 segments) |

- Gain: ~24× fewer bytes written per turn and ~40× faster; and `best()` serves any
  intermediate prefix, not only the last saved turn.
- Cost: restoring the chain is ~3.6× slower than reading one whole image (it grows
  with segment count, as the library's own documented cost curve states).
- Steady-state disk matches because the library supersedes covered entries on every
  `store()`; the metric that distinguishes the paths is per-turn write traffic.

## Findings for v0.2

1. **Published name collision**: the installed `strata/core/*` headers share paths and
   names with the engine's but have divergent layouts (the `row_base` field exists
   in the package and not in the anchors). Mixing both copies in one binary compiles
   and links cleanly and silently corrupts. Until the internal namespace is renamed
   (goal B), the rule is a single copy of those headers per translation unit.
2. **Corruption contract**: `best()` may offer a corrupted chain by design
   ("payloads validated on reuse"); the fail-closed gate is in `read_snapshot`.
   An integrator checking only `best()` would see fail-open where there is none.
3. **Delta policy**: appends are rejected once an entry's deltas exceed half of its
   base bytes; Strata's wiring must size deltas with that policy in mind, and
   reservation estimates must cover what is actually serialized.

## Invasiveness

On the clean tree: one own CMake module (`OFF` by default option), one `include()`
line in its `CMakeLists.txt`, and the exercise files (adapter, flow/recovery tests,
measurement tool) outside the tree. Zero changes to engine sources.

## Re-audit

The `kvj_flow_test` binary and the `kvj_recovery_test`/`kvj_measure` tools are
rebuilt from the package's installed prefix (`find_package` or `-Iprefix/include`
linking `libkv_journal.a`); measurements must be repeated in a clean window. The
complete logs (configure, builds, matrices, raw measurements) live in the exercise
space.
