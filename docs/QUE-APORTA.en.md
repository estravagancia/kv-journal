# What kv-journal contributes, explained without jargon

> Spanish original: [QUE-APORTA.md](QUE-APORTA.md). This translation follows
> it section by section; if they ever disagree, the Spanish text rules.

## In one sentence

It is a **memory notebook for AI conversations**: it keeps on disk what has
already been computed, so that returning to a conversation can restore it
instead of starting from zero.

## How to read this project, depending on what you are after

Three levels, least technical to most. Each has its section:

1. **If you use (or want to use) an AI on your own machine** and just want to
   know what changes in daily use: the sections below, "What problems it
   solves" and "What it is NOT". The idea that matters there is not this
   code: it is that a local model can **remember across sessions** without
   recomputing everything, and what has to be switched on for that to happen.
   A detail almost nobody knows: what one model computed cannot be reused by
   a different model, and changing model version or settings makes that
   memory unusable **on purpose** (it is left on disk, not deleted).
2. **If you care about the concrete piece** (how state is saved and restored
   without rewriting gigabytes each time): "The idea, with an everyday
   comparison" and "What problems it solves", with the numbers we actually
   measured under "Measured limits" in the README.
3. **If you want to copy the way of working in your own project**: every
   claim in this repo comes with its question, the program that produced it,
   and the number that closes it (`docs/measurements/` and
   `tools/run-bench.sh`). What travels to your machine are the decisions and
   the way of measuring; not the values: those are from a single box.

## The idea, with an everyday comparison

Keeping track of a long conversation is like filling in a notebook.

- The easy way would be to **photocopy the whole notebook** every time a
  sentence is added. It works, but wastes a lot of time and paper.
- What this project does is keep **one full photo at the start** and then
  **paste in change-pages** with only what is new. When the notebook is
  requested, the photo and the pages are joined in order.
- So that it does not grow out of control, there are rules: at most 31
  change-pages over the photo (32 parts in total) and, if the changes take
  up more than half of the photo, a new photo is made and the old is
  dropped. That bounds the cost of reassembling.

## What problems it solves

1. **Not repeating work.** If the engine already thought a conversation, its
   "internal memory" (what is technically called the KV cache) is saved to
   disk and reused after a restart.
2. **Growing little by little.** Instead of rewriting everything every turn,
   only what is new is appended, with a clear limit. In this library's test,
   reassembling 32 pieces cost 1.606 ms against 1.278 ms for reading one
   whole image: the overhead is about 0.33 milliseconds (~11 microseconds per
   extra page), and that is why there is a cap.
3. **Not breaking other people's things.** If two different versions of the
   program share the same folder, each ignores the other's notes **without
   deleting them**. They used to be deleted; now they are kept for when the
   version that wrote them comes back.
4. **Surviving an unexpected shutdown.** If the program dies while saving, on
   the next start what was left half-way is checked: if the copy is complete
   it is finished and published; if not, it is discarded and reported,
   without damaging what was already safely saved. And rather than mixing
   half-new with half-old, it prefers to drop the whole entry and recompute
   it later: never a half-memory. These behaviors are not just a promise:
   tests force a failure at each critical moment of saving (writing the
   index, publishing it, syncing the folder).
5. **Knowing when not to trust.** Every piece carries integrity and identity
   checks (same model, same configuration, same data). If anything does not
   match, it is not used.

## What it is NOT (so as not to over-promise)

- **It is not an AI engine or a graphics-card accelerator.** It is a
  disk-storage library; the part that moves data inside the GPU is not here.
- **It does not compete head-to-head with LMCache, vLLM or SGLang.** Those
  are complete systems with years of development, integrated into engines
  and with real speed measurements. This project is a small, focused piece,
  designed for one specific engine (Strata), and it has not been measured
  against them.
- **It has not been shown to speed up the engine in real use in this
  standalone version.** The only measured number is the time to reassemble
  the files in this library, on one specific machine. There is no response
  speed measurement with a model and a GPU.
- **It is not a standard format between engines.** It is tied to how Strata
  organizes its memory.

## Who it is for, and who it is not for

- For developers who want to understand or reimplement a disk-persisted KV
  journal mechanism with recovery and integrity guarantees, and who value a
  design with hard limits and fault tests.
- For anyone who already uses or maintains a C++ engine and wants a small
  disk cache without dragging a whole Python system along.
- For anyone who wants to study or reuse the idea of "a photo plus
  change-pages with a cap and compaction", even without using Strata.
- **And who it is not for:** anyone looking for a drop-in production
  dependency with reproducible performance numbers on their own hardware.
  This repository does not offer them and says so: the only published
  measurement is for this library on one machine (README "Measured limits",
  method in `docs/BENCHMARK.md`), and independent external validation remains
  an open item (`docs/EXTERNAL-TEST.md`).

## Which part is our work

Journal KV (the photo-plus-change-pages idea, its implementation and its
tests) is the original work of the author of these notes, per `CREDITOS.md`.
The base disk-cache layer it starts from is from kinoyu-ai's fork (CacheKV),
built on Strata, whose engine is by Niko1221 and collaborators (MIT
license). The standalone public API, the new tests, the tools and this
documentation are from this project. Auditable detail in
`docs/PROVENANCE.md` and `NOTICE.md`.
