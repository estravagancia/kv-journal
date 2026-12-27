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

## Result by phases (1–8 green; 9 closed green)

| Phase | What it demonstrates | Proof |
|---|---|---|
| Environment | clean clone at the anchor SHA | `git rev-parse` probe |
| Install | `v0.1.3` installed under a prefix and found via `find_package` | external consumer `EXTERNAL-OK` first try |
| Adapter | field-by-field `ConversationKv`→`KvLayer` conversion, include rule checked mechanically green | `libkvj_adapter.a`; **0 API couplings** |
| Flow | store → append×2 → close → reopen → discover → read → merge → bytes using engine types | `KVJ-FLOW-OK tokens=16 chain=3+3 stages=2 bytes verified` |
| Recovery | k1's five checks: chains after restart, identity, compatibility, corruption, abrupt termination | 5/5 (`P5-ALL-OK`) |
| Measurement | incremental chain vs whole image per turn | table below |
| Portability | repeat adapter+flow against `v0.2.44` | `ConversationKv` block identical between anchors; adapter unchanged; `KVJ-FLOW-OK` |
| Wiring+smoke | the wiring module (`STRATA_KVJ_WIRING=ON`, optional) hooks the package into the anchor's real open/save/load path and the HIP binary works across processes | run1 `parked 82 tokens in 73.8 ms`, journal writes 119,350,312 B; run2 in a fresh process `restored 82 tokens from the journal`, prompt `84 = 82 reused + 2 read`; `kvj_wire_test` `WIRE-OK` |
| Live use (closed) | the wired anchor runs as real production; the park→disk→restart→restore cycle happens under normal use, and a 79,388-token entry was restored after a process restart and after an engine crash; the controlled A/B was closed green at 79,818 tokens with the current version (numbers below, §15 of the exercise space) | numbers below (§13 and §15 of the exercise space); the ~150k park hang was attributed to system RAM |

## Measurements (clean window; synthetic geometry as in `measurements/2026-12-26-chain-restore.txt`; persistence ≠ inference, no model)

Shape: 2048-token prompt + 7 decode turns of 128 (total 2944), two stages.
These figures compare paths against each other; real absolute sizes come from the
Live-use table below (a 26–34 KB/token range with int8 KV on that machine).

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

## Live use (phase 9, closed green; the wired anchor running as real production with the real model)

Setup: the anchor binary with `STRATA_KVJ_WIRING=ON` serves on the real machine
(same port and flags as normal production, one arm at a time), with the package's
store in its own directory and a 4096 MiB budget. Normal use by a real assistant
supplies the conversations. This is not a clean window: timings overlap the
inference of that same use; the engine's values are its own, not the isolated
library's.

| Fact (engine log quote) | Value |
|---|---|
| Control prefill, 120,031 real tokens with the model loaded | 39 s |
| Parking a 38,330-token conversation evicted from the cache: `parked 38330 tokens in 1057.8 ms` | `snapshot_bytes=1294237520` (1.29 GB written in 1.06 s; ≈33.8 KB/token with this machine's int8-quantized KV) |
| On disk (package format, complete v1 entry) | `namespaces/<ns>/persistent/1/stage-0.bin` 1,294,232,816 B + `index.bin` 305,248 B |
| New process start, same directory: `restored 38330 tokens from the journal in 0.0 ms` | loaded into the engine's cache `(live) in 39.3–43.0 ms` (585 MB from page cache); repeated across 3 starts |
| First request after the restart: `prompt 59613 tokens = 59588 reused + 25 read` | the conversation continues without repaying the prefix |
| Failure found and closed | parking a ~150k-token conversation did not finish in 94 s and the engine aborted itself; attributed to system RAM (60.3–60.7 GiB resident on a 62 GiB machine), not to the journal path: with `conversation-cache-mib 3072` and a reduced footprint the full cycle works at 79,818 tokens (see §15 of the exercise space) |

Verified in the engine's source: parking happens on eviction (a new request
replacing the conversation, or eviction at a cap), not when stopping the server.

