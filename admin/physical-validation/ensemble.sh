#!/usr/bin/env bash
#
# This file is part of the GROMACS molecular simulation package.
#
# Copyright 2026- The GROMACS Authors
# and the project initiators Erik Lindahl, Berk Hess and David van der Spoel.
# Consult the AUTHORS/COPYING files and https://www.gromacs.org for details.
#
# GROMACS is free software; you can redistribute it and/or
# modify it under the terms of the GNU Lesser General Public License
# as published by the Free Software Foundation; either version 2.1
# of the License, or (at your option) any later version.
#
# GROMACS is distributed in the hope that it will be useful,
# but WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
# Lesser General Public License for more details.
#
# You should have received a copy of the GNU Lesser General Public
# License along with GROMACS; if not, see
# https://www.gnu.org/licenses, or write to the Free Software Foundation,
# Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA.
#
# If you want to redistribute modifications to GROMACS, please
# consider that scientific software is very special. Version
# control is crucial - bugs must be traceable. We will be happy to
# consider code for inclusion in the official distribution, but
# derived work must not be called official GROMACS. Details are found
# in the README & COPYING files - if they are missing, get the
# official version at https://www.gromacs.org.
#
# To help us fund GROMACS development, we humbly ask that you cite
# the research papers on the package. Check out https://www.gromacs.org.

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
