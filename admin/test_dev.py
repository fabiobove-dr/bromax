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

import argparse
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import unittest

import dev


def resolved(name):
    data = json.loads((dev.ROOT / "CMakePresets.json").read_text())
    every = {preset["name"]: preset for preset in data["configurePresets"]}
    preset = every[name]
    parent = resolved(preset["inherits"]) if "inherits" in preset else {}
    return {**parent, **preset.get("cacheVariables", {})}


class DevTests(unittest.TestCase):
    def test_presets_match_the_ci_configurations(self):
        workflow = (dev.ROOT / ".github/workflows/linux.yml").read_text()
        # Options that every CI test build sets to a literal value
        matrix = workflow.split("\n  documentation:\n")[0]
        fixed = dict(re.findall(r"-D(GMX_\w+)=(\w+)(?=\s)", matrix))
        self.assertIn("GMX_COMPILER_WARNINGS", fixed)
        modes = {
            "debug": ("Debug", "ON", "OFF", "OFF"),
            "release": ("Release", "ON", "OFF", "OFF"),
            "double": ("Release", "ON", "OFF", "ON"),
            "mpi": ("Release", "OFF", "ON", "OFF"),
        }
        names = ("CMAKE_BUILD_TYPE", "GMX_THREAD_MPI", "GMX_MPI", "GMX_DOUBLE")
        for preset, values in modes.items():
            options = resolved(preset)
            for name, value in {**fixed, **dict(zip(names, values))}.items():
                self.assertEqual(options[name], value, f"{preset} {name}")
        # The only other choice of CI is the instruction set of the simd build
        simd = re.search(r"mode == 'simd' && '(\w+)' \|\| '(\w+)'", matrix)
        self.assertEqual(resolved("simd")["GMX_SIMD"], simd[1])
        self.assertEqual(resolved("release")["GMX_SIMD"], simd[2])
        self.assertEqual(resolved("cuda")["GMX_GPU"], "CUDA")

    def test_every_preset_builds_and_tests(self):
        data = json.loads((dev.ROOT / "CMakePresets.json").read_text())
        for kind in ("buildPresets", "testPresets"):
            names = [p["name"] for p in data[kind] if not p.get("hidden")]
            self.assertEqual(names, dev.presets())

    def test_modules_of_changed_files(self):
        paths = [
            "src/gromacs/ewald/pme.cpp",
            "src/gromacs/nbnxm/kernels_simd_4xm/kernel.h",
            "src/programs/mdrun/tests/pmetest.cpp",
            "src/gromacs/CMakeLists.txt",
            "docs/index.rst",
        ]
        self.assertEqual(
            dev.modules(paths),
            {"src/gromacs/ewald", "src/gromacs/nbnxm", "src/programs/mdrun"},
        )

    def test_selection_from_generated_ctest_files(self):
        with tempfile.TemporaryDirectory() as directory:
            build = Path(directory)
            for folder, line in {
                "src/gromacs/ewald/tests": "add_test([=[EwaldUnitTests]=] "
                '"/b/bin/ewald-test" "--gtest_output=xml:/b/EwaldUnitTests.xml")',
                "src/programs/mdrun/tests": "add_test([=[MdrunMpi2RankPmeTests]=] "
                '"/usr/bin/mpiexec" "-n" "2" "/b/bin/mdrun-mpi-pme-test" "-ntomp" "2")',
            }.items():
                (build / folder).mkdir(parents=True)
                (build / folder / "CTestTestfile.cmake").write_text(line + "\n")
            tests = dev.registered_tests(build)
        ewald = ("src/gromacs/ewald/tests", "EwaldUnitTests", "ewald-test")
        pme = (
            "src/programs/mdrun/tests",
            "MdrunMpi2RankPmeTests",
            "mdrun-mpi-pme-test",
        )
        self.assertEqual(tests, [ewald, pme])
        self.assertEqual(dev.select_tests(tests, {"src/gromacs/ewald"}), [ewald])
        self.assertEqual(dev.select_tests(tests, set(), "Pme"), [pme])
        self.assertEqual(dev.select_tests(tests, {"src/gromacs/math"}), [])
        nested = ("src/gromacs/applied_forces/colvars/tests", "ColvarsTest", "c-test")
        self.assertEqual(
            dev.select_tests([nested, ewald], {"src/gromacs/applied_forces"}), [nested]
        )

    def test_jobs_follow_available_memory(self):
        gib = 1024 * 1024
        self.assertEqual(dev.job_count(24, 13 * gib), 6)
        self.assertEqual(dev.job_count(4, 64 * gib), 4)
        self.assertEqual(dev.job_count(8, gib // 2), 1)

    def test_preset_variables_include_inherited_ones(self):
        for name in dev.presets():
            self.assertEqual(dev.preset_variables(name), resolved(name))
        self.assertEqual(dev.preset_variables("cuda")["GMX_SIMD"], "AVX2_256")

    @unittest.skipUnless(
        all(map(shutil.which, ("cmake", "ninja", os.environ.get("CC", "cc")))),
        "requires cmake, ninja and a C compiler",
    )
    def test_bisect_finds_the_first_bad_commit_and_admits_what_it_cannot_judge(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)

            def git(*args):
                identity = ["-c", "user.name=T", "-c", "user.email=t@example.invalid"]
                command = ["git", *identity, *args]
                return subprocess.check_output(command, cwd=root, text=True).strip()

            def commit(code):
                source = f"#include <stdio.h>\nint main(void) {{ {code} }}\n"
                (root / "src/x/x.c").write_text(source)
                git("add", ".")
                git("commit", "-qm", code)
                return git("rev-parse", "HEAD")

            def bisect(good, bad, tests="^XTests$", timeout=60):
                options = {"preset": "release", "jobs": 2, "timeout": timeout}
                args = argparse.Namespace(good=good, bad=bad, tests=tests, **options)
                code = dev.bisect(args, root)
                result = root / "build/bisect-release/result.json"
                return code, json.loads(result.read_text()) if result.exists() else None

            (root / "src/x").mkdir(parents=True)
            (root / ".gitignore").write_text("build\n")
            (root / "CMakeLists.txt").write_text(
                "cmake_minimum_required(VERSION 3.16)\nproject(x C)\nenable_testing()\n"
                "set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)\n"
                "add_subdirectory(src/x)\n"
            )
            (root / "src/x/CMakeLists.txt").write_text(
                "add_executable(x-test x.c)\nadd_test(NAME XTests COMMAND x-test)\n"
            )
            git("init", "-q")
            good = commit("return 0;")
            commit("return 0; /* unrelated */")
            first_bad = commit("return 1;")
            commit("return 1; /* unrelated */")
            bad = commit("return 2;")

            code, result = bisect(good, bad)
            self.assertEqual((code, result["first_bad"]), (0, first_bad))
            self.assertEqual(
                result["steps"][0], {**result["steps"][0], "result": "bad"}
            )
            # The caller's checkout is untouched
            self.assertEqual(git("rev-parse", "HEAD"), bad)
            self.assertEqual(git("status", "--porcelain"), "")

            # Ends that do not behave as claimed, and a test that does not exist
            self.assertEqual(bisect(first_bad, bad), (1, None))
            self.assertEqual(bisect(good, good), (1, None))
            self.assertEqual(bisect(good, bad, tests="^NoSuchTests$"), (1, None))

            # A revision that does not compile can be neither blamed nor cleared
            git("checkout", "-q", "-b", "other", good)
            commit("return 0 /* no semicolon */")
            code, result = bisect(good, commit("return 1;"))
            self.assertEqual((code, result["first_bad"]), (1, None))
            self.assertIn("unbuildable", [step["result"] for step in result["steps"]])

            # Neither is a test that hangs or that fails only the first time
            def first_result():
                steps = root / "build/bisect-release/steps.jsonl"
                return json.loads(steps.read_text().splitlines()[0])["result"]

            self.assertEqual(bisect(good, commit("for (;;) { }"), timeout=1), (1, None))
            self.assertEqual(first_result(), "timeout")
            once = 'if (fopen("seen", "r")) return 0; fopen("seen", "w"); return 1;'
            self.assertEqual(bisect(good, commit(once)), (1, None))
            self.assertEqual(first_result(), "not reproducible")

    def test_invalid_selection_is_rejected(self):
        for option in (["--preset", "windows"], ["--module", "no_such_module"]):
            result = subprocess.run(
                [dev.__file__, "test", *option],
                capture_output=True,
                text=True,
            )
            self.assertEqual(result.returncode, 2, result.stderr)


if __name__ == "__main__":
    unittest.main()
