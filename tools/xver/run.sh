#!/usr/bin/env bash
# Cross-version matrix (objective B / B2): write with one library version, read with the
# other, and compare the hash of every file left on disk. Identical totals across the four
# directions mean the on-disk format did not change. Recorded 27-12 in docs/OBJETIVO-B.md
# §6 (total=cf75faddb2292c28 with v0.1.3 and with the renamed branch).
#
# Usage:
#   KVJ_OLD_TREE=<checkout of v0.1.3> bash tools/xver/run.sh [work-dir]
#
# To get the old tree without touching your working copy:
#   git worktree add ../kvj-v013 v0.1.3
set -u

: "${KVJ_OLD_TREE:?set KVJ_OLD_TREE to a checkout of the older version (e.g. a v0.1.3 worktree)}"
REPO="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
WORK="${1:-/tmp/opencode/kvj-xver}"
SRC="$REPO/tools/xver"
FAILS=0

command -v g++ >/dev/null || { echo "g++ required"; exit 2; }
[ -f "$KVJ_OLD_TREE/src/kv_journal.cpp" ] || { echo "KVJ_OLD_TREE has no src/kv_journal.cpp: $KVJ_OLD_TREE"; exit 2; }
case "$WORK" in ""|"/"|"$HOME") echo "work dir must be a real subdirectory, got '$WORK'"; exit 2;; esac

mkdir -p "$WORK"
build() { # build <out> <which: new|old> <program>
    local out="$1" which="$2" program="$3" inc srcs
    if [ "$which" = new ]; then inc="-I$REPO/include -I$REPO/src"; srcs="$REPO/src/kv_journal.cpp $REPO/src/conversation_file.cpp"
    else inc="-I$KVJ_OLD_TREE/include -I$KVJ_OLD_TREE/src"; srcs="$KVJ_OLD_TREE/src/kv_journal.cpp $KVJ_OLD_TREE/src/conversation_file.cpp"; fi
    g++ -std=c++20 $inc -o "$out" "$SRC/$program.cpp" $srcs -lpthread
}

for which in new old; do
    build "$WORK/w_$which" "$which" writer || { echo "FAIL building writer/$which"; exit 1; }
    build "$WORK/r_$which" "$which" reader || { echo "FAIL building reader/$which"; exit 1; }
done

echo "-- write with each version (same fixture) --"
totals=()
for which in old new; do
    out=$("$WORK/w_$which" "$WORK/root_${which}" "$which" 2>&1) || { echo "FAIL writing with $which"; echo "$out"; exit 1; }
    echo "$out" | grep '^XVER-WROTE'
    totals+=("$(echo "$out" | sed -n 's/.*total=\([0-9a-f]*\).*/\1/p')")
done
if [ "${totals[0]}" != "${totals[1]}" ]; then
    echo "FORMAT CHANGED: totals differ (${totals[*]})"; FAILS=$((FAILS+1))
else
    echo "SAME ON-DISK BYTES in both writers: total=${totals[0]}"
fi

echo "-- read every root with every version --"
for wroot in old new; do
    for rver in old new; do
        if "$WORK/r_$rver" "$WORK/root_$wroot" "write=$wroot read=$rver" | grep -E '^XVER-READ'; then
            :
        else
            echo "FAIL read=$rver of root written by $wroot"; FAILS=$((FAILS+1))
        fi
    done
done

if [ "$FAILS" -eq 0 ]; then
    echo "XVER-MATRIX-OK log in $WORK"
    echo "Independent reader over real entries: python3 \"$REPO/tools/strsess_header_check.py\" <stage-0.bin>"
else
    echo "XVER-MATRIX-FAIL ($FAILS)"
fi
exit "$FAILS"
