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

"""Link-time reachability of the functions in libgromacs.

A global function of libgromacs counts as reachable in one build configuration
when it survives linker garbage collection in at least one executable. The
summary reports a function only when it is unreachable in every configuration
that compiles it, so a function used by one backend or precision is kept.

Each build directory must be configured with static libraries, one section per
function, garbage collection at link time and no inlining, for example::

    cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release \
        -DBUILD_SHARED_LIBS=OFF -DGMX_BUILD_UNITTESTS=ON \
        -DCMAKE_C_FLAGS="-ffunction-sections -fdata-sections" \
        -DCMAKE_CXX_FLAGS="-ffunction-sections -fdata-sections" \
        -DCMAKE_C_FLAGS_RELEASE="-O0 -DNDEBUG" \
        -DCMAKE_CXX_FLAGS_RELEASE="-O0 -DNDEBUG" \
        -DCMAKE_EXE_LINKER_FLAGS="-Wl,--gc-sections"
    cmake --build build --target all tests

Without -O0 a function that is only called inside its own source file is
inlined there and its unused out-of-line copy is reported. CUDA builds need
the same for the host code of CUDA sources (CMAKE_CUDA_FLAGS_RELEASE).

usage:
    reachability.py scan <build-dir> <result.json>
    reachability.py summary <result.json>...
    reachability.py selftest

scan needs ninja and nm. The results are candidates, not proof: see
docs/dev-manual/bromax-reachability.md for what the builds cannot see.
"""

import collections
import json
from pathlib import Path
import re
import subprocess
import sys


def run(*args):
    return subprocess.run(
        [str(a) for a in args], capture_output=True, text=True, check=True
    ).stdout.splitlines()


def scan(build):
    """Returns {source: {bytes, dead, test_only, used}} for the libgromacs objects."""
    build = Path(build)
    by_any, by_gmx = set(), set()
    for exe in sorted((build / "bin").iterdir()):
        if exe.is_file():
            fields = map(str.split, run("nm", "--defined-only", exe))
            symbols = {f[2] for f in fields if len(f) == 3}
            by_any |= symbols
            # The name carries the build suffix: gmx, gmx_d, gmx_mpi, ...
            if exe.name == "gmx" or exe.name.startswith("gmx_"):
                by_gmx = symbols
    archive = next((build / "lib").glob("libgromacs*.a")).relative_to(build)
    query = run("ninja", "-C", build, "-t", "query", archive)
    inputs = query[next(i for i, line in enumerate(query) if "input:" in line) :]
    result = {}
    for obj in (line.strip() for line in inputs if line.strip().endswith(".o")):
        fields = map(str.split, run("nm", "--defined-only", "-S", build / obj))
        sizes = {f[3]: int(f[1], 16) for f in fields if len(f) == 4 and f[2] == "T"}
        source = re.sub(r"CMakeFiles/[^/]+\.dir/", "", obj)[:-2]
        source = source.replace("src/gromacs/__/external/", "src/external/")
        result[source] = {
            "bytes": sum(sizes.values()),
            "dead": {f: s for f, s in sizes.items() if f not in by_any},
            "test_only": sorted(f for f in sizes if f in by_any and f not in by_gmx),
            "used": sorted(f for f in sizes if f in by_gmx),
        }
    return result


def intersect(configs):
    """Combines scan results of several configurations.

    Returns (functions, whole, partial): the functions unreachable in every
    configuration that defines them as {source: {function: bytes}}, the sources
    without a reachable global function in every configuration that builds
    them, and the sources where that holds only in some configurations.
    """
    functions, whole, partial = {}, [], {}
    for source in sorted(set().union(*configs.values())):
        built = {name: c[source] for name, c in configs.items() if source in c}
        # A name can be missing from a configuration, for example because the
        # precision is part of its signature; then only the others decide.
        alive = set().union(*(r["test_only"] + r["used"] for r in built.values()))
        dead = set().union(*(r["dead"] for r in built.values())) - alive
        if dead:
            functions[source] = {
                f: max(r["dead"].get(f, 0) for r in built.values())
                for f in sorted(dead)
            }
        idle = [
            name
            for name, r in built.items()
            if r["dead"] and not r["test_only"] and not r["used"]
        ]
        if len(idle) == len(built):
            whole.append(source)
        elif idle:
            partial[source] = idle
    return functions, whole, partial


def module(source):
    parts = source.split("/")
    return "/".join(parts[:3] if parts[1] in ("gromacs", "external") else parts[:2])


def summary(paths):
    configs = {Path(p).stem: json.load(open(p)) for p in paths}
    functions, whole, partial = intersect(configs)
    size, count = collections.Counter(), collections.Counter()
    for source, dead in functions.items():
        size[module(source)] += sum(dead.values())
        count[module(source)] += len(dead)
    print(f"configurations: {', '.join(configs)}")
    print(
        f"unreachable in every configuration that builds them: {sum(count.values())}"
        f" functions in {len(functions)} sources, {sum(size.values())} bytes"
    )
    for name, nbytes in size.most_common():
        print(f"{nbytes:9d} B {count[name]:5d} functions  {name}")
    print(f"sources without a reachable global function: {len(whole)}")
    for source in whole:
        print(f"  {source}")
    print(f"sources unreachable only in some configurations: {len(partial)}")
    for source, names in partial.items():
        print(f"  {source}  [{', '.join(names)}]")
    json.dump({"functions": functions, "whole": whole, "partial": partial}, sys.stdout)


def selftest():
    def result(dead, test_only=(), used=()):
        return {
            "bytes": 0,
            "dead": dead,
            "test_only": list(test_only),
            "used": list(used),
        }

    configs = {
        "single": {
            "a.cpp": result({"f": 4, "g": 8, "pf": 1}, used=["u"]),
            "b.cpp": result({"h": 2}),
            "c.cpp": result({"k": 2}),
        },
        "double": {
            # g is used in double precision, and pf has another name there
            "a.cpp": result({"f": 6, "pd": 1}, used=["g", "u"]),
            "b.cpp": result({"h": 2}),
            "c.cpp": result({}, used=["k"]),
        },
        "gpu": {"b.cpp": result({"h": 3}), "d.cpp": result({"m": 1}, test_only=["n"])},
    }
    functions, whole, partial = intersect(configs)
    assert functions == {
        "a.cpp": {"f": 6, "pd": 1, "pf": 1},
        "b.cpp": {"h": 3},
        "d.cpp": {"m": 1},
    }, functions
    assert whole == ["b.cpp"], whole
    assert partial == {"c.cpp": ["single"]}, partial
    assert module("src/gromacs/mdlib/sim_util.cpp") == "src/gromacs/mdlib"
    print("ok")


if __name__ == "__main__":
    if sys.argv[1:2] == ["scan"] and len(sys.argv) == 4:
        scanned = scan(sys.argv[2])
        json.dump(scanned, open(sys.argv[3], "w"), indent=1, sort_keys=True)
        dead_count = sum(len(r["dead"]) for r in scanned.values())
        print(f"{len(scanned)} objects, {dead_count} unreachable global functions")
    elif sys.argv[1:2] == ["summary"] and len(sys.argv) > 2:
        summary(sys.argv[2:])
    elif sys.argv[1:] == ["selftest"]:
        selftest()
    else:
        sys.exit(__doc__)
