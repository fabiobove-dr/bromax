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

"""Qualify a CUDA build on the GPU of this machine.

For each case of the canonical corpus and each way to place its work on the GPU:

forces    forces, energies and virial of step 0 against the CPU
path      200 steps on the GPU, twice and once restarted at step 100; the energies
          along each path against a CPU evaluation of the same configurations
sanitizer 20 steps under four tools of Compute Sanitizer

and the GPU tests of the build, with a device required. The log of each run has to
state that the work was on the GPU. Use a reviewed commit only: the check runs the
code of the build on this machine.
"""

import argparse
from concurrent.futures import ThreadPoolExecutor
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import time

ROOT = Path(__file__).resolve().parents[2]
for folder in ("admin", "admin/benchmarks", "admin/reproducibility"):
    sys.path.insert(0, str(ROOT / folder))
from cpu import MANIFEST, prepare_case  # noqa: E402
from evidence import ctest  # noqa: E402
from paired import build_info, check_corpus, digest, select_cases  # noqa: E402

# The tolerances that FreeEnergyReferenceTest has for results of a CPU or a GPU:
# relative to the value, or to 100 kJ/mol(/nm) when that is larger
FORCE_TOLERANCE = 5e-4
ENERGY_TOLERANCE = 5e-5
MAGNITUDE = 100.0

CPU = {"nb": "cpu", "pme": "cpu", "bonded": "cpu", "update": "cpu"}
NONBONDED = {**CPU, "nb": "gpu"}
# How the work of each case is placed. "refused" is text of the message with which
# mdrun has to refuse a placement that the case cannot have.
PLACEMENTS = {
    "int_water_md_none_pme_pme": {
        "nonbonded": NONBONDED,
        "pme": {**NONBONDED, "pme": "gpu", "refused": "Lennard-Jones PME"},
        "update": {**NONBONDED, "bonded": "gpu", "update": "gpu"},
    },
    "ens_water_md_settle_pme_vr": {
        "nonbonded": NONBONDED,
        "pme": {**NONBONDED, "pme": "gpu"},
        "resident": {**NONBONDED, "pme": "gpu", "update": "gpu"},
        "graph": {**NONBONDED, "pme": "gpu", "update": "gpu", "graph": True},
    },
    "ens_argon_md_pme_vr_cr": {
        "nonbonded": NONBONDED,
        "pme": {**NONBONDED, "pme": "gpu", "refused": "do not use PME"},
        "update": {**NONBONDED, "update": "gpu"},
    },
}
SANITIZED = {
    "int_water_md_none_pme_pme": "update",
    "ens_water_md_settle_pme_vr": "resident",
    "ens_argon_md_pme_vr_cr": "update",
}
TOOLS = {
    "memcheck": ["--leak-check", "full"],
    "initcheck": [],
    "synccheck": [],
    "racecheck": [],
}


def device():
    """Return the GPU and driver that nvidia-smi reports, or nothing without a GPU"""
    fields = "name,driver_version,memory.total,pstate"
    try:
        listing = subprocess.run(
            ["nvidia-smi", f"--query-gpu={fields}", "--format=csv,noheader"],
            capture_output=True,
            text=True,
        )
    except FileNotFoundError:
        return []
    return listing.stdout.strip().splitlines() if listing.returncode == 0 else []


def misplaced(placement, log):
    """Return what the log of a run does not confirm about the placement"""
    expected = {
        "nb": r"^PP tasks will do .* interactions on the GPU$",
        "bonded": r"^PP tasks will do .*bonded interactions on the GPU$",
        "pme": r"^PME tasks will do all aspects on the GPU$",
        "update": r"^PP task will update and constrain coordinates on the GPU$",
        "graph": r"^ MD Graph +\d+ +\d+ +[1-9]",
    }
    return [
        name
        for name, line in expected.items()
        if (placement.get(name) in ("gpu", True)) != bool(re.search(line, log, re.M))
        # The time table names the graph only when there was one
    ]


def dump(executable, path, option):
    """Return the frames of an output file: vectors by atom and named energies"""
    text = subprocess.run(
        [str(executable), "-quiet", "dump", option, str(path)],
        capture_output=True,
        text=True,
        check=True,
    ).stdout
    frames = []
    for line in text.splitlines():
        if re.search(r"\bstep[=:]", line):
            frames.append({})
        elif not frames:
            continue
        elif found := re.match(r"\s+f\[\s*\d+\]=\{(.*)\}", line):
            forces = frames[-1].setdefault("forces", [])
            forces += [float(value) for value in found[1].split(",")]
        # Not the step counts above the energies, their names end with a colon
        elif found := re.match(r"\s*(\S[^:]*?)\s{2,}(\S+)(\s+\S+){0,2}\s*$", line):
            if option == "-e":
                try:
                    frames[-1][found[1]] = float(found[2])
                except ValueError:
                    pass
    if not frames or not all(frames):
        raise ValueError(f"No results in {path}")
    return frames


