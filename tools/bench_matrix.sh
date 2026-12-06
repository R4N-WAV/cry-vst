#!/usr/bin/env bash
# Cry v1.6.0 callback matrix: cry_bench on synthetic fixtures, 48 kHz / 512 and 64, max quality.
# usage: tools/bench_matrix.sh BENCH_BIN [runs] > out.tsv     (median over runs of each statistic)
B=$1; RUNS=${2:-3}; cd "$(dirname "$0")/.."
printf "case\tblock\tp50\tp95\tp99\tp99.9\tmax\tover\tpeaks/frame\n"
for c in "violin_scoop sweep follow" "violin_scoop sweep hold" "violin_scoop first follow" "bass808_up hold3 hold" "flute_up scoop follow" "violin_scoop zero hold"; do
  set -- $c
  for blk in 512 64; do
    for r in $(seq $RUNS); do
      "$B" --in fixtures/$1/source.wav --seconds 10 --block $blk --scenario $2 --formant $3 2>&1 \
        | awk '/p50=/{for(i=1;i<=NF;i++){split($i,a,"=");v[a[1]]=a[2]}; printf "%s\t%s\t%s\t%s\t%s\t%s\t", v["p50"],v["p95"],v["p99"],v["p99.9"],v["max"],v["over-deadline"]} /peaks\/frame/{for(i=1;i<=NF;i++){split($i,a,"=");if(a[1]=="peaks/frame")print a[2]}}'
    done | python3 -c "
import sys,statistics as s
rows=[l.split('\t') for l in sys.stdin.read().strip().split('\n')]
cols=list(zip(*rows)); print('\t'.join(str(round(s.median(map(float,c)),1)) for c in cols))" | sed "s/^/$1:$2:$3\t$blk\t/"
  done
done
