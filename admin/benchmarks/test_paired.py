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

import copy
import json
import os
import shutil
import subprocess
import sys
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

from paired import (
    COMPARABLE,
    build_info,
    check_comparable,
    check_environment,
    command,
    environment_record,
    main,
    comparison,
    gpu_placement,
    gpu_stages,
    gpu_table,
    launch,
    performance,
    scientific_text,
    selections,
    tpr_physics,
)


class BenchmarkTests(unittest.TestCase):
    def pairs(self, ratio):
        return [
            {"baseline": {"ms_step": 10}, "candidate": {"ms_step": 10 * ratio}}
            for _ in range(5)
        ]

    def test_three_outcomes_and_incomplete_comparison(self):
        self.assertEqual(comparison(self.pairs(0.8))["outcome"], "improvement")
        self.assertEqual(comparison(self.pairs(1.2))["outcome"], "regression")
        self.assertEqual(
            comparison(self.pairs(1))["outcome"], "indistinguishable/noise"
        )
        noisy = copy.deepcopy(self.pairs(1))
        for pair, value in zip(noisy, [8, 12, 9, 11, 10]):
            pair["candidate"]["ms_step"] = value
        self.assertEqual(comparison(noisy)["outcome"], "indistinguishable/noise")
        with self.assertRaises(ValueError):
            comparison(noisy[:4])

    @patch.dict(os.environ, {"PATH": os.environ["PATH"]}, clear=True)
    def test_dirty_sources_and_stale_binary_fail(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            with patch(
                "paired.subprocess.check_output", side_effect=[b"sha\n", b" M source"]
            ):
                with self.assertRaisesRegex(ValueError, "Tracked source changes"):
                    build_info(root, root, root)
            (root / "version.txt").write_text("GIT SHA1 hash: wrong\n")
            (root / "CMakeCache.txt").write_text("")
            with patch(
                "paired.subprocess.check_output", side_effect=["sha\n", b"", ""]
            ), patch("paired.command"):
                with self.assertRaisesRegex(ValueError, "Executable commit"):
                    build_info(root, root, root)

    def fake_build(self, root, version_suffix="", drop=None, gpu="disabled"):
        """Make a clean checkout and a build whose gmx loads a real libgromacs"""

        def run(*args):
            subprocess.run(args, cwd=root, check=True, capture_output=True)

        source, build = root / "source", root / "build"
        for folder in (source / "src", build / "bin", build / "lib"):
            folder.mkdir(parents=True)
        run("git", "init", "-q", "source")
        (source / "src/a.cpp").write_text("")
        run("git", "-C", "source", "add", ".")
        identity = ["-c", "user.name=T", "-c", "user.email=t@example.invalid"]
        run("git", "-C", "source", *identity, "commit", "-qm", "base")
        sha = subprocess.check_output(
            ["git", "rev-parse", "HEAD"], cwd=source, text=True
        ).strip()
        fields = {name: "x" for name in COMPARABLE}
        fields.update({"Precision": "mixed", "GPU support": gpu})
        fields.pop(drop, None)
        text = f"GIT SHA1 hash: {sha}{version_suffix}\\n" + "".join(
            f"{name}: {value}\\n" for name, value in fields.items()
        )
        (root / "lib.c").write_text("int f(void) { return 0; }\n")
        (root / "gmx.c").write_text(
            "#include <stdio.h>\nint f(void);\n"
            f'int main(void) {{ fputs("{text}", stdout); return f(); }}\n'
        )
        library = "build/lib/libgromacs.so"
        soname = "-Wl,-soname,libgromacs.so"
        run("gcc", "-shared", "-fPIC", soname, "lib.c", "-o", library)
        rpath = "-Wl,-rpath,$ORIGIN/../lib"
        run("gcc", "gmx.c", library, rpath, "-o", "build/bin/gmx")
        (build / "CMakeCache.txt").write_text("BUILD_SHARED_LIBS:BOOL=ON\n")
        return source, build

    def check_build(self, message=None, change=None, accept={}, **options):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            source, build = self.fake_build(root, **options)
            if change:
                change(source, build)
            environment = {"PATH": os.environ["PATH"]}
            with patch.dict(os.environ, environment, clear=True):
                if message is None:
                    return build_info(source, build, root, **accept)
                with self.assertRaisesRegex(ValueError, message):
                    build_info(source, build, root, **accept)

    @unittest.skipUnless(shutil.which("gcc"), "requires gcc")
    def test_build_identity_includes_the_loaded_library(self):
        info = self.check_build()
        self.assertTrue(info["libraries"]["libgromacs.so"]["from_build"])
        self.assertFalse(info["libraries"]["libc.so.6"]["from_build"])
        self.assertEqual(len(info["libraries"]["libgromacs.so"]["sha256"]), 64)
        self.assertEqual(info["environment"]["names"], ["PATH"])

    @unittest.skipUnless(shutil.which("gcc"), "requires gcc")
    def test_unverified_builds_fail(self):
        def foreign_library(source, build):
            # The same launcher now loads a library from outside the build
            library = build / "lib/libgromacs.so"
            library.rename(source.parent / "other.so")
            library.symlink_to(source.parent / "other.so")

        def untracked_source(source, build):
            (source / "src/extra.cpp").write_text("")

        def static_library_expected(source, build):
            subprocess.run(
                ["gcc", source.parent / "gmx.c", source.parent / "lib.c"]
                + ["-o", build / "bin/gmx"],
                check=True,
            )

        self.check_build("not from the build", foreign_library)
        self.check_build("Untracked build inputs", untracked_source)
        self.check_build("has to load libgromacs", static_library_expected)
        self.check_build("Executable commit", version_suffix=" (dirty)")
        self.check_build("does not report: SIMD", drop="SIMD instructions")

    @unittest.skipUnless(shutil.which("gcc"), "requires gcc")
    def test_other_precision_and_external_mpi_only_on_request(self):
        def external_mpi(source, build):
            (build / "bin/gmx").rename(build / "bin/gmx_mpi")
            with (build / "CMakeCache.txt").open("a") as cache:
                cache.write("GMX_MPI:BOOL=ON\nMPIEXEC_NUMPROC_FLAG:STRING=-n\n")
                cache.write(f"MPIEXEC_EXECUTABLE:FILEPATH={shutil.which('true')}\n")

        self.assertEqual(self.check_build()["launcher"], {})
        self.check_build("external MPI library is not supported", external_mpi)
        info = self.check_build(None, external_mpi, {"external_mpi": True})
        self.assertTrue(info["executable"].endswith("bin/gmx_mpi"))
        self.assertEqual(info["launcher"]["command"], [shutil.which("true"), "-n"])
        self.assertEqual(len(info["launcher"]["sha256"]), 64)
        self.check_build("one of: double", accept={"precisions": ("double",)})

    def test_gpu_build_only_on_request(self):
        cuda = {"gpu": "CUDA"}
        self.assertEqual(self.check_build()["backend"], "cpu")
        self.check_build("GPU support has to be disabled", **cuda)
        self.check_build("GPU support has to be CUDA", accept=cuda)
        info = self.check_build(accept=cuda, **cuda)
        self.assertEqual(info["backend"], "cuda")

    def test_environment_overrides_fail(self):
        check_environment({"PATH": "/bin", "OMP_NUM_THREADS": "2"})
        for name in ("GMX_NBNXM_SIMD_AUTOTUNE", "GMXLIB", "LD_PRELOAD", "OMP_PLACES"):
            with self.assertRaisesRegex(ValueError, name):
                check_environment({name: "x"})

    def test_environment_record_keeps_secrets_out_and_follows_every_value(self):
        environment = {"PATH": "/bin", "TOKEN": "secret", "OMP_NUM_THREADS": "2"}
        record = environment_record(environment)
        self.assertEqual(record["names"], ["PATH", "TOKEN"])
        self.assertEqual(record["values"], {"PATH": "/bin"})
        self.assertNotIn("secret", str(record))
        # Child commands do not inherit OMP_NUM_THREADS
        self.assertEqual(
            record, environment_record({**environment, "OMP_NUM_THREADS": "9"})
        )
        for change in ({"TOKEN": "other"}, {"OMPI_MCA_x": "1"}):
            other = environment_record({**environment, **change})
            self.assertNotEqual(record["sha256"], other["sha256"])
        self.assertEqual(other["values"], {"OMPI_MCA_x": "1", "PATH": "/bin"})

    def test_selections_need_the_nonbonded_kernel(self):
        log = (
            "Using 1 MPI thread\nUsing 2 OpenMP threads \n\n"
            "Using SIMD4xM 4x8 nonbonded short-range kernels\n\nNot Using this\n"
        )
        self.assertEqual(
            selections(log),
            [
                "Using 1 MPI thread",
                "Using 2 OpenMP threads ",
                "Using SIMD4xM 4x8 nonbonded short-range kernels",
            ],
        )
        with self.assertRaisesRegex(ValueError, "nonbonded kernel"):
            selections("Using 1 MPI thread\n")

    # Shortened from a log of mdrun
    GPU_LOG = """PP tasks will do non-perturbed short-ranged interactions on the GPU
PP task will update and constrain coordinates on the CPU
PME tasks will do all aspects on the GPU

 GPU timings
------------------------------------------------------------------
 Computing:                         Count  Wall t (s)      ms/step       %
------------------------------------------------------------------
 Pair list H2D                          3       0.002        0.640     2.0
 Nonbonded F+ene+prune k.               3       0.002        0.551     1.7
 PME 3D-FFT r2c                       201       0.040        0.199    40.1
------------------------------------------------------------------
 Total                                          0.097        0.481   100.0
------------------------------------------------------------------
 The stages ran in more than one GPU stream and can overlap. The time of a stage
 includes waiting for work of other streams, and the total is not elapsed time.
------------------------------------------------------------------
 *Dynamic pruning                      98       0.006        0.065     6.6
------------------------------------------------------------------

Performance:       43.146        0.556        4.005           20.410
"""

    def test_gpu_stages_are_read_and_never_summed(self):
        timed = gpu_stages(self.GPU_LOG)
        self.assertTrue(timed["overlap"])
        self.assertEqual(
            list(timed["stages"]),
            [
                "Pair list H2D",
                "Nonbonded F+ene+prune k.",
                "PME 3D-FFT r2c",
                "*Dynamic pruning",
            ],
        )
        self.assertEqual(
            timed["stages"]["PME 3D-FFT r2c"],
            {"count": 201, "seconds": 0.040, "ms_per_call": 0.199},
        )
        with self.assertRaisesRegex(ValueError, "no GPU stage times"):
            gpu_stages("Performance: 1 1 1 1\n")
        fewer = {"stages": {"Pair list H2D": timed["stages"]["Pair list H2D"]}}
        table = gpu_table(
            {"name": "c", "gpu_stages": {"baseline": timed, "candidate": fewer}}
        )
        self.assertIn("| Pair list H2D | 0.640 | 0.640 |", table)
        self.assertIn("| PME 3D-FFT r2c | 0.199 | - |", table)

    def test_gpu_runs_have_to_use_the_gpu(self):
        self.assertEqual(
            gpu_placement(self.GPU_LOG),
            [
                "PP tasks will do non-perturbed short-ranged interactions on the GPU",
                "PME tasks will do all aspects on the GPU",
            ],
        )
        with self.assertRaisesRegex(ValueError, "nonbonded work on the GPU"):
            gpu_placement("PME tasks will do all aspects on the GPU\n")
        case = {"benchmark": {"warmup_steps": 1000}}
        for cuda, nonbonded in ((True, "gpu"), (False, "cpu")):
            args = launch("gmx", Path("case"), case, cuda)
            self.assertEqual(args[args.index("-nb") + 1], nonbonded)

    def test_builds_with_different_flags_or_libraries_do_not_compare(self):
        def build(**version):
            return {
                "version": {**{name: "x" for name in COMPARABLE}, **version},
                "libraries": {
                    "libgromacs.so": {"sha256": str(version), "from_build": True},
                    "libfftw3f.so.3": {"sha256": "a", "from_build": False},
                },
            }

        check_comparable(build(), build(Other="y"))
        with self.assertRaisesRegex(ValueError, "C\\+\\+ compiler flags"):
            check_comparable(build(), build(**{"C++ compiler flags": "-O0"}))
        other = build()
        other["libraries"]["libfftw3f.so.3"]["sha256"] = "b"
        with self.assertRaisesRegex(ValueError, "external libraries"):
            check_comparable(build(), other)

    def test_wrong_fork_failure_retains_json_and_summary(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            args = [
                "paired.py",
                "--baseline",
                str(root),
                "--candidate",
                str(root),
                "--baseline-build",
                str(root),
                "--candidate-build",
                str(root),
                "--output",
                str(root / "results"),
            ]
            with patch("paired.sys.argv", args), patch("paired.command"), patch(
                "paired.subprocess.check_output",
                return_value="https://github.com/gromacs/gromacs.git",
            ):
                with self.assertRaisesRegex(ValueError, "Bromax fork"):
                    main()
            result = json.loads((root / "results/results.json").read_text())
            self.assertEqual(result["status"], "failed")
            self.assertIn("Bromax fork", (root / "results/summary.md").read_text())

    def test_child_commands_do_not_inherit_conflicting_omp_thread_count(self):
        with tempfile.TemporaryDirectory() as directory, patch.dict(
            os.environ, {"OMP_NUM_THREADS": "99"}
        ):
            root = Path(directory)
            command(
                [
                    sys.executable,
                    "-c",
                    "import os; print(os.environ.get('OMP_NUM_THREADS', 'unset'))",
                ],
                root,
                root / "command.log",
            )
            self.assertEqual((root / "command.log").read_text().strip(), "unset")
            command(
                [sys.executable, "-c", "import os; print(os.environ['ADDED'])"],
                root,
                root / "command.log",
                {"ADDED": "yes"},
            )
            self.assertEqual((root / "command.log").read_text().strip(), "yes")
            self.assertNotIn("ADDED", os.environ)
            self.assertEqual(os.environ["OMP_NUM_THREADS"], "99")

    def test_real_counter_format_and_invalid_values(self):
        text = "Performance:        0.104      230.721       51.912            0.052"
        self.assertEqual(performance(text), {"ns_day": 0.104, "ms_step": 51.912})
        for invalid in ("missing", "Performance: 0 1 2", "Performance: 1 1 0"):
            with self.assertRaises(ValueError):
                performance(invalid)

    def test_provenance_comments_ignored_but_physics_changes_rejected(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "mdp"
            path.write_text("; commit abc\ndt = 0.002 ; ps\n")
            first = scientific_text(path)
            path.write_text("; commit def\ndt = 0.002\n")
            self.assertEqual(first, scientific_text(path))
            path.write_text("dt = 0.004\n")
            self.assertNotEqual(first, scientific_text(path))
            path.write_text("different banner\ninputrec:\ndt = 0.002\n")
            self.assertEqual(tpr_physics(path), "dt = 0.002\n")
            path.write_text("no input record")
            with self.assertRaises(ValueError):
                tpr_physics(path)


if __name__ == "__main__":
    unittest.main()