def worst(values):
    """Return the largest value, or NaN if there is one: max() can pass over it"""
    values = list(values)
    return float("nan") if any(x != x for x in values) else max(values)


def deviation(reference, values, magnitude=MAGNITUDE):
    """Return the largest difference relative to the value or to the magnitude"""
    if len(reference) != len(values):
        raise ValueError(f"{len(values)} values for {len(reference)}")
    return worst(abs(a - b) / max(magnitude, abs(a)) for a, b in zip(reference, values))


def compare_step(reference, frame):
    """Return the deviations of forces, energies and virial of one step"""
    virial = [name for name in reference if name.startswith("Vir-")]
    energies = ["Potential", "LJ (SR)", "Coulomb (SR)", "Coul. recip.", "LJ recip."]
    energies = [name for name in energies if name in reference]
    # Off-diagonal elements cancel to values near zero
    scale = max(abs(reference[name]) for name in virial)
    return {
        "forces": deviation(reference["forces"], frame["forces"]),
        "energies": deviation(
            [reference[name] for name in energies], [frame[name] for name in energies]
        ),
        "virial": deviation(
            [reference[name] for name in virial],
            [frame[name] for name in virial],
            scale,
        ),
    }


def beyond(deviations):
    """Return the names of the deviations that are not within their tolerance"""
    return [
        name
        for name, value in deviations.items()
        if not value <= (FORCE_TOLERANCE if name == "forces" else ENERGY_TOLERANCE)
    ]


def classify(tool, exit_code, log):
    """Return status and reason of a run under a tool of Compute Sanitizer"""
    if "========= COMPUTE-SANITIZER" not in log:
        return "fail", "the tool did not start"
    summary = re.findall(r"^=+ (?:ERROR|RACECHECK) SUMMARY: (.*)$", log, re.M)
    if exit_code == 0 and summary:
        return "pass", ""
    reports = re.split(r"^=+ (?=Leaked )", log, flags=re.M)[1:]
    # cuFFT keeps one allocation until the context is reset, also without Bromax (#44)
    if (
        tool == "memcheck"
        and summary == ["1 error"]
        and len(reports) == 1
        and "in libcufft.so" in reports[0]
    ):
        return "pass", "known cuFFT report: " + reports[0].splitlines()[0]
    first = re.search(r"^=+ ((?!COMPUTE-SANITIZER)\S.*)$", log, re.M)
    return "fail", first[1] if first else f"exit code {exit_code}"


