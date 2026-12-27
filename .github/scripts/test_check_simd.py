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

import unittest

from check_simd import RUNS, check_runs, kernel_tests


def junit(*cases):
    return (
        "<testsuites>"
        + "".join(
            f'<testcase classname="Combinations/NbnxmKernelTest" name="{name}" '
            f'result="{result}"/>'
            for name, result in cases
        )
        + "</testsuites>"
    )


def logs(**layouts):
    used = {"default": "4xM", "forced 4xM": "4xM", "forced 2xMM": "2xMM"}
    used |= {"timed": "2xMM", "timed, -reprod": "4xM"} | layouts
    return {
        run[
            0
        ]: f"{run[4]}\nUsing SIMD{used[run[0]]} 4x8 nonbonded short-range kernels\n"
        for run in RUNS
    }


class CheckSimdTests(unittest.TestCase):
    def test_skipped_kernels_are_not_a_pass(self):
        ran = ("WorksWith/type_SIMD4xM_x", "completed")
        both = kernel_tests(junit(ran, ("WorksWith/type_SIMD2xMM_x", "completed")))
        self.assertEqual(both["2xMM"], {"completed": 1, "skipped": 0})
        with self.assertRaisesRegex(ValueError, "No 2xMM"):
            kernel_tests(junit(ran, ("WorksWith/type_SIMD2xMM_x", "skipped")))
        with self.assertRaisesRegex(ValueError, "No 4xM"):
            kernel_tests(junit())

    def test_selection(self):
        self.assertEqual(check_runs(logs())["timed"], "2xMM")
        for wrong in (
            {"forced 2xMM": "4xM"},
            {"forced 4xM": "2xMM"},
            {"timed, -reprod": "2xMM"},
        ):
            with self.assertRaisesRegex(ValueError, "used"):
                check_runs(logs(**wrong))
        silent = logs()
        silent["timed"] = silent["default"]
        with self.assertRaisesRegex(ValueError, "does not report"):
            check_runs(silent)
        plain = logs()
        plain["default"] = "Using plain-C 4x4 nonbonded short-range kernels\n"
        with self.assertRaisesRegex(ValueError, "did not use a SIMD"):
            check_runs(plain)


if __name__ == "__main__":
    unittest.main()
