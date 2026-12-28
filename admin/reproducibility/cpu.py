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
from itertools import zip_longest
import json
from pathlib import Path
import re
import shutil
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "admin/benchmarks"))
from paired import build_info, command, digest, selections  # noqa: E402
from check import MANIFEST, check_corpus, select_cases  # noqa: E402


def first_difference(executable, first, second, option):
    """Return where the text dumps of two output files first differ.

    gmx dump prints six digits, so a smaller difference is not found.
    """

    def dump(path):
        command = [str(executable), "-quiet", "dump", option, str(path)]
        text = subprocess.run(command, capture_output=True, text=True).stdout
        # The header of each frame names the file
        return text.replace(str(path), "").splitlines()

    lines = dump(first), dump(second)
    if not all(lines):
        return "gmx dump could not read one of the files"
    frame = ""
    for one, other in zip_longest(*lines, fillvalue="(end of file)"):
        if re.search(r"\bstep[=:]", one):
            frame = " ".join(one.split())
        if one != other:
            return f"{frame}: {one.strip()} against {other.strip()}"
    return "no difference in the six digits that gmx dump prints"


def divergence(folder, name, executable):
    """Describe where the outputs of a run first differ from the first run"""
    lines = [
        f"{extension}: "
        + first_difference(
            executable,
            folder / "first" / f"run.{extension}",
            folder / name / f"run.{extension}",
            option,
        )
        for extension, option in (("trr", "-f"), ("edr", "-e"))
    ]
    (folder / f"divergence-{name}.txt").write_text("\n".join(lines) + "\n")
    return "\n" + "\n".join(lines)


def compare_outputs(folder, executable=None):
    hashes = {}
    for name in ("first", "second", "restart"):
        hashes[name] = {}
        for extension in ("trr", "edr"):
            path = folder / name / f"run.{extension}"
            if path.stat().st_size == 0:
                raise ValueError(f"Empty scientific output: {path}")
            hashes[name][extension] = digest(path)
    for name, message in (
        ("second", "Repeated -reprod outputs differ"),
        ("restart", "Checkpoint/restart outputs differ"),
    ):
        if hashes["first"] != hashes[name]:
            where = divergence(folder, name, executable) if executable else ""
            raise ValueError(f"{message}: {folder}{where}")
    return hashes


def layouts(case):
    """Return (ranks, separate PME ranks, OpenMP threads) for each run layout.

    More than one rank runs with domain decomposition. A separate PME rank
    needs a case that uses PME.
    """
    result = [(1, 0, 1), (1, 0, 2), (2, 0, 1)]
    if "pme" in case["tags"]:
        result.append((4, 1, 1))
    return result


def mdrun_command(executable, tpr, ranks, pme_ranks, threads, launcher):
    """Return the mdrun command of a layout.

    With thread-MPI the launcher is empty and mdrun starts the ranks. An external
    MPI library gets them from its launcher, given as program and rank-count flag.
    """
    start = [*launcher, str(ranks)] if launcher else []
    own_ranks = [] if launcher else ["-ntmpi", str(ranks)]
    return [
        *start,
        str(executable),
        "mdrun",
        "-s",
        str(tpr),
        "-deffnm",
        "run",
        "-reprod",
        *own_ranks,
        "-npme",
        str(pme_ranks),
        "-ntomp",
        str(threads),
        "-nb",
        "cpu",
        "-pme",
        "cpu",
        "-bonded",
        "cpu",
        "-update",
        "cpu",
        "-pin",
        "off",
    ]


def configuration(case, layout):
    """Return the name of a case in a layout, which is also its output folder"""
    ranks, pme_ranks, threads = layout
    return f"{case['name']}-{ranks}ranks-{pme_ranks}pme-{threads}threads"


