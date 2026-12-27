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

"""Check that an AVX2_256 build really tested both SIMD nonbonded layouts.

Run after CTest. Reads which kernel tests were completed, then checks with short
runs which layout mdrun selects by default, on request, with the opt-in start-up
timing and with that timing under -reprod.
"""

import argparse
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import xml.etree.ElementTree as ElementTree

ROOT = Path(__file__).resolve().parents[2]
LAYOUTS = ("4xM", "2xMM")
TUNED = "GMX_NBNXM_SIMD_AUTOTUNE"
# Name, environment variable, mdrun option, layouts accepted, text in the log
RUNS = [
    ("default", None, [], LAYOUTS, ""),
    ("forced 4xM", "GMX_NBNXM_SIMD_4XN", [], ("4xM",), ""),
    ("forced 2xMM", "GMX_NBNXM_SIMD_2XNN", [], ("2xMM",), ""),
    ("timed", TUNED, [], LAYOUTS, "Timed the SIMD nonbonded kernel layouts"),
    ("timed, -reprod", TUNED, ["-reprod"], None, "off in reproducible runs"),
]


def kernel_tests(xml):
    """Return the number of completed and skipped kernel tests per layout"""
    counts = {layout: {"completed": 0, "skipped": 0} for layout in LAYOUTS}
    for case in ElementTree.fromstring(xml).iter("testcase"):
        if case.get("classname") != "Combinations/NbnxmKernelTest":
            continue
        for layout in LAYOUTS:
            if f"SIMD{layout}".lower() in case.get("name").lower().replace("_", ""):
                counts[layout][case.get("result")] += 1
    for layout, count in counts.items():
        if count["completed"] == 0:
            raise ValueError(f"No {layout} kernel test was executed")
    return counts


def selected_layout(log):
    match = re.search(r"^Using SIMD(\w+) \d+x\d+ nonbonded short-range", log, re.M)
    if not match:
        raise ValueError("The run did not use a SIMD nonbonded kernel")
    return match[1]


def check_runs(logs):
    """Return the layout of each run; logs maps the names in RUNS to log text"""
    layouts = {}
    for name, _, _, accepted, message in RUNS:
        layouts[name] = selected_layout(logs[name])
        # Reproducible runs have to keep the default
        if layouts[name] not in (accepted or (layouts["default"],)):
            raise ValueError(f"Run '{name}' used {layouts[name]}")
        if message not in logs[name]:
            raise ValueError(f"Run '{name}' does not report: {message}")
    return layouts


def run_all(gmx, folder):
    system = ROOT / "tests/physicalvalidation/systems/ens_water_md_settle_pme_vr/input"
    mdp = (system / "system.mdp").read_text()
    mdp = re.sub(r"^\s*nsteps\s*=.*$", "nsteps = 20", mdp, flags=re.M)
    (folder / "run.mdp").write_text(mdp)
    clean = {k: v for k, v in os.environ.items() if not k.startswith(("GMX", "OMP_"))}

    def gromacs(*args, **variables):
        subprocess.run(
            [str(gmx), *map(str, args)], cwd=folder, check=True, env=clean | variables
        )

    inputs = ["-c", system / "system.gro", "-p", system / "system.top"]
    gromacs("grompp", "-f", "run.mdp", *inputs, "-o", "run.tpr")
    logs = {}
    for index, (name, variable, options, _, _) in enumerate(RUNS):
        layout = ["-ntmpi", "1", "-ntomp", "2", "-deffnm", f"run{index}"]
        variables = {variable: "1"} if variable else {}
        gromacs("mdrun", "-s", "run.tpr", *layout, *options, **variables)
        logs[name] = (folder / f"run{index}.log").read_text()
    return logs


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n", 1)[0])
    parser.add_argument("--build", type=Path, required=True)
    build = parser.parse_args().build.resolve()
    gmx = build / "bin/gmx"
    version = subprocess.check_output([str(gmx), "--version"], text=True)
    fields = dict(re.findall(r"^([^:\n]+):[ \t]*(.*)$", version, re.M))
    if fields["SIMD instructions"] != "AVX2_256":
        raise ValueError(f"Not an AVX2_256 build: {fields['SIMD instructions']}")
    counts = kernel_tests((build / "Testing/Temporary/NbnxmTests.xml").read_text())
    with tempfile.TemporaryDirectory() as folder:
        layouts = check_runs(run_all(gmx, Path(folder)))
    model = re.search(
        r"^model name\s*:\s*(.*)$", Path("/proc/cpuinfo").read_text(), re.M
    )
    lines = [
        "# AVX2_256 nonbonded kernel coverage",
        "",
        f"- CPU: {model[1]}",
        f"- Compiler: {fields['C++ compiler']}, precision: {fields['Precision']}",
    ]
    for layout, count in counts.items():
        lines.append(
            f"- {layout} kernel tests: {count['completed']} executed, "
            f"{count['skipped']} skipped"
        )
    lines += [f"- mdrun, {name}: {layout}" for name, layout in layouts.items()]
    print("\n".join(lines))
    if "GITHUB_STEP_SUMMARY" in os.environ:
        with open(os.environ["GITHUB_STEP_SUMMARY"], "a") as summary:
            summary.write("\n".join(lines) + "\n")


if __name__ == "__main__":
    sys.exit(main())
