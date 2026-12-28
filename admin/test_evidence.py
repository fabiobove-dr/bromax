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
import io
import json
from contextlib import redirect_stderr, redirect_stdout
from pathlib import Path
import tempfile
import unittest

import evidence

SHA = "a" * 40
JUNIT = '<testsuite time="41">{}</testsuite>'
RAN = '<testcase name="{}" status="run"/>'
FAILED = '<testcase name="{}" status="fail"><failure message="Failed"/></testcase>'
LOG = "Analyzing system water\n    IntegratorTest {}\n    EnsembleTest {}\n"


def timing(status):
    comparison = {
        "candidate_time_ratio": 0.98,
        "exploratory_95_percent_interval": [0.97, 1.01],
        "outcome": "inconclusive",
    }
    return {
        "status": status,
        "builds": {"candidate": {"sha": SHA}},
        "cases": [{"name": "water", "comparison": comparison}],
    }


def gpu(status, *results):
    checks = {f"case-{i}": {"status": result} for i, result in enumerate(results)}
    return {"status": status, "build": {"sha": SHA}, "checks": checks}


class EvidenceTests(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)

    def write(self, name, content):
        text = content if isinstance(content, str) else json.dumps(content)
        (self.root / name).write_text(text)
        return str(self.root / name)

    def run_tool(self, *arguments):
        out, err = io.StringIO(), io.StringIO()
        with redirect_stdout(out), redirect_stderr(err):
            code = evidence.main([str(argument) for argument in arguments])
        return code, out.getvalue(), err.getvalue()

    def test_only_a_report_that_says_so_passes(self):
        build = {"sha": SHA}
        reports = {
            "--ctest": {
                "good": JUNIT.format(RAN.format("a") + RAN.format("b")),
                "bad": JUNIT.format(RAN.format("a") + FAILED.format("complex/argon")),
                "partly": JUNIT.format('<testcase name="c" status="notrun"/>'),
                "empty": JUNIT.format(""),
                "broken": "<testsuite>",
            },
            "--reproducibility": {
                "good": {"status": "passed", "cases": [{}, {}], "build": build},
                "none": {"status": "passed", "cases": [], "build": build},
                "bad": {"status": "failed", "cases": [{}], "error": "Outputs differ"},
                "part": {"status": "partial", "selection": "argon", "cases": [{}]},
                "broken": "{",
            },
            "--cuda": {
                "good": gpu("passed", "pass", "unsupported"),
                "bad": gpu("failed", "pass", "fail"),
                "absent": gpu("incomplete", "not-run"),
                "wrong": gpu("passed", "pass", "not-run"),
            },
            "--physical": {
                "good": LOG.format("PASSED (max deviation = 0.042)", "PASSED (ok)"),
                "bad": LOG.format("PASSED (fine)", "FAILED (3.4 quantiles off)"),
                "cut": "Preparing run files for systems... [1/1] -- done.\n",
            },
            "--paired": {
                "good": timing("complete"),
                "bad": timing("failed"),
                "cut": timing("incomplete"),
                "empty": {"status": "complete", "cases": []},
            },
        }
        arguments = ["--ctest", f"gone={self.root}/no-such-file.xml"]
        for option, cases in reports.items():
            for label, content in cases.items():
                path = self.write(f"{option[2:]}-{label}", content)
                arguments += [option, f"{label}={path}"]
        arguments += ["--not-run", "cuda/qualification=no GPU on the hosted runners"]
        arguments += ["--skip", "docs/build=no documentation changed"]
        output = self.root / "evidence.json"
        code, _, errors = self.run_tool(
            "collect", "--source", SHA, "--output", output, *arguments
        )
        self.assertEqual((code, errors), (0, ""))

        checks = {
            check["id"]: check for check in json.loads(output.read_text())["checks"]
        }
        passing = {name for name, check in checks.items() if check["status"] == "pass"}
        expected = {
            "ctest/good",
            "reproducibility/good",
            "cuda/good",
            "physical/good/water/IntegratorTest",
            "physical/good/water/EnsembleTest",
            "physical/bad/water/IntegratorTest",
            "paired/good",
        }
        self.assertEqual(passing, expected)
        statuses = {name: check["status"] for name, check in checks.items()}
        for name, status in {
            "ctest/bad": "fail",
            "ctest/partly": "inconclusive",
            "ctest/empty": "inconclusive",
            "ctest/broken": "inconclusive",
            "ctest/gone": "inconclusive",
            "reproducibility/none": "fail",
            "reproducibility/bad": "fail",
            "reproducibility/part": "inconclusive",
            "reproducibility/broken": "inconclusive",
            "physical/bad/water/EnsembleTest": "fail",
            "physical/cut": "inconclusive",
            "cuda/bad": "fail",
            "cuda/absent": "inconclusive",
            "cuda/wrong": "inconclusive",
            "paired/bad": "fail",
            "paired/cut": "inconclusive",
            "paired/empty": "inconclusive",
            "cuda/qualification": "not-run",
            "docs/build": "skip",
        }.items():
            self.assertEqual(statuses[name], status, name)
        self.assertEqual(len(checks), len(expected) + 19)
        self.assertIn("complex/argon", checks["ctest/bad"]["reason"])
        self.assertFalse(checks["paired/good"]["required"])
        self.assertEqual(
            checks["physical/bad/water/EnsembleTest"]["kind"], "statistical"
        )

        code, text, errors = self.run_tool("summary", output, "--commit", SHA)
        self.assertEqual((code, errors), (0, ""))
        self.assertIn("Required checks that pass: 6 of 22.", text)
        self.assertIn("`cuda/qualification` (not-run)", text)
        self.assertIn("not a confirmed numerical defect", text)
        self.assertIn("| measured (exploratory, no performance claim) |", text)
        self.assertIn("water candidate/baseline time 0.98 ratio (0.97 to 1.01)", text)
        rows = [line for line in text.splitlines() if line.startswith("| `")]
        self.assertEqual(len(rows), len(checks))
        self.assertEqual(sum("| pass |" in row for row in rows), 6)
        self.assertIn("| `ctest/good` | yes | pass | ran 2 tests; time 41 s |", rows)
        self.assertIn("Reports read: 21,", text)

    def test_validation_names_what_is_wrong(self):
        report = self.write("junit.xml", JUNIT.format(RAN.format("a")))
        good = evidence.collect(SHA, [("ctest", "gcc", report)])
        good["checks"][0]["metrics"][0]["note"] = "a field of a later version"
        self.assertEqual(evidence.validate(good, head=SHA[:10]), [])

        def wrong(change, head=None):
            changed = copy.deepcopy(good)
            change(changed)
            return " / ".join(evidence.validate(changed, head))

        check = good["checks"][0]
        self.assertIn("stale", wrong(lambda e: None, head="b" * 40))
        self.assertIn("duplicate id", wrong(lambda e: e["checks"].append(check)))
        self.assertIn("missing status", wrong(lambda e: e["checks"][0].pop("status")))
        self.assertIn(
            "unknown status", wrong(lambda e: e["checks"][0].update(status="ok"))
        )
        self.assertIn(
            "has no unit", wrong(lambda e: e["checks"][0]["metrics"][0].pop("unit"))
        )
        self.assertIn(
            "its report is for", wrong(lambda e: e["checks"][0].update(source="c" * 40))
        )
        self.assertIn("not a full commit", wrong(lambda e: e.update(source="main")))
        self.assertIn("no checks", wrong(lambda e: e.update(checks=[])))
        self.assertIn(
            "newer schema", wrong(lambda e: e.update(schema="bromax-evidence/2"))
        )
        self.assertIn("not a Bromax", wrong(lambda e: e.pop("schema")))
        Path(report).write_text(JUNIT.format(RAN.format("b")))
        self.assertIn("changed after it was collected", wrong(lambda e: None))

        other = self.write("other.xml", JUNIT.format(RAN.format("a")))
        usable = self.write(
            "usable.json", evidence.collect(SHA, [("ctest", "b", other)])
        )
        stale = self.write("stale.json", evidence.collect("b" * 40, []))
        merged = evidence.collect(SHA, [], parts=[usable, stale, "gone.json"])
        self.assertEqual(
            [(check["id"], check["status"]) for check in merged["checks"]],
            [
                ("ctest/b", "pass"),
                ("evidence/stale.json", "inconclusive"),
                ("evidence/gone.json", "inconclusive"),
            ],
        )
        self.assertEqual(evidence.validate(merged), [])
        same_path = copy.deepcopy(merged["checks"][0])
        same_path["id"], same_path["artifacts"][0]["sha256"] = "ctest/c", "0" * 64
        merged["checks"].append(same_path)
        self.assertIn("Reports read: 2,", evidence.summary(merged))

        broken = self.write("broken.json", "{")
        code, text, errors = self.run_tool("summary", broken)
        self.assertEqual((code, text), (1, ""))
        self.assertIn("not a Bromax evidence file", errors)


if __name__ == "__main__":
    unittest.main()
