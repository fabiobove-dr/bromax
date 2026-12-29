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


"""Print job and step durations of GitHub Actions runs as tab-separated rows.

Usage: ci_timing.py [--repo OWNER/NAME] RUN_ID...

One row per job that ran. ``run_wall_s`` is the time from the start of the run
to the end of its last job, ``wait_s`` the time a job waited for a runner or
for the jobs it needs, and the sum of ``job_s`` over a run its runner time.
Steps shorter than ten seconds are left out. Needs an authenticated ``gh``.
These are CI latencies: nothing here measures simulation performance.
"""

import argparse
import json
import subprocess
from datetime import datetime

COLUMNS = "run sha event run_wall_s job result wait_s job_s steps".split()


def seconds(start, end):
    def parse(text):
        return datetime.fromisoformat(text.replace("Z", "+00:00"))

    return int((parse(end) - parse(start)).total_seconds())


def rows(run, jobs, shortest_step=10):
    jobs = [job for job in jobs if job["conclusion"] not in (None, "skipped")]
    if not jobs:
        return
    wall = max(seconds(run["run_started_at"], job["completed_at"]) for job in jobs)
    for job in jobs:
        steps = [
            (step["name"], seconds(step["started_at"], step["completed_at"]))
            for step in job["steps"]
            if step.get("started_at") and step.get("completed_at")
        ]
        yield [
            run["id"],
            run["head_sha"][:10],
            run["event"],
            wall,
            job["name"],
            job["conclusion"],
            seconds(job["created_at"], job["started_at"]),
            seconds(job["started_at"], job["completed_at"]),
            "; ".join(
                f"{name}={time}" for name, time in steps if time >= shortest_step
            ),
        ]


def gh(*arguments):
    command = ["gh", "api", *arguments]
    return subprocess.run(command, check=True, capture_output=True, text=True).stdout


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--repo", default="fabiobove-dr/bromax")
    parser.add_argument("run", nargs="+", type=int)
    arguments = parser.parse_args()
    print(*COLUMNS, sep="\t")
    for run_id in arguments.run:
        path = f"repos/{arguments.repo}/actions/runs/{run_id}"
        run = json.loads(gh(path))
        # one JSON object per line, also when the job list has several pages
        listing = gh("--paginate", f"{path}/jobs?per_page=100", "--jq", ".jobs[]")
        for row in rows(run, map(json.loads, listing.splitlines())):
            print(*row, sep="\t")


if __name__ == "__main__":
    main()
