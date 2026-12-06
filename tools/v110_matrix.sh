#!/bin/bash
# v1.0.0 vs v1.1.0 vs the exact oracle (v1.1.0 engine, per-region path), identical inputs and commands.
# Baseline binary: v1.0.0 engine (commit 86d4217) + this harness; bit-identical to the frozen v1.0.0 renders.
cd "$(dirname "$0")/.."
# needs work/v110/cry_bench (this tree) and work/baseline/cry_bench_v100src (v1.0.0 engine, commit 86d4217, with this harness)
B=work/baseline; V=work/v110; O=work/v110/m; mkdir -p $O
printf "fixture,gesture,formant,v100_p50,v100_p99,v100_p999,v100_max,v100_over,v110_p50,v110_p99,v110_p999,v110_max,v110_over,v110_firstbend,v110_vs_exact_rms,v110_vs_exact_peak,v100_vs_exact_rms,v100_vs_exact_peak\n"
for fx in violin_up3 flute_up bass808_up stereo_guard; do for sc in first hold3 sweep scoop toggle; do for fm in follow hold; do
  tag=${fx}_${sc}_${fm}
  ./$B/cry_bench_v100src --in fixtures/$fx/source.wav --seconds 8 --scenario $sc --formant $fm --out $O/${tag}_v100.wav > $O/${tag}_v100.txt
  ./$V/cry_bench --in fixtures/$fx/source.wav --seconds 8 --scenario $sc --formant $fm --out $O/${tag}_v110.wav > $O/${tag}_v110.txt
  CRY_CHEB=0 ./$V/cry_bench --in fixtures/$fx/source.wav --seconds 8 --scenario $sc --formant $fm --out $O/${tag}_exact.wav > $O/${tag}_exact.txt
  p() { sed -n 2p $1 | sed -E 's/.*p50=([0-9.]+) p95=[0-9.]+ p99=([0-9.]+) p99.9=([0-9.]+) max=([0-9.]+)  first-bend=([0-9.-]+)  over-deadline=([0-9]+).*/\1,\2,\3,\4,\6,\5/'; }
  n() { python3 -I tools/null_compare.py $1 $2 --skip 0.2 | sed -E 's/null ch0: rms ([-0-9.]+) dB, peak ([-0-9.]+) dB.*/\1,\2/'; }
  a=$(p $O/${tag}_v100.txt | cut -d, -f1-5); b=$(p $O/${tag}_v110.txt)
  echo "$fx,$sc,$fm,$a,$b,$(n $O/${tag}_exact.wav $O/${tag}_v110.wav),$(n $O/${tag}_exact.wav $O/${tag}_v100.wav)"
done; done; done