def prepare_case(case, source, executable, folder, seed, interval=10):
    """Write the run input of a case with 200 steps, output every interval steps.

    Return a function that runs a command in a folder and records it.
    """
    folder.mkdir()
    for filename in case["inputs"]:
        shutil.copy2(source / filename, folder / Path(filename).name)
    mdp = folder / "system.mdp"
    overrides = {
        "nsteps": 200,
        "nstxout": interval,
        "nstvout": interval,
        "nstfout": interval,
        "nstenergy": interval,
        "nstlog": interval,
        "ld-seed": seed,
        "gen-seed": seed,
    }
    lines = [
        line
        for line in mdp.read_text().splitlines()
        if line.split("=", 1)[0].strip().lower().replace("_", "-") not in overrides
    ]
    mdp.write_text(
        "\n".join(lines)
        + "\n"
        + "".join(f"{key} = {value}\n" for key, value in overrides.items())
    )

    def execute(args, cwd, log):
        with (folder / "commands.jsonl").open("a") as trace:
            trace.write(json.dumps({"args": args, "cwd": str(cwd)}) + "\n")
        command(args, cwd, log)

    execute(
        [
            str(executable),
            "grompp",
            "-f",
            "system.mdp",
            "-c",
            "system.gro",
            "-p",
            "system.top",
            "-o",
            "system.tpr",
            "-po",
            "mdout.mdp",
            "-pp",
            "processed.top",
        ],
        folder,
        folder / "grompp.log",
    )
    return execute


def run_case(
    case, source, executable, folder, seed, ranks, pme_ranks, threads, launcher=()
):
    execute = prepare_case(case, source, executable, folder, seed)
    args = mdrun_command(
        executable, folder / "system.tpr", ranks, pme_ranks, threads, launcher
    )
    for name in ("first", "second", "restart"):
        run = folder / name
        run.mkdir()
        execute(
            args + (["-nsteps", "100"] if name == "restart" else []),
            run,
            run / "console.log",
        )
        if name == "restart":
            execute(args + ["-cpi", "run.cpt", "-append"], run, run / "resume.log")
    return {
        "case": case["name"],
        "seed": seed,
        "ranks": ranks,
        "pme_ranks": pme_ranks,
        "threads": threads,
        "steps": 200,
        "checkpoint_step": 100,
        "tpr_sha256": digest(folder / "system.tpr"),
        "selected": selections((folder / "first/run.log").read_text()),
        "output_sha256": compare_outputs(folder, executable),
    }


def main():
    parser = argparse.ArgumentParser(
        description="CPU -reprod and restart bitwise checks"
    )
    parser.add_argument("--source", type=Path, default=ROOT)
    parser.add_argument("--build", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument(
        "--only", help="regex: run the configurations with a matching name"
    )
    args = parser.parse_args()
    source, build, output = (
        path.resolve() for path in (args.source, args.build, args.output)
    )
    output.mkdir(parents=True, exist_ok=False)
    report = {"status": "failed", "selection": args.only, "cases": []}
    expected = 0
    try:
        report["build"] = build_info(
            source, build, output, precisions=("mixed", "double"), external_mpi=True
        )
        manifest = json.loads((source / MANIFEST.relative_to(ROOT)).read_text())
        check_corpus(manifest, source)
        shutil.copy2(source / MANIFEST.relative_to(ROOT), output / "corpus.json")
        report["corpus_sha256"] = digest(output / "corpus.json")
        seed = manifest["seed_policy"]["validation_ld_seeds"][0]
        runs = [
            (case, layout)
            for case in select_cases(manifest, ["cpu"])
            for layout in layouts(case)
            if re.search(args.only or "", configuration(case, layout))
        ]
        expected = len(runs)
        if not runs:
            raise ValueError(f"No configuration matches: {args.only}")
        for case, (ranks, pme_ranks, threads) in runs:
            report["cases"].append(
                run_case(
                    case,
                    source,
                    report["build"]["executable"],
                    output / configuration(case, (ranks, pme_ranks, threads)),
                    seed,
                    ranks,
                    pme_ranks,
                    threads,
                    report["build"]["launcher"].get("command", ()),
                )
            )
        # A selection is for finding a failure; it is never a pass of the check
        report["status"] = "partial" if args.only else "passed"
    except Exception as error:
        report["error"] = str(error)
        raise
    finally:
        (output / "result.json").write_text(json.dumps(report, indent=2) + "\n")
        summary = (
            f"CPU repeat/restart bitwise checks: **{report['status']}**\n\n"
            f"Completed configurations: {len(report['cases'])}/{expected}. "
            "Each compares repeated and appended-restart TRR/EDR bytes.\n"
        )
        if args.only:
            summary += (
                f"\nOnly the configurations matching `{args.only}` were selected. "
                "This is not a pass of the check.\n"
            )
        if "error" in report:
            summary += f"\nError: {report['error']}\n"
        (output / "summary.md").write_text(summary)


if __name__ == "__main__":
    main()
