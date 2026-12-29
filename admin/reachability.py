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
    reachability.py baseline <commit> <result.json>...
    reachability.py compare <result.json>...
    reachability.py selftest

baseline prints the content of admin/reachability-baseline.json.

compare prints the unreachable functions that are not in the baseline, with a
class for each. The name of a result file is the name of its configuration. One
configuration is enough: it is compared with the same one in the baseline.

scan needs ninja and nm, compare needs c++filt. The results are candidates, not
proof: see docs/dev-manual/bromax-reachability.md for what the builds cannot see.
"""

import collections
import json
from pathlib import Path
import re
import subprocess
import sys
import tempfile


def run(*args):
    return subprocess.run(
        [str(a) for a in args], capture_output=True, text=True, check=True
    ).stdout.splitlines()


def objects(build, library):
    """Yields (source, {global function: bytes}) for the objects of a library"""
    query = run("ninja", "-C", build, "-t", "query", library.relative_to(build))
    inputs = query[next(i for i, line in enumerate(query) if "input:" in line) :]
    found = [line.strip() for line in inputs if line.strip().endswith(".o")]
    if not found:
        sys.exit(f"no objects found for {library}")
    for obj in found:
        fields = map(str.split, run("nm", "--defined-only", "-S", build / obj))
        source = re.sub(r"CMakeFiles/[^/]+\.dir/", "", obj)[:-2]
        yield source.replace("src/gromacs/__/external/", "src/external/"), {
            f[3]: int(f[1], 16) for f in fields if len(f) == 4 and f[2] == "T"
        }


def scan(build):
    """Returns {source: {bytes, dead, test_only, used}} for the libgromacs objects."""
    build = Path(build)
    archives = sorted((build / "lib").glob("libgromacs*.a"))
    if not archives:
        return scan_clients(build)
    by_any, by_gmx = set(), set()
    for exe in sorted((build / "bin").iterdir()):
        if exe.is_file():
            fields = map(str.split, run("nm", "--defined-only", exe))
            symbols = {f[2] for f in fields if len(f) == 3}
            by_any |= symbols
            # The name carries the build suffix: gmx, gmx_d, gmx_mpi, ...
            if exe.name == "gmx" or exe.name.startswith("gmx_"):
                by_gmx = symbols
    return {
        source: {
            "bytes": sum(sizes.values()),
            "dead": {f: s for f, s in sizes.items() if f not in by_any},
            "test_only": sorted(f for f in sizes if f in by_any and f not in by_gmx),
            "used": sorted(f for f in sizes if f in by_gmx),
        }
        for source, sizes in objects(build, archives[0])
    }


def scan_clients(build):
    """Returns the same for a shared build, with only what other libraries need.

    A shared libgromacs keeps all functions, so nothing is reported as dead. It
    is linked again with only the imported functions exported, so that garbage
    collection keeps these and everything they call.
    """
    build = build.resolve()
    imported = set()
    for library in (build / "lib").glob("*.so"):
        if not library.name.startswith("libgromacs"):
            fields = map(str.split, run("nm", "-D", "--undefined-only", library))
            imported |= {f[-1].split("@")[0] for f in fields if f}
    # Ninja knows the versioned file, not the links to it
    library = next((build / "lib").glob("libgromacs*.so")).resolve()
    target = str(library.relative_to(build))
    link = run("ninja", "-C", build, "-t", "commands", "-s", target)[-1]
    if link.count(f" -o {target} ") != 1:
        sys.exit(f"cannot read the link command of {target}")
    with tempfile.TemporaryDirectory() as folder:
        exports, output = Path(folder, "exports"), Path(folder, "library.so")
        exports.write_text(f"{{global: {'; '.join(sorted(imported))}; local: *;}};")
        options = f"-Wl,--gc-sections -Wl,--version-script={exports} -o {output}"
        link = link.replace(f"-o {target}", options)
        subprocess.run(link, shell=True, cwd=build, check=True)
        fields = map(str.split, run("nm", "--defined-only", output))
        kept = {f[2] for f in fields if len(f) == 3}
    return {
        source: {
            "bytes": 0,
            "dead": {},
            "test_only": [],
            "used": sorted(f for f in sizes if f in kept),
        }
        for source, sizes in objects(build, library)
    }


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


def states(configs):
    """Returns {source: {function: state per configuration}} for what is dead somewhere.

    The state is d for unreachable, u for reachable and - for not defined.
    """
    result = {}
    for source in sorted(set().union(*configs.values())):
        rows = [c.get(source, {}) for c in configs.values()]
        for name in sorted(set().union(*(r.get("dead", ()) for r in rows))):
            result.setdefault(source, {})[name] = "".join(
                (
                    "d"
                    if name in r.get("dead", ())
                    else (
                        "u"
                        if name in r.get("used", ()) or name in r.get("test_only", ())
                        else "-"
                    )
                )
                for r in rows
            )
    return result


def candidates(functions, columns):
    """The (source, function) pairs that are dead and never used in these columns"""
    return {
        (source, name)
        for source, names in functions.items()
        for name, state in names.items()
        if {state[i] for i in columns} - {"-"} == {"d"}
    }


def base_name(demangled):
    """The unqualified name of a function, or None for one that has no name to search"""
    if "operator" in demangled:
        return None
    # Remove template arguments and parameters, innermost first
    previous = None
    while previous != demangled:
        previous = demangled
        demangled = re.sub(r"<[^<>]*>|\([^()]*\)|\[[^][]*\]", "", demangled)
    parts = re.sub(r"\s*const$", "", demangled).split()[-1].split("::")
    if parts[-1].startswith("~") or parts[-1] in parts[:-1]:
        return None
    return parts[-1]


OPTIONAL = re.compile(r"h5md|qmmm|colvars|nnpot|nvshmem|plumed|mimic|_stub|_impl\.cpp")


def classify(source, name, files):
    """Sorts a candidate by what has to be checked before it can be removed.

    files is {path: set of words} for the maintained sources.
    """
    if source.startswith("src/external/"):
        return "vendored"
    if source.endswith(("scanner.cpp", "parser.cpp")):
        return "generated"
    if name is None:
        return "special member or operator"
    users = {f for f, words in files.items() if name in words and f != source}
    if any(not f.startswith("src/") for f in users):
        return "public API"
    if OPTIONAL.search(source):
        return "optional feature"
    if any(not f.endswith(".h") for f in users):
        return "named in other sources"
    return "no caller found"


def compare(baseline, configs, root):
    unknown = set(configs) - set(baseline["configs"])
    if unknown:
        sys.exit(f"not in the baseline: {', '.join(sorted(unknown))}")
    before = candidates(
        baseline["functions"], [baseline["configs"].index(c) for c in configs]
    )
    now = candidates(states(configs), range(len(configs)))
    new = sorted(now - before)
    print(f"configurations: {', '.join(configs)}")
    print(f"baseline {baseline['commit']}: {len(before)} unreachable functions")
    print(f"now: {len(now)}, of these {len(new)} new; {len(before - now)} are gone")
    paths = run(
        "git", "-C", root, "ls-files", "src", "api", "python_packaging", "share"
    )
    files = {
        p: set(re.findall(r"\w+", (root / p).read_text(errors="replace")))
        for p in paths
        if re.search(r"\.(c|h|cpp|cu|cuh|cl|clh|hip|py|pyx)$", p)
        and not p.startswith("src/external/")
    }
    names = run("c++filt", *(name for _, name in new)) if new else []
    classes = collections.defaultdict(list)
    for (source, _), name in zip(new, names):
        classes[classify(source, base_name(name), files)].append((source, name))
    for kind, found in sorted(classes.items()):
        print(f"\n{kind}: {len(found)}")
        for source, name in found:
            print(f"  {source}  {name}")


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

    table = states(configs)
    assert table["a.cpp"] == {"f": "dd-", "g": "du-", "pd": "-d-", "pf": "d--"}, table
    found = candidates(table, range(3))
    assert found == {(s, f) for s, names in functions.items() for f in names}, found
    assert ("a.cpp", "g") in candidates(table, [0])
    assert ("a.cpp", "g") not in candidates(table, [0, 1])

    assert base_name("gmx::A<int>::run(std::pair<int, int> const&) const") == "run"
    assert base_name("free_it(void (*)(int))") == "free_it"
    assert base_name("gmx::A::~A()") is None and base_name("gmx::A::A(int)") is None
    assert base_name("operator==(A, A)") is None
    files = {"api/x.cpp": {"p"}, "src/b.cpp": {"q"}, "src/a.h": {"p", "q", "r"}}
    for name, kind in (
        ("p", "public API"),
        ("q", "named in other sources"),
        ("r", "no caller found"),
        (None, "special member or operator"),
    ):
        assert classify("src/a.cpp", name, files) == kind, name
    assert classify("src/external/a.cpp", "r", files) == "vendored"
    print("ok")


if __name__ == "__main__":
    if sys.argv[1:2] == ["scan"] and len(sys.argv) == 4:
        scanned = scan(sys.argv[2])
        json.dump(scanned, open(sys.argv[3], "w"), indent=1, sort_keys=True)
        dead_count = sum(len(r["dead"]) for r in scanned.values())
        print(f"{len(scanned)} objects, {dead_count} unreachable global functions")
    elif sys.argv[1:2] == ["summary"] and len(sys.argv) > 2:
        summary(sys.argv[2:])
    elif sys.argv[1:2] == ["baseline"] and len(sys.argv) > 3:
        results = {Path(p).stem: json.load(open(p)) for p in sys.argv[3:]}
        content = {
            "commit": sys.argv[2],
            "configs": list(results),
            "functions": states(results),
        }
        json.dump(content, sys.stdout, indent=0, sort_keys=True)
        print()
    elif sys.argv[1:2] == ["compare"] and len(sys.argv) > 2:
        repository = Path(__file__).resolve().parent.parent
        compare(
            json.load(open(repository / "admin/reachability-baseline.json")),
            {Path(p).stem: json.load(open(p)) for p in sys.argv[2:]},
            repository,
        )
    elif sys.argv[1:] == ["selftest"]:
        selftest()
    else:
        sys.exit(__doc__)
