#!/usr/bin/env bash
# One seeded replicate of the canonical NVT/NPT ensemble and kinetic-energy
# checks. Usage: ensemble.sh <ld-seed> <gmx executable> <new output directory>
# Thresholds, durations and inputs are the inherited ones; only the seed of
# the stochastic thermostat is fixed, so that a replicate can be repeated.
set -euo pipefail

seed=$1
gmx=$(realpath "$2")
wd=$3
root=$(cd "$(dirname "$0")/../.." && pwd)
suite="$root/tests/physicalvalidation/gmx_physicalvalidation.py"

mkdir "$wd"
wd=$(realpath "$wd")
python "$root/tests/corpus/check.py" --tag ensemble --physical-validation > "$wd/systems.json"
python "$suite" "$wd/systems.json" --prepare --gmx "$gmx" --wd "$wd"
for mdp in "$wd"/*/*/system.mdp; do
    if grep -qiE '^[[:space:]]*ld[-_]seed' "$mdp"; then
        echo "ld-seed is already set in $mdp" >&2
        exit 1
    fi
    printf 'ld-seed = %s\n' "$seed" >> "$mdp"
done
# -e stops at a failed mdrun. A failed grompp leaves no energy file, which the
# analysis below reports as a failure.
bash -e "$wd/run_simulations.sh" > "$wd/simulations.log" 2>&1
# Verbosity 1 records every estimate, its uncertainty and the reference value.
# The analysis writes scratch files to the current directory.
cd "$wd"
python "$suite" "$wd/systems.json" --analyze --verbosity 1 --gmx "$gmx" --wd "$wd"
