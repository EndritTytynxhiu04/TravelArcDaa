#!/usr/bin/env bash
# Solve every competition instance.
# Usage: ./run_all.sh [SECONDS=60] [PARALLEL=6] [SEED=1] [OUTDIR=results] [THREADS=1]
#   PARALLEL = instances at once, THREADS = independent searches per instance (keep PARALLEL*THREADS <= cores)
# Writes OUTDIR/<name>.tour and OUTDIR/<name>.log; summarise with: python compare.py OUTDIR
set -euo pipefail
cd "$(dirname "$0")"
SECONDS_PER=${1:-60}; PAR=${2:-6}; SEED=${3:-1}; OUT=${4:-results}; THREADS=${5:-1}
mkdir -p "$OUT"
ls data/instances/instances_release_*/*.txt | \
  xargs -P "$PAR" -I{} sh -c 'n=$(basename {} .txt); ./solver.exe {} --time '"$SECONDS_PER"' --seed '"$SEED"' --threads '"$THREADS"' --out '"$OUT"'/$n.tour > '"$OUT"'/$n.log 2>&1; echo "$n $(cat '"$OUT"'/$n.log | tail -1)"'
