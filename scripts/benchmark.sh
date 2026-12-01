#!/usr/bin/env bash
# Experimento: speed-up para varios q y los dos repartos. Guarda results/benchmark.txt.
# Uso: scripts/benchmark.sh [repeticiones=3] [urls=data/urls.txt] ["q1 q2 ..."="2 4 8"]
set -euo pipefail
cd "$(dirname "$0")/.."

reps=${1:-3}
urls=${2:-data/urls.txt}
qs=${3:-"2 4 8"}

make -s
mkdir -p results
{
  echo "# $(date '+%Y-%m-%d %H:%M')  urls=$urls  repeticiones=$reps"
  for reparto in lpt cyclic; do
    for q in $qs; do
      mpirun --oversubscribe -np "$q" ./bow "$urls" results/bow.csv "$reps" "$reparto" \
        | grep -E 'Libros|Serial|Paralelo|Speed-up|Resultados'
      echo
    done
  done
} | tee results/benchmark.txt