Controlled A/B closed (27-12 evening, clean window with package `332591c` installed
and the binary relinked with the wiring; fixed 292,867-character prompt):
`parked 79818 tokens in 13041.3 ms; bytes=1809908384` (≈22.7 KB/token) → new
process: `restored 79818 tokens from the journal in 0.0 ms` and `(live) in 72.5 ms`
→ next request: `prompt 79839 tokens = 79818 reused + 21 read in 2751 ms`. The two
probes that attribute the ~150k hang: at a 2048 MiB budget the engine refuses the
park (`skip parking: snapshot 2537 MiB exceeds available budget`) and does not crash;
at 4096 MiB the park is written (`parked 120031 tokens in 41147.0 ms;
bytes=2660882016`) but the process reaches ~60.3–60.7 GiB resident on a 62 GiB
machine and the engine's watchdog aborts it. The ceiling is system RAM; the journal
path is not the bottleneck.
The restore at a new process start is what turns the journal into persistence
usable across restarts.

### Day 2: the big entry, restored across processes and after a crash

With the budget raised to 8192 MiB: a real 79,388-token conversation was parked
(`parked 79388 tokens in 3928.7 ms`, 2.04 GB in the package's store) and, after a
process restart, `restored 79388 tokens from the journal in 0.1 ms` plus loading
into the engine's cache in 90 ms (1.21 GB from page cache, ≈13 GB/s); the next
request paid only the new suffix: `prompt 86526 tokens = 79388 reused + 7138 read
in 5131 ms`, ~21 s saved versus repaying the whole prefix. The same mechanism
salvaged a request after an engine self-abort (its watchdog) at 88k: `restored
78793 … (checkpoint) in 75.3 ms`, and the retry paid only 9,687 tokens in 5.8 s.
Two important limits, both checked in the package's source:

- **The engine restores from its own parked RAM first**: with the process alive the
  journal never intervenes (not one line of it in the log) and the cost equals
  recomputing. Its value appears only where RAM is lost: a restart or a crash.
- **Prefix reuse exists, but with ONE boundary per entry** (corrected 27-12 with a
  probe; «all-or-nothing» was not the mechanism): `conversation_prefix`
  (`src/internal/core/conversation_cache.hpp:434`) compares the ids of **every stored
  checkpoint** against the first `n` tokens of the query, and `best()`
  (`src/internal/core/conversation_disk.hpp:125-141`) walks the live state **and** the
  entry's checkpoints, preferring the longest match. So matching IS partial and DOES
  cross different conversations — provided the entry stores a boundary there. It stores
  only one: `session_checkpoints_to_save` (`src/conversation_file.cpp:1247`) keeps the
  deepest (or deepest pinned) checkpoint, and `store()`
  (`src/internal/core/conversation_disk.hpp:233`) emplaces exactly that one, which is
  why cross-session reuse is scarce in practice. Direct probe
  (`/tmp/opencode/kvj-prefix-probe.cpp`, 27-12): a 24-token entry with checkpoints at 8
  and 16 → a query sharing 16 then diverging = `tokens=16` (reuse across different
  conversations, yes); a query sharing 8 = 0 (only boundary 16 survived on disk); sharing
  12 = 0 (no boundary at 12); a query exactly as long as the live prefix = match against
  boundary 16 (the live state requires a strictly longer query). The open work is about
  **stored boundaries**, not the matcher: see `docs/PREFIX-REUSE.md`.

Size per token is not constant: 25.7 KB/token on the 79,388-token entry versus
33.8 on the 38,330-token one (same machine, same quantization). The honest bound
for sizing budgets is a range (26–34 KB/token here), not a single number. The hang
while parking ~150k was attributed by difference: a clean-window bench of the
library alone (`tools/store_big_cost.cpp`, raw in `docs/measurements/2026-12-27-store-large-image.txt`)
shows `store()` flat at ~1.48 GB/s from 1.3 to 5.1 GB (medians of 3 runs, <1.5%
variance): 5.06 GB stores in 3.4 s. The engine's own parks at the same entry sizes
degraded from 1.2 to 0.11 GB/s (1.06→3.9→10.9→21.2 s), matching observed
out-of-memory signatures. Conclusion [inference by difference, the bench had 60 GiB
free where the engine had ~0.1]: the collapse is on the engine/system-memory side,
not the library; the package's budget guard consistently refused rather than looped.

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
4. **Closed (27-12) — empty `Entry.chain` on v1 entries**: `find()` only exposed
   `chain` for journal entries (with appends); an entry written with `store()` alone
   returned an empty `chain` and its per-stage files stayed in `files` (not exposed).
   In real use the dominant write path IS the whole image (the first block an engine
   parks when evicting is a full `store()`): the exercise's wiring hit this on its
   first real-size entry — it had to probe `segment_path(serial, stage, 0)` and read
   one segment per stage. **Resolved in `main`**: the public `read_chain`/
   `merged_chain` API (`src/kv_journal.cpp:418`, `:449`) treats v1 and v2 entries
   uniformly (an empty `chain` ⇒ one stage with its segment,
   `src/kv_journal.cpp:426-428`), covered by `kv_journal_chain_api_test` and by the
   exercise's own `WHOLE-OK v1 entry (empty chain) loads from its stage files`. The
   external reviewer withdrew this finding (27-12).
 4b. **OPEN — too few stored checkpoint boundaries per entry** (a DIFFERENT problem
   from the one above, and not the mechanism I wrote here on the morning of 27-12): the
   matcher DOES do partial prefix matching and DOES cross conversations, but an entry
   keeps **a single** checkpoint (`conversation_file.cpp:1247` +
   `conversation_disk.hpp:233`), so there is only one boundary where reuse can happen.
   And the boundary that matters is dropped: the engine marks its shared prefix (the
   system-prompt root, or `pin=N`), the session-file path prefers it when persisting
   (`conversation_file.cpp:1247-1262`), but the journal path takes the deepest checkpoint
   and ignores the pin (`conversation_disk.hpp:542-546`); probed with a `pinned` root of 16
   plus a periodic 38, disk keeps 38 and a new chat sharing 16 gives `tokens=0`. Probe and
   design in `docs/PREFIX-REUSE.md`: P1-a honor the pin (no format change) and P1-b store
   up to `k` boundaries as lengths (those boundaries' ids are prefixes of `live.ids`, which
   the index already stores: cost `O(#boundaries)`, not `O(#boundaries × length)`).
   **P1 MEASURED IN THE ENGINE (27-12)** with the `latest` arm on `v0.3.0`: two different
   conversations sharing a ~120k-token system prompt — the new one starts at the shared
   boundary (`restored 120024 tokens from the journal`: the prefix length, not the 120067
   of the parked conversation) and its first token drops from 34.6 s to 6.3 s. The
   consumer has to ask for the boundary: in Strata that is `"strata_prefix"` in the
   request, which the serve turns into `pin=N` and the engine into `pinned`
   (`docs/PREFIX-REUSE.md` §4quater); without that key the same experiment gives
   `0 reused`.
5. **Per-entry size ceiling**: the real block scale measured in the Live-use phase
   is a RANGE, not a number: 25.7–33.8 KB/token with that machine's int8-quantized
   KV (38,330 tokens → 1.29 GB; 79,388 tokens → 2.04 GB). Integrators must size
   their budget from that range for THEIR
   quantization and expected context; the library's guard protects the disk, not
   the consumer from a block larger than its own budget. In the live phase the
   anchor engine hung twice trying to park ~150k tokens under a 4096 MiB budget and
   aborted itself via its watchdog; **attribution closed 27-12 evening** with two
   probes: at a 2048 MiB budget the engine refuses the park (`skip parking: snapshot
   2537 MiB exceeds available budget`) without crashing, and at 4096 MiB the park is
   written (`parked 120031 tokens in 41147.0 ms`) but the process reaches
   ~60.3–60.7 GiB resident on a 62 GiB machine and the watchdog aborts it — the
   ceiling is system RAM, not the journal path (which restored 79,818 tokens in
   0.0 ms in a cycle closed green). A maximum-length policy for journaled
   conversations remains the practical mitigation on low-RAM machines. This joins
   finding 3: delta sizing and whole-entry sizing share the same ceiling.

6. **A real agent session confirms the ceiling and adds an engine fault unrelated to the
   journal**: with the `latest` arm (`v0.3.0`) serving an OpenCode session, the
   conversation reached 171,301 tokens and in-process reuse worked (`168211 reused + 17
   read in 466 ms`), but that entry was **never written as `parked`**. On the next request
   (477, then 501 tokens) the engine used no CPU and no disk for 180 s and the serve
   killed it twice with the engine's own signature (`the engine and the server lost step`,
   #481) without ever processing the request: `ab/engine-latest.log` contains no line for
   that prompt. Measured around it: `free -g` showing 0–3 GiB available, `vmstat` swapping
   hard (`si/so` ~10^5 blocks/s), `checkpoint pool: took 7 checkpoints ready … allocated 3
   fresh` and `KV streaming: … OVERFLOW (too few resident cells)` with the conversation
   cache raised to 8192 MiB. [Inference] the trigger is holding two ~170k conversations
   (≈5 GB each per finding 5) plus the model in 62 GiB; the journal is not involved — it
   restored correctly in the 120k runs. On this machine: keep the cap at 3072–4096 MiB and
   keep real sessions under ~120k tokens; 170k is for a machine with more RAM.
   The hypothesis that the resident-cell `OVERFLOW` was the trigger was tested (Dec 27,
   controlled run with `--kv-resident 16384`, clean window 17:37): loading 153,829 tokens
   came in cold (`153829 = 0 reused + 153829 read in 44462 ms`, 45.3 s to the first token)
   and the park never completed: the engine hung in that very phase
   (`request: parking the previous conversation -1` for 136 s, with `memory: 61474 MiB
   resident, 2571 MiB in swap, 337 MiB RAM available; 13111 major page faults` and `GPU work
   paused by the graphics driver: … 38081 ms in this request`). The watchdog stopped the
   engine (`issue #29`) and the request died with `HTTP 503 … the engine stopped
   unexpectedly (killed by signal 6 (SIGABRT, Aborted)): memory: 61334 MiB resident,
   2791 MiB in swap, 409 MiB RAM available`. After the restart, the second load came in
   cold again (`153850 = 0 reused + 153850 read in 44846 ms`). [Inference] raising
   `--kv-resident` makes it worse (it pins more host memory next to the model); the ceiling
   is still the system RAM. The arm was reverted to `8192`.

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

The wiring and live-use phases (8–9) are re-audited from the exercise space: build
the anchor binary with `STRATA_KVJ_WIRING=ON` (local branch
`local/kvjournal-exercise`, commits `afe1304` + `c0516ba`, never pushed to a foreign
remote); start `ab/run-strata-kvj-ab.sh`; check the engine log with
`grep -nE "kv-journal wiring|parked |restored |stall report"`. The phase 9 on-disk
evidence (entries of 1.29/2.04/1.19 GB) is deliberately kept in the exercise
directory. Day-2 source checks: `conversation_prefix` (match semantics) in
`include/strata/core/conversation_cache.hpp` (path at the time; today
`src/internal/core/conversation_cache.hpp`); open-time discards in
`conversation_disk.hpp` and `conversation_disk_index.hpp`.
