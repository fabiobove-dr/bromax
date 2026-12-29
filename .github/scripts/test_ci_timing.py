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

import ci_timing


def job(name, conclusion, created, started, completed, steps=()):
    return {
        "name": name,
        "conclusion": conclusion,
        "created_at": created,
        "started_at": started,
        "completed_at": completed,
        "steps": [
            {"name": step, "started_at": begin, "completed_at": end}
            for step, begin, end in steps
        ],
    }


class TimingTest(unittest.TestCase):
    def test_rows_report_waiting_running_and_the_end_of_the_last_job(self):
        run = {
            "id": 7,
            "head_sha": "0123456789abcdef",
            "event": "push",
            "run_started_at": "2026-12-28T12:00:00Z",
        }
        build = [
            ("Build", "2026-12-28T12:01:05Z", "2026-12-28T12:03:05Z"),
            ("Checkout", "2026-12-28T12:01:00Z", "2026-12-28T12:01:05Z"),
            # a step that did not run has no times
            ("Upload", None, None),
        ]
        jobs = [
            job(
                "lint",
                "success",
                "2026-12-28T12:00:00Z",
                "2026-12-28T12:00:02Z",
                "2026-12-28T12:01:00Z",
            ),
            job(
                "build",
                "failure",
                "2026-12-28T12:00:00Z",
                "2026-12-28T12:01:00Z",
                "2026-12-28T12:04:00Z",
                build,
            ),
            job(
                "docs",
                "skipped",
                "2026-12-28T12:00:00Z",
                "2026-12-28T12:00:00Z",
                "2026-12-28T11:59:59Z",
            ),
            job("queued", None, "2026-12-28T12:00:00Z", "2026-12-28T12:00:00Z", None),
        ]
        self.assertEqual(
            list(ci_timing.rows(run, jobs)),
            [
                [7, "0123456789", "push", 240, "lint", "success", 2, 58, ""],
                [
                    7,
                    "0123456789",
                    "push",
                    240,
                    "build",
                    "failure",
                    60,
                    180,
                    "Build=120",
                ],
            ],
        )

    def test_run_without_a_finished_job_has_no_rows(self):
        run = {"id": 7, "run_started_at": "2026-12-28T12:00:00Z"}
        self.assertEqual(list(ci_timing.rows(run, [{"conclusion": None}])), [])


if __name__ == "__main__":
    unittest.main()