class Case:
    """The runs of one corpus case"""

    def __init__(self, case, args, build, seed):
        self.name = case["name"]
        self.folder = args.output / self.name
        self.executable = build["executable"]
        self.sanitizer = args.sanitizer
        self.execute = prepare_case(
            case, args.source, self.executable, self.folder, seed, interval=50
        )
        self.reference = self.step("cpu", CPU)

    def mdrun(self, name, placement, *options, prefix=(), check=True):
        """Run mdrun in a new folder and return the folder"""
        run = self.folder / name
        run.mkdir(exist_ok="-cpi" in options)
        command = [*prefix, self.executable, "mdrun", "-s", "../system.tpr"]
        command += ["-deffnm", "run", "-ntmpi", "1", "-ntomp", "2", "-pin", "off"]
        command += ["-notunepme"]
        for part in ("nb", "pme", "bonded", "update"):
            command += [f"-{part}", placement[part]]
        # check_environment() has refused every other variable that mdrun reads
        environment = [] if not placement.get("graph") else ["env", "GMX_CUDA_GRAPH=1"]
        command = [str(part) for part in [*environment, *command, *options]]
        if check:
            self.execute(command, run, run / "console.log")
            if wrong := misplaced(placement, (run / "run.log").read_text()):
                raise ValueError(f"the log does not confirm: {', '.join(wrong)}")
            return run
        with (run / "console.log").open("w") as log:
            done = subprocess.run(
                command, cwd=run, stdout=log, stderr=subprocess.STDOUT
            )
        return done.returncode, (run / "console.log").read_text()

    def frames(self, run):
        """Return the frames of the trajectory with the energies of the same step"""
        forces = dump(self.executable, run / "run.trr", "-f")
        energies = dump(self.executable, run / "run.edr", "-e")
        if len(forces) != len(energies):
            raise ValueError(f"{len(forces)} and {len(energies)} frames in {run}")
        return [{**one, **other} for one, other in zip(energies, forces)]

    def step(self, name, placement):
        return self.frames(self.mdrun(name, placement, "-nsteps", "0"))[0]

    def forces(self, name, placement):
        if text := placement.get("refused"):
            code, log = self.mdrun(name, placement, "-nsteps", "0", check=False)
            if code and text in " ".join(log.split()):
                return {"status": "unsupported", "reason": text}
            return {"status": "fail", "reason": f"not refused with: {text}"}
        found = compare_step(self.reference, self.step(name, placement))
        return self.verdict(found)

    def verdict(self, found, **facts):
        wrong = beyond(found)
        return {
            "status": "fail" if wrong else "pass",
            "reason": f"beyond tolerance: {', '.join(wrong)}" if wrong else "",
            "deviations": found,
            **facts,
        }

    def path(self, name, placement):
        if placement.get("refused"):
            return {"status": "unsupported", "reason": placement["refused"]}
        first = self.mdrun(f"{name}-first", placement)
        second = self.mdrun(f"{name}-second", placement)
        restart = self.mdrun(f"{name}-restart", placement, "-nsteps", "100")
        self.mdrun(restart.name, placement, "-cpi", "run.cpt", "-append")
        found, frames = {}, []
        for run in (first, second, restart):
            path = self.frames(run)
            frames.append(len(path))
            again = self.mdrun(f"{run.name}-cpu", CPU, "-rerun", run / "run.trr")
            energies = dump(self.executable, again / "run.edr", "-e")
            if len(energies) != len(path):
                raise ValueError(f"{len(energies)} evaluations of {len(path)} frames")
            # A rerun has the potential energy terms, not pressure or kinetic energy
            found[run.name] = worst(
                deviation(
                    [frame[term] for term in frame], [own[term] for term in frame]
                )
                for own, frame in zip(path, energies)
            )
        if frames != [5, 5, 5]:
            raise ValueError(f"Expected 5 frames in each run, found {frames}")
        hashes = [
            [digest(run / f"run.{kind}") for kind in ("trr", "edr")]
            for run in (first, second, restart)
        ]
        # Recorded, not required: mdrun refuses -reprod with nonbonded work on a GPU
        return self.verdict(
            found,
            repeat_identical=hashes[0] == hashes[1],
            restart_identical=hashes[0] == hashes[2],
        )

    def sanitize(self, tool):
        if not self.sanitizer:
            return {"status": "not-run", "reason": "no compute-sanitizer"}
        placement = PLACEMENTS[self.name][SANITIZED[self.name]]
        prefix = [self.sanitizer, "--tool", tool, *TOOLS[tool]]
        prefix += ["--error-exitcode", "77", "--target-processes", "all"]
        code, log = self.mdrun(
            tool, placement, "-nsteps", "20", prefix=prefix, check=False
        )
        status, reason = classify(tool, code, log)
        if status == "pass":
            text = (self.folder / tool / "run.log").read_text()
            if wrong := misplaced(placement, text):
                status, reason = "fail", f"the log does not confirm: {wrong}"
            elif "Finished mdrun" not in text:
                status, reason = "fail", "mdrun did not finish"
        return {"status": status, "reason": reason}


def gpu_tests(build, output):
    """Run the GPU tests of the build and count what ran in them"""
    environment = {**os.environ, "GMX_TEST_REQUIRED_NUMBER_OF_DEVICES": "1"}
    environment.pop("OMP_NUM_THREADS", None)
    junit = output / "gpu-tests.xml"
    start = time.time()
    with (output / "gpu-tests.log").open("w") as log:
        done = subprocess.run(
            ["ctest", "--output-on-failure", "--no-tests=error"]
            + ["-L", "QuickGpuTest|SlowGpuTest", "--output-junit", str(junit)],
            cwd=build,
            stdout=log,
            stderr=subprocess.STDOUT,
            env=environment,
        )
    result = ctest(junit)[0]
    if done.returncode and result["status"] == "pass":
        result.update(status="fail", reason=f"ctest exit code {done.returncode}")
    ran = skipped = 0
    for path in (build / "Testing/Temporary").glob("*.xml"):
        if path.stat().st_mtime >= start:
            text = path.read_text()
            cases = len(re.findall(r"<testcase ", text))
            none = len(re.findall(r'<testcase [^>]*result="skipped"', text))
            ran, skipped = ran + cases - none, skipped + none
    return {
        "status": result["status"],
        "reason": result["reason"],
        "programs": result["metrics"][0]["value"],
        "cases_run": ran,
        "cases_skipped": skipped,
    }


def attempt(check, *arguments):
    """Return the result of a check; whatever goes wrong in it is a failure"""
    start = time.time()
    try:
        result = check(*arguments)
    except Exception as error:
        result = {"status": "fail", "reason": f"{type(error).__name__}: {error}"}
    return {**result, "seconds": round(time.time() - start, 1)}


