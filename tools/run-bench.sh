#!/usr/bin/env bash
# SPDX-License-Identifier: MIT-0
# Reproducible chain-restore benchmark for kv-journal.
# Run on a clean window (no model engine resident); the script refuses otherwise.
# Usage: tools/run-bench.sh [build-dir] [output-file]
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD="${1:-$ROOT/build}"
OUT="${2:-$ROOT/docs/measurements/$(date +%F)-chain-restore.txt}"

if pgrep -af 'strata serve|generate|llama-server|vllm|sglang' | grep -v pgrep >/dev/null; then
  echo "ERROR: an engine process is running; this benchmark needs a clean window (see ventana-limpia)." >&2
  pgrep -af 'strata serve|generate|llama-server|vllm|sglang' | grep -v pgrep >&2
  exit 2
fi

cmake -S "$ROOT" -B "$BUILD" -DCMAKE_BUILD_TYPE=Release >/dev/null
cmake --build "$BUILD" -j"$(nproc)" --target kv_journal_chain_cost >/dev/null

{
  echo "# $(date +%F) - chain restore cost (kv-journal standalone, CPU)"
  echo
  echo "Command: cmake --build $BUILD -j\$(nproc) --target kv_journal_chain_cost && $BUILD/kv_journal_chain_cost"
  echo "Host: $(uname -srm); $(lscpu | sed -n 's/^Model name:[[:space:]]*//p' | head -1)"
  echo "Compiler: $(${CXX:-c++} --version | head -1)"
  echo "State: no engine process matched 'strata serve|generate|llama-server|vllm|sglang' at start"
  echo "Memory (available, GiB): $(awk '/MemAvailable/{printf "%.1f", $2/1048576}' /proc/meminfo)"
  echo "Data: seeded snapshots, geometry 3, one KV layer, 8192 B per cell, base live.ple 4 MiB."
  echo "Method: per row, median/min/max over 7 warm runs of (read_snapshot on each segment file + merge_segments)."
  echo "Caveat: public API materializes K/V buffers into vectors; the engine restore path is file-backed."
  echo "Numbers are indicative for this library only."
  echo
  "$BUILD/kv_journal_chain_cost"
} | tee "$OUT"
echo "saved: $OUT"
