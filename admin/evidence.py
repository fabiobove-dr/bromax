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

"""Collect the reports of Bromax checks into one evidence file.

collect   reads the reports that the tools already write (CTest JUnit, CPU
          reproducibility, physical validation, paired timing) and writes one
          JSON file: a status for each check, its numbers with units and the
          hashes of the reports.
summary   prints that file as Markdown for a pull request.
validate  fails for a file that is malformed, inconsistent or made for
          another commit.

A check passes only if its report says so. A report that is missing or cannot
be read is "inconclusive"; a check that could not run is "not-run" and one that
does not apply to the change is "skip", both stated by the caller.
docs/dev-manual/bromax-evidence.md describes the file.
"""

import argparse
from collections import Counter
import hashlib
import json
from pathlib import Path
import re
import sys
import time
from xml.etree import ElementTree

SCHEMA = "bromax-evidence/1"
STATUSES = ("pass", "fail", "skip", "not-run", "inconclusive")
KINDS = ("deterministic", "statistical", "measurement", "unknown")
FIELDS = (
    "id",
    "kind",
    "status",
    "required",
    "reason",
    "source",
    "metrics",
    "artifacts",
)


def metric(name, value, unit, interval=None):
    record = {"id": name, "value": value, "unit": unit}
    if interval:
        record["interval"] = list(interval)
    return record


def ctest(path):
    """Return one check for the JUnit file that ctest --output-junit writes"""
    suite = ElementTree.parse(path).getroot()
    cases = suite.findall("testcase")
    failed = [
        case.get("name")
        for case in cases
        if case.get("status") == "fail" or case.find("failure") is not None
    ]
    other = [
        case.get("name") for case in cases if case.get("status") not in ("run", "fail")
    ]
    if failed:
        status, reason = "fail", "failed: " + ", ".join(failed)
    elif other or not cases:
        status, reason = "inconclusive", "not run: " + (", ".join(other) or "all")
    else:
        status, reason = "pass", ""
    metrics = [
        metric("ran", len(cases), "tests"),
        metric("time", float(suite.get("time", 0)), "s"),
    ]
    return [{"status": status, "reason": reason, "metrics": metrics}]


def reproducibility(path):
    """Return one check for the result.json of admin/reproducibility/cpu.py"""
    report = json.loads(Path(path).read_text())
    cases = len(report["cases"])
    if report["status"] == "passed" and cases:
        status, reason = "pass", ""
    elif report["status"] == "partial":
        status, reason = "inconclusive", f"only the selection {report['selection']}"
    else:
        status, reason = "fail", report.get("error", "no error recorded")
    return [
        {
            "status": status,
            "reason": reason,
            "source": report.get("build", {}).get("sha", ""),
            "equivalence": "bitwise",
            "metrics": [metric("compared", cases, "configurations")],
        }
    ]


def cuda(path):
    """Return one check for the result.json of admin/gpu/qualify.py"""
    report = json.loads(Path(path).read_text())
    status = {"passed": "pass", "failed": "fail"}.get(report["status"], "inconclusive")
    checks = report["checks"]
    count = Counter(check["status"] for check in checks.values())
    # Only a report in which every check has a good result can pass
    if status == "pass" and (not count["pass"] or set(count) - {"pass", "unsupported"}):
        status = "inconclusive"
    open_ = [
        f"{name} ({check['status']})"
        for name, check in checks.items()
        if check["status"] not in ("pass", "unsupported")
    ]
    reason = "; ".join(filter(None, [report.get("error", ""), ", ".join(open_)]))
    return [
        {
            "status": status,
            "reason": reason,
            "source": report.get("build", {}).get("sha", ""),
            "equivalence": "numerical",
            "metrics": [
                metric("passed", count["pass"], "checks"),
                metric("unsupported", count["unsupported"], "checks"),
            ],
        }
    ]


def physical(path):
    """Return one check for each test in a log of tests/physicalvalidation"""
    checks, system = [], ""
    for line in Path(path).read_text().splitlines():
        if found := re.match(r"Analyzing system (\S+)", line):
            system = found[1]
        elif found := re.match(r"\s+(\w+) (PASSED|FAILED)\s*(.*)", line):
            name = f"{system}/{found[1]}"
            again = re.escape(name) + r"(-\d+)?"
            same = sum(bool(re.fullmatch(again, check["id"])) for check in checks)
            checks.append(
                {
                    "id": name + (f"-{same + 1}" if same else ""),
                    # Only the integrator test compares with a fixed bound
                    "kind": (
                        "deterministic"
                        if found[1] == "IntegratorTest"
                        else "statistical"
                    ),
                    "status": "pass" if found[2] == "PASSED" else "fail",
                    "reason": found[3].strip("()"),
                }
            )
    if not checks:
        raise ValueError("no test result in the log")
    return checks