def overall(checks):
    """Return the status of all checks: passed needs every one of them"""
    states = {check["status"] for check in checks.values()}
    if "fail" in states or not states:
        return "failed"
    return "incomplete" if states - {"pass", "unsupported"} else "passed"


def summarize(report):
    lines = [
        f"CUDA qualification: **{report['status']}**",
        "",
        f"Device: {'; '.join(report['device']) or 'none'}",
        "",
        "| Check | Status | Detail |",
        "| --- | --- | --- |",
    ]
    for name, check in report["checks"].items():
        detail = [check.get("reason", "")]
        detail += [f"{k} {v:.1e}" for k, v in check.get("deviations", {}).items()]
        for fact in ("repeat_identical", "restart_identical"):
            if fact in check:
                detail.append(f"{fact.replace('_', ' ')}: {check[fact]}")
        if "programs" in check:
            detail.append(
                f"{check['programs']} programs, {check['cases_run']} cases run, "
                f"{check['cases_skipped']} skipped"
            )
        text = "; ".join(filter(None, detail)).replace("|", "\\|")
        lines.append(f"| `{name}` | {check['status']} | {text} |")
    if "error" in report:
        lines += ["", f"Error: {report['error']}"]
    return "\n".join(lines) + "\n"


def planned():
    """Return the names of all checks"""
    names = ["gpu-tests"]
    for case, placements in PLACEMENTS.items():
        for name in placements:
            # A step with output never runs as a graph
            names += [] if name == "graph" else [f"{case}/{name}/forces"]
            names += [f"{case}/{name}/path"]
        names += [f"{case}/{SANITIZED[case]}/{tool}" for tool in TOOLS]
    return names


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--build", type=Path, required=True)
    parser.add_argument("--source", type=Path, default=ROOT)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--sanitizer", default=shutil.which("compute-sanitizer"))
    parser.add_argument("--jobs", type=int, default=3, help="runs at the same time")
    parser.add_argument("--no-tests", action="store_true", help="leave out gpu-tests")
    parser.add_argument(
        "--image", default="", help="id of the container image, recorded"
    )
    args = parser.parse_args(argv)
    args.build, args.source = args.build.resolve(), args.source.resolve()
    args.output = args.output.resolve()
    args.output.mkdir(parents=True, exist_ok=False)
    # A check without a result stays "not-run"
    checks = {name: {"status": "not-run", "reason": ""} for name in planned()}
    report = {
        "status": "failed",
        "device": device(),
        "image": args.image,
        "command": sys.argv,
        "checks": checks,
    }
    start = time.time()
    try:
        if not report["device"]:
            for check in checks.values():
                check["reason"] = "no NVIDIA GPU"
            report["status"] = "incomplete"
            return 1
        report["build"] = build = build_info(
            args.source, args.build, args.output, gpu="CUDA"
        )
        manifest = json.loads((args.source / MANIFEST.relative_to(ROOT)).read_text())
        check_corpus(manifest, args.source)
        seed = manifest["seed_policy"]["validation_ld_seeds"][0]
        cases = {case["name"]: case for case in select_cases(manifest, ["cpu"])}
        if set(cases) != set(PLACEMENTS):
            raise ValueError("The corpus and the placements name different cases")
        if args.no_tests:
            checks["gpu-tests"]["reason"] = "left out"
        else:
            checks["gpu-tests"] = attempt(gpu_tests, args.build, args.output)
        with ThreadPoolExecutor(args.jobs) as pool:
            work = {}
            for name, case in cases.items():
                runs = Case(case, args, build, seed)
                for label, placement in PLACEMENTS[name].items():
                    key = f"{name}/{label}"
                    if f"{key}/forces" in checks:
                        work[f"{key}/forces"] = pool.submit(
                            attempt, runs.forces, label, placement
                        )
                    work[f"{key}/path"] = pool.submit(
                        attempt, runs.path, label, placement
                    )
                for tool in TOOLS:
                    work[f"{name}/{SANITIZED[name]}/{tool}"] = pool.submit(
                        attempt, runs.sanitize, tool
                    )
            for key, future in work.items():
                checks[key] = future.result()
        report["status"] = overall(checks)
    except Exception as error:
        report["error"] = f"{type(error).__name__}: {error}"
    finally:
        report["seconds"] = round(time.time() - start, 1)
        text = json.dumps(report, indent=1)
        (args.output / "result.json").write_text(text + "\n")
        (args.output / "summary.md").write_text(summarize(report))
        print(summarize(report), end="")
    return 0 if report["status"] == "passed" else 1


if __name__ == "__main__":
    sys.exit(main())
