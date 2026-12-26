#!/usr/bin/env bash
# SPDX-License-Identifier: MIT-0
# End-to-end check of the DISTRIBUTED package, not of this working tree:
#   clean clone of the public repo at a ref -> configure -> build -> ctest -> install into a
#   throwaway prefix -> build+run an external consumer (find_package, public headers only).
# Everything (versions included) is teed to a log you can share if anything fails.
# Usage: bash tools/external-check.sh [ref]     # ref: tag (default: latest v*), branch or commit
set -euo pipefail

REF="${1:-}"
REPO="https://github.com/estravagancia/kv-journal.git"
# KV_EXTERNAL_WORK is the BASE directory; the script only ever recreates its own dedicated
# "kv-external-check" subdirectory inside it, never the base itself (no rm -rf on user paths).
WORK_BASE="${KV_EXTERNAL_WORK:-${TMPDIR:-/tmp}}"
case "$WORK_BASE" in
    ""|"/"|"$HOME"|".") echo "KV_EXTERNAL_WORK must be a real base directory (not empty, '/', '.' or HOME): got '$WORK_BASE'" >&2; exit 1 ;;
esac
WORK="$WORK_BASE/kv-external-check"
rm -rf "$WORK"
mkdir -p "$WORK"
LOG="$WORK/external-check.log"

{
    echo "== kv-journal external check =="
    echo "-- toolchain --"
    uname -a
    cmake --version | sed -n 1p
    { c++ --version || g++ --version; } 2>/dev/null | sed -n 1p
    git --version

    echo "-- clone of the PUBLIC repo --"
    git clone "$REPO" "$WORK/src"
    if [ -z "$REF" ]; then
        REF="$(git -C "$WORK/src" describe --tags --abbrev=0)"
        echo "no ref given: using latest tag $REF"
    fi
    git -C "$WORK/src" checkout --quiet --detach "$REF"
    echo "ref requested: $REF"
    echo "SHA tested: $(git -C "$WORK/src" rev-parse HEAD)"

    echo "-- configure, build, ctest --"
    cmake -S "$WORK/src" -B "$WORK/build" -DCMAKE_BUILD_TYPE=Release
    cmake --build "$WORK/build" -j"$(nproc)"
    ctest --test-dir "$WORK/build" --output-on-failure

    echo "-- install into a throwaway prefix --"
    cmake --install "$WORK/build" --prefix "$WORK/prefix"

    echo "-- external consumer: find_package only, public headers only --"
    cp -r "$WORK/src/tools/external-consumer" "$WORK/consumer"
    cmake -S "$WORK/consumer" -B "$WORK/consumer/build" -DCMAKE_PREFIX_PATH="$WORK/prefix"
    cmake --build "$WORK/consumer/build"
    "$WORK/consumer/build/external_check"

    echo "-- artifacts --"
    echo "log:    $LOG"
    echo "clone:  $WORK/src (SHA above)"
    echo "prefix: $WORK/prefix"
    echo "ALL STEPS OK. If you ran this on a machine outside the project, please share $LOG: it is"
    echo "the external validation this repository is still missing."
} 2>&1 | tee "$LOG"