def paired(path):
    """Return one exploratory check for the results.json of the paired timing"""
    report = json.loads(Path(path).read_text())
    status = {"complete": "pass", "failed": "fail"}.get(
        report["status"], "inconclusive"
    )
    metrics = [
        metric(
            case["name"] + " candidate/baseline time",
            case["comparison"]["candidate_time_ratio"],
            "ratio",
            case["comparison"]["exploratory_95_percent_interval"],
        )
        for case in report["cases"]
        if "comparison" in case
    ]
    if status == "pass" and not metrics:
        status = "inconclusive"
    return [
        {
            "kind": "measurement",
            "status": status,
            "required": False,
            "reason": report.get("error", ""),
            "source": report.get("builds", {}).get("candidate", {}).get("sha", ""),
            "metrics": metrics,
        }
    ]


READERS = {
    "ctest": ctest,
    "reproducibility": reproducibility,
    "cuda": cuda,
    "physical": physical,
    "paired": paired,
}


def collect(source, reports, declared=(), parts=()):
    """Return the evidence for a commit.

    reports are (reader, label, path). declared are (id, status, reason) of
    checks without a report: those that could not run or do not apply. parts
    are evidence files of the same commit, for example one of each CI job.
    """
    base = {
        "kind": "deterministic",
        "required": True,
        "reason": "",
        "source": "",
        "metrics": [],
        "artifacts": [],
    }
    checks = []
    for reader, label, path in reports:
        name, artifacts = f"{reader}/{label}", []
        try:
            data = Path(path).read_bytes()
            artifacts = [
                {
                    "path": str(path),
                    "sha256": hashlib.sha256(data).hexdigest(),
                    "bytes": len(data),
                }
            ]
            found = READERS[reader](path)
        except Exception as error:  # whatever is wrong with a report, it is no pass
            reason = f"unreadable report: {error!r}"
            found = [{"kind": "unknown", "status": "inconclusive", "reason": reason}]
        for check in found:
            part = check.pop("id", "")
            check["id"] = name + (f"/{part}" if part else "")
            checks.append({**base, **check, "artifacts": artifacts})
    for name, status, reason in declared:
        stated = {"id": name, "kind": "unknown", "status": status, "reason": reason}
        checks.append({**base, **stated})
    for path in parts:
        try:
            part = json.loads(Path(path).read_text())
            if errors := validate(part, source):
                raise ValueError("; ".join(errors))
            checks += part["checks"]
        except Exception as error:  # an evidence file that cannot be used is no pass
            name, reason = f"evidence/{Path(path).name}", f"unusable evidence: {error}"
            stated = {"id": name, "kind": "unknown", "status": "inconclusive"}
            checks.append({**base, **stated, "reason": reason})
    created = time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime())
    return {"schema": SCHEMA, "source": source, "created": created, "checks": checks}


def validate(evidence, head=None):
    """Return what is wrong with an evidence file, as a list of sentences"""
    version = re.fullmatch(r"bromax-evidence/(\d+)", str(evidence.get("schema")))
    if not version:
        return ["not a Bromax evidence file"]
    if int(version[1]) > int(SCHEMA.split("/")[1]):
        return [f"written with the newer schema {evidence['schema']}"]
    source = str(evidence.get("source"))
    errors = []
    if not re.fullmatch(r"[0-9a-f]{40}", source):
        errors.append("source is not a full commit SHA")
    if head and not source.startswith(head):
        errors.append(f"stale: made for {source}, not for {head}")
    if not evidence.get("checks"):
        errors.append("no checks")
    seen = set()
    for check in evidence.get("checks", []):
        name = check.get("id", "a check without id")
        missing = [field for field in FIELDS if field not in check]
        if missing:
            errors.append(f"{name}: missing {', '.join(missing)}")
            continue
        if name in seen:
            errors.append(f"{name}: duplicate id")
        seen.add(name)
        if check["status"] not in STATUSES:
            errors.append(f"{name}: unknown status {check['status']}")
        if check["kind"] not in KINDS:
            errors.append(f"{name}: unknown kind {check['kind']}")
        if check["source"] and check["source"] != source:
            errors.append(f"{name}: its report is for {check['source']}")
        for number in check["metrics"]:
            if not number.get("unit"):
                errors.append(f"{name}: {number.get('id')} has no unit")
        for artifact in check["artifacts"]:
            path = Path(artifact["path"])
            if (
                path.is_file()
                and hashlib.sha256(path.read_bytes()).hexdigest() != artifact["sha256"]
            ):
                errors.append(f"{name}: {path} changed after it was collected")
    return errors


