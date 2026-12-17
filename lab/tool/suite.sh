#!/usr/bin/env bash
# Run from the repository root. A complete run replaces the Lab 03–06 CSVs.
set -euo pipefail
case "${1:-check}" in
  build)
    bash lab/tool/kernel.sh build
    python3 lab/tool/build_pool.py A B C D Dbits Dvector Cinspect Dinspect \
      Amemory Bmemory Cmemory Dmemory
    python3 lab/tool/smoke_suite.py
    ;;
  check)
    python3 lab/tool/check_exp1.py
    python3 lab/tool/tables.py
    python3 lab/tool/check_suite.py
    ;;
  run)
    bash lab/tool/history.sh
    bash "$0" build
    python3 lab/tool/matrix.py
    python3 lab/tool/measure.py full forced boundary trace
    python3 lab/tool/measure.py grain
    python3 lab/tool/diagnose.py paths memory
    python3 lab/tool/analyze.py initial refine
    python3 lab/tool/profiles.py kernels pools
    bash "$0" check
    python3 lab/tool/charts.py
    ;;
  *) echo 'Usage: bash lab/tool/suite.sh [build|check|run]' >&2; exit 2 ;;
esac
