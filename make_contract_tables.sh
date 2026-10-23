#!/bin/bash
# All tables of one contract cut (contract_bound.hpp), generated with wall_table.cpp into DIR.
#   ./make_contract_tables.sh RM RN CUT DIR
#   RM x RN: the board; CUT: rK = K rows in tier 0 (the cut across the rows), cK = K columns
#   (across the columns, non-square boards). Then: forward_solve ... -T DIR
#   WALLPAINT=1 ./make_contract_tables.sh ...  makes painted tables (files *-painted.bin), for a
#   forward_solve built with -DWALLPAINT=1.
# Each table is its own build: wall_table.cpp -DRM=table rows -DRN=strip width -DCCOL=k -DCTIER=t.
set -eo pipefail
[ $# -eq 4 ] || { echo "usage: $0 RM RN rK|cK DIR"; exit 2; }
M=$1; N=$2; CUT=$3; DIR=$4
K=${CUT:1}
case ${CUT:0:1} in
  r) D=$M; W=$N ;;
  c) D=$N; W=$M ;;
  *) echo "CUT: rK or cK"; exit 2 ;;
esac
[ "$K" -ge 1 ] && [ "$K" -lt "$D" ] || { echo "K: 1 .. $((D - 1))"; exit 2; }
SRC=$(cd "$(dirname "$0")" && pwd)
PAINT=${WALLPAINT:-0}
SUF=""; [ "$PAINT" = 1 ] && SUF="-painted"
mkdir -p "$DIR"
for ((k = 0; k < (W + 1) / 2; k++)); do
  for t in 0 2; do
    if [ $t -eq 0 ]; then R=$((K + 2)); else R=$((D - K + 2)); fi
    F="$DIR/contract-${R}x${W}-c${k}-tier${t}${SUF}.bin"
    if [ -f "$F" ]; then echo "have $F"; continue; fi
    BIN="$DIR/.wall_table_${R}x${W}_c${k}_t${t}${SUF}"
    g++ -std=c++20 -O3 -march=native -fopenmp -DWALLPAINT=$PAINT -DRM=$R -DRN=$W -DCCOL=$k -DCTIER=$t "$SRC/wall_table.cpp" -o "$BIN"
    "$BIN" -d "$F.tmp" | grep --line-buffered -E "WallTable|memory|sweep [0-9]+:|done|dumped|differ"
    mv "$F.tmp" "$F"
    rm -f "$BIN"
  done
done