def summary(evidence):
    """Return the evidence as Markdown"""
    checks = evidence["checks"]
    required = [check for check in checks if check["required"]]
    open_ = [check for check in required if check["status"] != "pass"]
    lines = [
        f"### Evidence for `{evidence['source'][:10]}`",
        "",
        f"Required checks that pass: {len(required) - len(open_)} of {len(required)}.",
    ]
    if open_:
        names = ", ".join(f"`{check['id']}` ({check['status']})" for check in open_)
        lines.append(f"Not passing: {names}.")
    lines += ["", "| Check | Required | Status | Detail |", "| --- | --- | --- | --- |"]
    for check in checks:
        status = check["status"]
        if check["kind"] == "statistical" and status == "fail":
            status = "fail (statistical test, not a confirmed numerical defect)"
        if check["kind"] == "measurement" and status == "pass":
            status = "measured (exploratory, no performance claim)"
        numbers = []
        for number in check["metrics"]:
            text = f"{number['id']} {number['value']:g} {number['unit']}"
            if "interval" in number:
                text += " ({:g} to {:g})".format(*number["interval"])
            numbers.append(text)
        # A reason can be the tail of a log
        reason = " ".join(check["reason"].split())[:300].replace("|", "\\|")
        detail = "; ".join(filter(None, [reason, *numbers]))
        need = "yes" if check["required"] else "no"
        lines.append(f"| `{check['id']}` | {need} | {status} | {detail} |")
    # Jobs of one run write their reports to the same paths
    reports = {
        (artifact["path"], artifact["sha256"]): artifact["bytes"]
        for check in checks
        for artifact in check["artifacts"]
    }
    lines += [
        "",
        f"Reports read: {len(reports)}, {sum(reports.values())} bytes in all. "
        "Their SHA256 are in the evidence file.",
    ]
    return "\n".join(lines) + "\n"


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    commands = parser.add_subparsers(dest="command", required=True)
    collecting = commands.add_parser("collect", help="write an evidence file")
    collecting.add_argument("--source", required=True, help="the checked commit")
    collecting.add_argument("--output", type=Path, required=True)
    for reader in READERS:
        collecting.add_argument(
            f"--{reader}", action="append", default=[], metavar="LABEL=FILE"
        )
    for status in ("not-run", "skip"):
        collecting.add_argument(
            f"--{status}", action="append", default=[], metavar="ID=REASON"
        )
    collecting.add_argument(
        "--evidence", action="append", default=[], help="include its checks"
    )
    for name in ("summary", "validate"):
        reading = commands.add_parser(name)
        reading.add_argument("evidence", type=Path)
        reading.add_argument("--commit", help="fail unless the evidence is for it")
    args = parser.parse_args(argv)

    if args.command == "collect":
        states = {"not-run": args.not_run, "skip": args.skip}
        given = [value for reader in READERS for value in getattr(args, reader)]
        if not all("=" in value for value in given + args.not_run + args.skip):
            parser.error("give a report as LABEL=FILE and a check as ID=REASON")
        reports = [
            (reader, *value.split("=", 1))
            for reader in READERS
            for value in getattr(args, reader)
        ]
        declared = [
            (name, status, reason)
            for status, values in states.items()
            for name, reason in (value.split("=", 1) for value in values)
        ]
        evidence = collect(args.source, reports, declared, args.evidence)
        args.output.write_text(json.dumps(evidence, indent=1) + "\n")
    else:
        try:
            evidence = json.loads(args.evidence.read_text())
        except (OSError, ValueError) as error:
            evidence = {"schema": f"unreadable: {error}"}
    errors = validate(evidence, getattr(args, "commit", None))
    for error in errors:
        print(f"evidence: {error}", file=sys.stderr)
    if args.command == "summary" and not errors:
        print(summary(evidence), end="")
    return 1 if errors else 0


if __name__ == "__main__":
    sys.exit(main())
