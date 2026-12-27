#!/usr/bin/env python3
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

"""Exploratory configure, build and test loop on top of CMakePresets.json.

Runs the tests of the modules that differ from the merge base with origin/main,
uncommitted changes included. Which test belongs to which module comes from the
configured build. A pass here is not evidence for a pull request; CI on a clean
commit is.
"""

import argparse
import json
import os
from pathlib import Path
import re
import shlex
import shutil
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]


def presets():
    data = json.loads((ROOT / "CMakePresets.json").read_text())
    return [p["name"] for p in data["configurePresets"] if not p.get("hidden")]


def run(args, **options):
    print("+ " + shlex.join(map(str, args)), flush=True)
    return subprocess.run(args, cwd=ROOT, **options).returncode


def git(*args):
    return subprocess.check_output(["git", *args], cwd=ROOT, text=True)


def changed_files():
    base = git("merge-base", "origin/main", "HEAD").strip()
    changed = git("diff", "--no-renames", "--name-only", "-z", base)
    untracked = git("ls-files", "--others", "--exclude-standard", "-z")
    return base, sorted(set((changed + untracked).split("\0")) - {""})


def modules(paths):
    """Return the source directories whose tests cover the given files"""
    found = set()
    for path in paths:
        match = re.match(r"src/(?:gromacs|programs)/[^/]+(?=/)", path)
        if match:
            found.add(match[0])
    return found


def registered_tests(build):
    """Return (source directory, CTest name, executable) for each unit test.

    CTest itself leaves out the command of a test that is not built yet.
    """
    result = []
    for file in sorted(build.glob("src/**/CTestTestfile.cmake")):
        folder = file.parent.relative_to(build).as_posix()
        for name, command in re.findall(
            r"^add_test\((?:\[=\[)?([^\]\s]+)(?:\]=\])? (.*)\)$", file.read_text(), re.M
        ):
            binary = re.search(r'/bin/([^/"]+-tests?)"', command)
            if binary:
                result.append((folder, name, binary[1]))
    return result


def select_tests(tests, directories, pattern=None):
    # Some modules have tests in subdirectories
    folders = tuple(f"{directory}/" for directory in directories)
    return [
        test
        for test in tests
        if test[0].startswith(folders) or (pattern and re.search(pattern, test[1]))
    ]


def job_count(cpus, available_kib):
    # A compiler process of this code base can need about 2 GiB
    return max(1, min(cpus, available_kib // (2 * 1024 * 1024)))


def default_jobs():
    text = Path("/proc/meminfo").read_text()
    available = int(re.search(r"^MemAvailable:\s+(\d+)", text, re.M)[1])
    return job_count(len(os.sched_getaffinity(0)), available)


def require(*tools):
    missing = [tool for tool in tools if not shutil.which(tool)]
    if missing:
        raise SystemExit(f"Missing prerequisites: {', '.join(missing)}")


def lint(base, paths):
    formatter = os.environ.get("CLANG_FORMAT", "clang-format-18")
    require(formatter, "rsync")
    os.environ["CLANG_FORMAT"] = formatter
    failed = run(["admin/clang-format.sh", f"--rev={base}", "check"])
    failed |= run(["admin/copyright.sh", f"--rev={base}", "check"])
    python = [p for p in paths if p.endswith(".py") and (ROOT / p).is_file()]
    if python:
        require("black", "flake8")
        failed |= run(["black", "--check", "--config", ".black.toml", "--", *python])
        failed |= run(["flake8", "--", *python])
    return failed


def configure(args):
    require("cmake", "ctest", "ninja")
    build = ROOT / "build" / args.preset
    extra = args.cmake
    if not (build / "build.ninja").is_file():
        if shutil.which("ccache"):
            launcher = [f"-DCMAKE_{x}_COMPILER_LAUNCHER=ccache" for x in ("C", "CXX")]
            extra = launcher + extra
    elif not extra:
        # Reruns CMake only if one of its inputs changed, such as a list of tests
        if run(["ninja", "-C", str(build), "build.ninja"]):
            raise SystemExit("Configuration failed")
        return build
    if run(["cmake", "--preset", args.preset, *extra]):
        raise SystemExit("Configuration failed")
    return build


def test(args, paths):
    build = configure(args)
    check = ["ctest", "--preset", args.preset, "--parallel", str(args.jobs)]
    if args.all:
        targets = ["all", "tests"]
    else:
        tests = registered_tests(build)
        directories = modules(paths) | {f"src/gromacs/{name}" for name in args.module}
        for folder in sorted(directories):
            if not select_tests(tests, {folder}):
                print(f"No unit tests registered for {folder}")
        selected = select_tests(tests, directories, args.tests)
        if not selected:
            raise SystemExit("No tests selected; use --module, --tests or --all")
        targets = sorted({binary for _, _, binary in selected})
        names = "|".join(sorted({re.escape(name) for _, name, _ in selected}))
        check += ["--tests-regex", f"^({names})$"]
    if run(
        ["cmake", "--build", str(build), "--parallel", str(args.jobs)]
        + ["--target", *targets]
    ):
        return 1
    # Tests choose their own thread counts
    environment = {k: v for k, v in os.environ.items() if k != "OMP_NUM_THREADS"}
    return run(check, env=environment)


def list_tests(args):
    for folder, name, binary in registered_tests(configure(args)):
        print(f"{folder.removesuffix('/tests'):36} {binary:32} {name}")


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n", 1)[0])
    commands = parser.add_subparsers(dest="command", required=True)
    commands.add_parser("lint", help="check formatting of the changed files")
    tester = commands.add_parser("test", help="build and run tests of changed modules")
    lister = commands.add_parser("list", help="list module, test target and CTest name")
    for command in (tester, lister):
        command.add_argument("--preset", choices=presets(), default="debug")
        command.add_argument("cmake", nargs="*", help="after --, extra cmake arguments")
    tester.add_argument("--module", action="append", default=[], help="e.g. ewald")
    tester.add_argument("--tests", help="also run CTest names matching this regex")
    tester.add_argument("--all", action="store_true", help="build and run everything")
    tester.add_argument("--jobs", type=int, default=default_jobs())
    args = parser.parse_args()
    for name in getattr(args, "module", []):
        if not (ROOT / "src/gromacs" / name).is_dir():
            parser.error(f"no such module: {name}")

    if args.command == "list":
        list_tests(args)
        return 0
    base, paths = changed_files()
    state = "modified" if git("status", "--porcelain").strip() else "clean"
    print(f"Source {git('rev-parse', 'HEAD').strip()} ({state}), base {base}")
    failed = lint(base, paths) if args.command == "lint" else test(args, paths)
    print(
        f"{'FAILED' if failed else 'passed'}: exploratory, not qualification evidence"
    )
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
