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

import json
from pathlib import Path
import stat
import sys
import tempfile
import unittest
from unittest.mock import patch

from cpu import compare_outputs, first_difference, layouts, main, mdrun_command


class ReproducibilityTests(unittest.TestCase):
    def test_separate_pme_rank_only_for_pme_cases(self):
        self.assertIn((4, 1, 1), layouts({"tags": ["cpu", "pme"]}))
        argon = layouts({"tags": ["cpu", "lj"]})
        self.assertIn((2, 0, 1), argon)
        self.assertTrue(all(pme_ranks == 0 for _, pme_ranks, _ in argon))

    def test_ranks_come_from_mdrun_or_from_the_launcher(self):
        own = mdrun_command("gmx", "run.tpr", 4, 1, 1, ())
        self.assertEqual(own[:2], ["gmx", "mdrun"])
        self.assertEqual(own[own.index("-ntmpi") + 1], "4")
        launched = mdrun_command("gmx_mpi", "run.tpr", 4, 1, 1, ["mpiexec", "-n"])
        self.assertEqual(launched[:5], ["mpiexec", "-n", "4", "gmx_mpi", "mdrun"])
        self.assertNotIn("-ntmpi", launched)
        for command in (own, launched):
            self.assertIn("-reprod", command)
            self.assertEqual(command[command.index("-npme") + 1], "1")

    def test_identity_corruption_missing_and_empty_outputs(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            for name in ("first", "second", "restart"):
                (root / name).mkdir()
                for extension in ("trr", "edr"):
                    (root / name / f"run.{extension}").write_bytes(b"scientific data")
            hashes = compare_outputs(root)
            self.assertEqual(hashes["first"], hashes["restart"])
            for name in ("second", "restart"):
                path = root / name / "run.trr"
                path.write_bytes(b"scientific datb")
                with self.assertRaisesRegex(ValueError, "outputs differ"):
                    compare_outputs(root)
                path.write_bytes(b"scientific data")
            path.write_bytes(b"")
            with self.assertRaisesRegex(ValueError, "Empty scientific output"):
                compare_outputs(root)
            path.unlink()
            with self.assertRaises(FileNotFoundError):
                compare_outputs(root)

    def test_first_difference_names_the_frame_and_the_values(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            # Stands in for gmx dump: prints the file under a header with its path
            dump = root / "gmx"
            dump.write_text(
                f"#!{sys.executable}\nimport sys\n"
                "print(sys.argv[-1], 'frame 0:')\n"
                "print(open(sys.argv[-1]).read(), end='')\n"
            )
            dump.chmod(dump.stat().st_mode | stat.S_IXUSR)
            frames = "natoms=2 step=0\nx[0]={1.0}\nnatoms=2 step=10\nx[0]={%s}\n"
            for name, value in (
                ("first", "2.0"),
                ("second", "2.0"),
                ("restart", "2.5"),
            ):
                (root / name).mkdir()
                for extension in ("trr", "edr"):
                    (root / name / f"run.{extension}").write_text(frames % value)
            same = first_difference(
                dump, root / "first/run.trr", root / "second/run.trr", "-f"
            )
            self.assertIn("no difference", same)
            (root / "short.trr").write_text("natoms=2 step=0\nx[0]={1.0}\n")
            short = first_difference(
                dump, root / "first/run.trr", root / "short.trr", "-f"
            )
            self.assertIn("against (end of file)", short)
            unread = first_difference(
                "false", root / "first/run.trr", root / "short.trr", "-f"
            )
            self.assertIn("could not read", unread)
            with self.assertRaisesRegex(ValueError, "restart outputs differ") as caught:
                compare_outputs(root, dump)
            where = "trr: natoms=2 step=10: x[0]={2.0} against x[0]={2.5}"
            self.assertIn(where, str(caught.exception))
            self.assertIn(where, (root / "divergence-restart.txt").read_text())

    def test_selection_is_never_a_pass(self):
        with tempfile.TemporaryDirectory() as directory:
            build = {"executable": "gmx", "launcher": {}}

            def run(only, name):
                output = Path(directory) / name
                argv = ["cpu.py", "--build", directory, "--output", str(output)]
                with patch.object(sys, "argv", argv + ["--only", only]), patch(
                    "cpu.build_info", return_value=build
                ), patch("cpu.run_case", return_value={}) as run_case:
                    main()
                return output, [call.args[3].name for call in run_case.call_args_list]

            output, folders = run("^ens_argon.*-2ranks", "selected")
            self.assertEqual(folders, ["ens_argon_md_pme_vr_cr-2ranks-0pme-1threads"])
            report = json.loads((output / "result.json").read_text())
            self.assertEqual((report["status"], len(report["cases"])), ("partial", 1))
            self.assertIn("not a pass", (output / "summary.md").read_text())
            with self.assertRaisesRegex(ValueError, "No configuration matches"):
                run("no-such-case", "nothing")

    def test_failed_build_guard_retains_report_and_refuses_overwrite(self):
        with tempfile.TemporaryDirectory() as directory:
            output = Path(directory) / "results"
            argv = ["cpu.py", "--build", directory, "--output", str(output)]
            with patch.object(sys, "argv", argv), patch(
                "cpu.build_info", side_effect=ValueError("Stale binary")
            ):
                with self.assertRaisesRegex(ValueError, "Stale binary"):
                    main()
                report = json.loads((output / "result.json").read_text())
                self.assertEqual(report["status"], "failed")
                self.assertIn("Stale binary", (output / "summary.md").read_text())
                with self.assertRaises(FileExistsError):
                    main()


if __name__ == "__main__":
    unittest.main()
