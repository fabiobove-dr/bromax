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


import contextlib
import io
import json
import os
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

import qualify

RESIDENT = """\
PP tasks will do non-perturbed short-ranged interactions on the GPU
PP task will update and constrain coordinates on the GPU
PME tasks will do all aspects on the GPU
"""
GRAPH = (
    " MD Graph                  1    4        156       0.002          0.016   2.2\n"
)
LEAK = """\
========= COMPUTE-SANITIZER
========= Leaked 6967984 bytes at 0x7ec1db400000
=========         Host Frame: cuMemAlloc_v2 [0x32b99f] in libcuda.so.1
=========         Host Frame:  [0x35d799] in {}
========= LEAK SUMMARY: 6967984 bytes leaked in 1 allocations
========= ERROR SUMMARY: {}
"""


class QualifyTests(unittest.TestCase):
    def test_log_has_to_state_every_placement(self):
        placements = qualify.PLACEMENTS["ens_water_md_settle_pme_vr"]
        self.assertEqual(qualify.misplaced(placements["resident"], RESIDENT), [])
        self.assertEqual(qualify.misplaced(placements["graph"], RESIDENT), ["graph"])
        self.assertEqual(qualify.misplaced(placements["graph"], RESIDENT + GRAPH), [])
        self.assertEqual(
            qualify.misplaced(
                placements["pme"], RESIDENT.replace("GPU\nPME", "CPU\nPME")
            ),
            [],
        )
        # Work that moved to the CPU, and work on the GPU that was not asked for
        self.assertEqual(
            qualify.misplaced(placements["resident"], ""), ["nb", "pme", "update"]
        )
        self.assertEqual(
            qualify.misplaced(qualify.CPU, RESIDENT), ["nb", "pme", "update"]
        )

    def test_deviations_beyond_tolerance_and_nan_fail(self):
        reference = {
            "forces": [1000.0, 0.0],
            "Potential": -30000.0,
            "Vir-XX": 4000.0,
            "Vir-XY": 0.1,
        }

        def wrong(**change):
            return qualify.beyond(
                qualify.compare_step(reference, {**reference, **change})
            )

        self.assertEqual(wrong(), [])
        self.assertEqual(wrong(forces=[1000.4, 0.04]), [])
        self.assertEqual(wrong(forces=[1000.6, 0.0]), ["forces"])
        self.assertEqual(wrong(forces=[1000.0, 0.06]), ["forces"])
        self.assertEqual(wrong(forces=[float("nan"), 0.0]), ["forces"])
        self.assertEqual(wrong(forces=[0.0, float("nan")]), ["forces"])
        self.assertEqual(wrong(Potential=-30003.0), ["energies"])
        self.assertEqual(wrong(**{"Vir-XY": 0.2}), [])
        self.assertEqual(wrong(**{"Vir-XY": 0.4}), ["virial"])
        with self.assertRaisesRegex(ValueError, "1 values for 2"):
            wrong(forces=[1000.0])

    def test_nan_in_a_later_frame_is_kept(self):
        self.assertEqual(qualify.worst([0.0, 2.0, 1.0]), 2.0)
        for frames in ([float("nan"), 0.0], [0.0, float("nan"), 0.0]):
            self.assertEqual(qualify.beyond({"path": qualify.worst(frames)}), ["path"])

    def test_only_the_known_cufft_report_passes_memcheck(self):
        def status(tool, code, log):
            return qualify.classify(tool, code, log)[0]

        clean = "========= COMPUTE-SANITIZER\n========= ERROR SUMMARY: 0 errors\n"
        self.assertEqual(status("initcheck", 0, clean), "pass")
        self.assertEqual(status("initcheck", 1, clean), "fail")
        self.assertEqual(status("initcheck", 0, "Finished mdrun\n"), "fail")
        known = LEAK.format("libcufft.so.12", "1 error")
        self.assertEqual(status("memcheck", 77, known), "pass")
        self.assertEqual(status("initcheck", 77, known), "fail")
        ours = LEAK.format("libgromacs.so.12", "1 error")
        self.assertEqual(status("memcheck", 77, ours), "fail")
        more = LEAK.format("libcufft.so.12", "2 errors")
        self.assertEqual(status("memcheck", 77, more), "fail")

    def test_energies_are_read_without_the_step_counts(self):
        text = (
            "                   time:   5.0e-02         step:           100\n"
            "                                             nsteps:           100\n"
            "                delta_t:   5.0e-04    sum steps:             0\n"
            "               Component        Energy  Sum sq. dev.    Sum Energy\n"
            "                 LJ (SR)   6.42253e+03\n"
            "            Coulomb (SR)  -3.90236e+04   1.0e+00  2.0e+00\n"
        )
        with tempfile.TemporaryDirectory() as directory:
            gmx = Path(directory) / "gmx"
            gmx.write_text(f"#!/bin/sh\ncat <<'EOT'\n{text}EOT\n")
            gmx.chmod(0o755)
            self.assertEqual(
                qualify.dump(gmx, "run.edr", "-e"),
                [{"LJ (SR)": 6422.53, "Coulomb (SR)": -39023.6}],
            )

    def test_missing_gpu_or_check_is_never_a_pass(self):
        done = {"status": "pass"}
        self.assertEqual(qualify.overall({}), "failed")
        self.assertEqual(qualify.overall({"a": done}), "passed")
        for status, result in (
            ("unsupported", "passed"),
            ("not-run", "incomplete"),
            ("fail", "failed"),
        ):
            checks = {"a": done, "b": {"status": status}}
            self.assertEqual(qualify.overall(checks), result)
        with tempfile.TemporaryDirectory() as directory:
            output = Path(directory) / "out"
            argv = ["--build", directory, "--output", str(output)]
            with patch.dict(
                os.environ, {"PATH": directory}
            ), contextlib.redirect_stdout(io.StringIO()):
                self.assertEqual(qualify.main(argv), 1)
            report = json.loads((output / "result.json").read_text())
            self.assertEqual(report["status"], "incomplete")
            self.assertEqual(set(report["checks"]), set(qualify.planned()))
            states = {check["status"] for check in report["checks"].values()}
            self.assertEqual(states, {"not-run"})
            self.assertIn("no NVIDIA GPU", (output / "summary.md").read_text())


if __name__ == "__main__":
    unittest.main()
