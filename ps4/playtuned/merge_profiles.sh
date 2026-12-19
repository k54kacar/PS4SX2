#!/usr/bin/env bash
# (AI-assisted) Merge the record build's counts (/data/PS4SX2/playtuned/*.profraw, copied from the
# console) into ps4/playtuned/ps4sx2.profdata.xz for the PlayTuned use build (README.md).
#   merge_profiles.sh <folder with .profraw files> [output .profdata.xz]
# PROFDATA picks llvm-profdata (default llvm-profdata-21; it must read the raw format of the clang
# that built the record build, and write an indexed file clang 21 can read).
# WEIGHTS (optional) gives a weight per file name pattern, e.g. WEIGHTS="gow2=2 popww=1": a file whose
# name contains "gow2" counts twice.
set -euo pipefail
IN=${1:?usage: merge_profiles.sh <folder with .profraw files> [out.profdata.xz]}
here="$(cd "$(dirname "$0")" && pwd)"
OUT=${2:-$here/ps4sx2.profdata.xz}
PROFDATA=${PROFDATA:-llvm-profdata-21}
mapfile -t files < <(find "$IN" -maxdepth 2 -name '*.profraw' -size +0 | sort)
[ ${#files[@]} -gt 0 ] || { echo "no .profraw files in $IN"; exit 1; }
args=()
for f in "${files[@]}"; do
  w=1
  for pair in ${WEIGHTS:-}; do
    [[ $(basename "$f") == *"${pair%%=*}"* ]] && w=${pair#*=}
  done
  printf '%-48s %8d KB  weight %s  ' "$(basename "$f")" $(( $(stat -c %s "$f") / 1024 )) "$w"
  "$PROFDATA" show "$f" 2>&1 | grep -E "^(Total functions|Maximum function count)" | tr '\n' ' '; echo
  args+=("--weighted-input=$w,$f")
done
tmp=$(mktemp -d)
"$PROFDATA" merge --failure-mode=warn -o "$tmp/ps4sx2.profdata" "${args[@]}"
"$PROFDATA" show "$tmp/ps4sx2.profdata" | grep -E "^(Total functions|Maximum function count|Total count)" || true
xz -9e -c "$tmp/ps4sx2.profdata" > "$OUT"
echo "== merged ${#files[@]} files into $OUT ($(( $(stat -c %s "$OUT") / 1024 )) KB packed)"
rm -rf "$tmp"
