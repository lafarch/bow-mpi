#!/usr/bin/env bash
# Compila (si hace falta) y corre el programa con q procesos.
# Uso: scripts/run.sh <q> [urls=data/urls.txt] [salida=results/bow.csv] [repeticiones=3] [reparto=lpt|cyclic]
set -euo pipefail
cd "$(dirname "$0")/.."

q=${1:?"Uso: scripts/run.sh <q> [urls] [salida] [repeticiones] [reparto]"}
urls=${2:-data/urls.txt}
salida=${3:-results/bow.csv}
reps=${4:-3}
reparto=${5:-lpt}

make -s
mkdir -p "$(dirname "$salida")"
mpirun --oversubscribe -np "$q" ./bow "$urls" "$salida" "$reps" "$reparto"
