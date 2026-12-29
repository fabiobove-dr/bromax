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
import hashlib
import json
import math
import os
from pathlib import Path
import platform
import re
import shutil
import statistics
import subprocess
import sys
import time

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tests/corpus"))
from check import MANIFEST, check_corpus, select_cases  # noqa: E402

# Environment that can change the libraries, kernels or threading of a run
OVERRIDES = re.compile(r"(GMX|LD_|OMP_|GOMP_|KMP_)")
# Not refused, because a CPU thread-MPI run does not read them; their values are
# recorded. Of the other variables only the names are, they can hold secrets.
RECORDED = re.compile(r"(PATH$|OMPI_|I_MPI_|MPICH_|CUDA_|MKL_|OPENBLAS_)")
# Directories whose untracked files can end up in a build or its inputs
BUILD_INPUTS = ["src", "cmake", "api", "share"]
# Reported by `gmx --version`; both builds of a pair have to agree on these
COMPARABLE = [
    "C compiler",
    "C++ compiler",
    "C compiler flags",
    "C++ compiler flags",
    "SIMD instructions",
    "CPU FFT library",
    "MPI library",
    "Precision",
    "OpenMP support",
    "Memory model",
    "GPU support",
]


def cache(build, name):
    """Return the value of an entry of the CMake cache of a build, or nothing"""
    text = (build / "CMakeCache.txt").read_text()
    match = re.search(rf"^{name}:\w+=(.*)$", text, re.M)
    return match[1] if match else ""


def enabled(build, name):
    return cache(build, name).upper() in ("ON", "TRUE", "YES", "1")


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def command(args, cwd, log, extra=None):
    environment = {**os.environ, **(extra or {})}
    environment.pop("OMP_NUM_THREADS", None)
    with log.open("w") as output:
        subprocess.run(
            args,
            cwd=cwd,
            stdout=output,
            stderr=subprocess.STDOUT,
            check=True,
            env=environment,
        )


def performance(text):
    match = re.search(r"^Performance:\s+([\d.]+)\s+[\d.]+\s+([\d.]+)", text, re.M)
    if not match:
        raise ValueError("Missing GROMACS ns/day and ms/step counters")
    ns_day, ms_step = map(float, match.groups())
    if not all(math.isfinite(value) and value > 0 for value in (ns_day, ms_step)):
        raise ValueError("Invalid performance counters")
    return {"ns_day": ns_day, "ms_step": ms_step}


def comparison(pairs):
    if len(pairs) != 5:
        raise ValueError("Corpus v1 requires five complete pairs")
    ratios = [
        math.log(pair["candidate"]["ms_step"] / pair["baseline"]["ms_step"])
        for pair in pairs
    ]
    mean = statistics.mean(ratios)
    margin = 2.776445105 * statistics.stdev(ratios) / math.sqrt(5)
    lower, upper = mean - margin, mean + margin
    outcome = (
        "improvement"
        if upper < 0
        else "regression" if lower > 0 else "indistinguishable/noise"
    )
    return {
        "outcome": outcome,
        "candidate_time_ratio": math.exp(mean),
        "exploratory_95_percent_interval": [math.exp(lower), math.exp(upper)],
    }


def check_environment(environment):
    # command() removes OMP_NUM_THREADS, everything else would reach the runs
    names = sorted(
        name
        for name in environment
        if OVERRIDES.match(name) and name != "OMP_NUM_THREADS"
    )
    if names:
        raise ValueError(f"Unset these environment overrides: {', '.join(names)}")


def environment_record(environment):
    """Describe the environment that child commands inherit"""
    inherited = {
        name: value for name, value in environment.items() if name != "OMP_NUM_THREADS"
    }
    text = "".join(f"{name}={value}\0" for name, value in sorted(inherited.items()))
    return {
        "sha256": hashlib.sha256(text.encode()).hexdigest(),
        "names": sorted(inherited),
        "values": {
            name: inherited[name] for name in sorted(inherited) if RECORDED.match(name)
        },
    }


def selections(log):
    """Return the lines of an mdrun log that state what the run used.

    They name the nonbonded kernel, the pair-list setup, the ranks and the threads.
    """
    lines = re.findall(r"^Using .+$", log, re.M)
    if not any("nonbonded short-range kernels" in line for line in lines):
        raise ValueError("The run log does not name its nonbonded kernel")
    return lines


def gpu_placement(log):
    """Return the lines of an mdrun log that state what ran on the GPU"""
    lines = re.findall(r"^(?:PP|PME) tasks? will .+ on the GPU$", log, re.M)
    if not any("interactions on the GPU" in line for line in lines):
        raise ValueError("The run log does not state nonbonded work on the GPU")
    return lines


def gpu_stages(log):
    """Return the stage times that mdrun prints with GMX_ENABLE_GPU_TIMING.

    A stage includes waiting for other streams when they overlap, so the times
    must not be added up; the total of the log is left out.
    """
    table = re.search(r"^ GPU timings\n-+\n.*\n-+\n((?:.*\n)*)", log, re.M)
    rows = re.findall(
        r"^ (\*?\S.*?) {2,}(\d+) +(\d+\.\d+) +(\d+\.\d+) +\d+\.\d+$",
        table[1] if table else "",
        re.M,
    )
    if not rows:
        raise ValueError("The run log has no GPU stage times")
    return {
        "overlap": "ran in more than one GPU stream" in log,
        "stages": {
            name: {
                "count": int(count),
                "seconds": float(time),
                "ms_per_call": float(ms),
            }
            for name, count, time, ms in rows
        },
    }


def gpu_device():
    fields = "name,driver_version,memory.total"
    return subprocess.check_output(
        ["nvidia-smi", f"--query-gpu={fields}", "--format=csv,noheader"], text=True
    ).splitlines()


def libraries(executable, build):
    """Return path and hash of the shared libraries that the loader resolves.

    Libraries opened at run time with dlopen are not listed.
    """
    # Only for trusted builds: ldd can execute the file
    listing = subprocess.run(["ldd", str(executable)], capture_output=True, text=True)
    if "not a dynamic executable" in listing.stdout + listing.stderr:
        return {}
    if listing.returncode != 0:
        raise ValueError(f"Cannot resolve shared libraries: {listing.stderr.strip()}")
    result = {}
    for line in listing.stdout.splitlines():
        if "not found" in line:
            raise ValueError(f"Unresolved shared library: {line.strip()}")
        match = re.match(r"\s*(?:(\S+) => )?(/.*) \(0x[0-9a-f]+\)$", line)
        if match:
            path = Path(match[2]).resolve()
            result[match[1] or path.name] = {
                "path": str(path),
                "sha256": digest(path),
                "from_build": path.is_relative_to(build.resolve()),
            }
    for name, library in result.items():
        if name.startswith("libgromacs") and not library["from_build"]:
            raise ValueError(f"{name} is not from the build: {library['path']}")
    return result


def build_info(
    source, build, output, precisions=("mixed",), external_mpi=False, gpu="disabled"
):
    """Check that a build is what it claims to be and return its identity.

    A build with an external MPI library is accepted on request; its launcher is
    then part of the identity. gpu is the GPU support that the build has to have.
    """
    check_environment(os.environ)
    sha = subprocess.check_output(
        ["git", "rev-parse", "HEAD"], cwd=source, text=True
    ).strip()
    dirty = bool(
        subprocess.check_output(
            ["git", "status", "--porcelain", "--untracked-files=no"], cwd=source
        )
    )
    if dirty:
        raise ValueError(f"Tracked source changes in {source}")
    untracked = subprocess.check_output(
        ["git", "ls-files", "--others", "--exclude-standard", "--", *BUILD_INPUTS],
        cwd=source,
        text=True,
    ).splitlines()
    if untracked:
        raise ValueError(f"Untracked build inputs in {source}: {untracked[0]}")
    mpi = enabled(build, "GMX_MPI")
    if mpi and not external_mpi:
        raise ValueError("A build with an external MPI library is not supported")
    # Only the default suffixes of the binary are known here
    suffix = ("_mpi" if mpi else "") + ("_d" if enabled(build, "GMX_DOUBLE") else "")
    executable = build / f"bin/gmx{suffix}"
    command([str(executable), "--version"], source, output / "version.txt")
    version = (output / "version.txt").read_text()
    # A build of modified sources reports "<sha> (dirty)"
    if not re.search(r"^GIT SHA1 hash:\s+" + re.escape(sha) + r"\s*$", version, re.M):
        raise ValueError("Executable commit does not match its clean source checkout")
    fields = dict(re.findall(r"^([^:\n]+):[ \t]*(.*)$", version, re.M))
    for field in COMPARABLE:
        if not fields.get(field, "").strip():
            raise ValueError(f"Executable does not report: {field}")
    if fields["GPU support"] != gpu:
        raise ValueError(
            f"GPU support has to be {gpu}, the build has: {fields['GPU support']}"
        )
    if fields["Precision"] not in precisions:
        raise ValueError(f"Precision has to be one of: {', '.join(precisions)}")
    shutil.copy2(build / "CMakeCache.txt", output / "CMakeCache.txt")
    linked = libraries(executable, build)
    if enabled(build, "BUILD_SHARED_LIBS") and not any(
        name.startswith("libgromacs") for name in linked
    ):
        raise ValueError("A shared build has to load libgromacs")
    launcher = {}
    if mpi:
        program = Path(cache(build, "MPIEXEC_EXECUTABLE"))
        launcher = {
            "command": [str(program), cache(build, "MPIEXEC_NUMPROC_FLAG")],
            "sha256": digest(program.resolve()),
        }
    return {
        "sha": sha,
        "dirty": dirty,
        "executable": str(executable),
        "executable_sha256": digest(executable),
        "launcher": launcher,
        "libraries": linked,
        "version": fields,
        "environment": environment_record(os.environ),
        "backend": "cpu" if gpu == "disabled" else gpu.lower(),
    }


def check_comparable(baseline, candidate):
    for field in COMPARABLE:
        if baseline["version"][field] != candidate["version"][field]:
            raise ValueError(f"Build configurations differ: {field}")

    def external(build):
        return {
            name: library["sha256"]
            for name, library in build["libraries"].items()
            if not library["from_build"]
        }

    if external(baseline) != external(candidate):
        raise ValueError("Builds load different external libraries")


def prepare(case, source, executable, folder, seed):
    folder.mkdir()
    for name in case["inputs"]:
        shutil.copy2(source / name, folder / Path(name).name)
    mdp = folder / "system.mdp"
    lines = [
        line
        for line in mdp.read_text().splitlines()
        if line.split("=", 1)[0].strip().replace("_", "-").lower()
        not in {"nsteps", "ld-seed", "gen-seed"}
    ]
    steps = case["benchmark"]["warmup_steps"] + case["benchmark"]["sample_steps"]
    mdp.write_text(
        "\n".join(lines) + f"\nnsteps = {steps}\nld-seed = {seed}\ngen-seed = {seed}\n"
    )
    args = [
        str(executable),
        "grompp",
        "-f",
        "system.mdp",
        "-c",
        "system.gro",
        "-p",
        "system.top",
        "-o",
        "run.tpr",
        "-po",
        "resolved.mdp",
        "-pp",
        "processed.top",
    ]
    command(args, folder, folder / "grompp.log")
    command([str(executable), "dump", "-s", "run.tpr"], folder, folder / "tpr-dump.txt")
    return {
        "command": args,
        "tpr_sha256": digest(folder / "run.tpr"),
        "resolved_mdp_sha256": digest(folder / "resolved.mdp"),
        "processed_topology_sha256": digest(folder / "processed.top"),
    }


def launch(executable, folder, case, cuda):
    """Return the mdrun command of a run on one rank with two threads"""
    # Without PME support for a case, "auto" leaves its PME work on the CPU
    placement = ("gpu", "auto") if cuda else ("cpu", "cpu")
    return [
        str(executable),
        "mdrun",
        "-s",
        str(folder / "run.tpr"),
        "-deffnm",
        "run",
        "-ntmpi",
        "1",
        "-ntomp",
        "2",
        "-pin",
        "on",
        "-nb",
        placement[0],
        "-pme",
        placement[1],
        "-update",
        "cpu",
        "-notunepme",
        "-resetstep",
        str(case["benchmark"]["warmup_steps"]),
    ]


def scientific_text(path):
    return "\n".join(
        line.split(";", 1)[0].strip()
        for line in path.read_text().splitlines()
        if line.split(";", 1)[0].strip()
    )


def telemetry():
    readings = {}
    patterns = [
        "devices/system/cpu/cpu*/cpufreq/scaling_cur_freq",
        "class/thermal/thermal_zone*/temp",
        "class/powercap/intel-rapl*/energy_uj",
    ]
    for pattern in patterns:
        for path in Path("/sys").glob(pattern):
            try:
                readings[str(path)] = path.read_text().strip()
            except OSError:
                continue
    return readings or {
        "unavailable": "No readable sysfs frequency/thermal/power counters"
    }


def tpr_physics(path):
    text = path.read_text()
    if "\ninputrec:\n" not in text:
        raise ValueError("TPR dump has no inputrec section")
    return text.split("\ninputrec:\n", 1)[1]


def gpu_table(case):
    timed = case["gpu_stages"]
    names = dict.fromkeys(name for build in timed.values() for name in build["stages"])
    lines = [
        "",
        f"## GPU stages of {case['name']}, one separate run per build",
        "",
        "Milliseconds per call. Not part of the timing above, because recording them",
        "costs time. Stages can overlap and include waiting; do not add them up.",
        "",
        "| Stage | Baseline | Candidate |",
        "| --- | --- | --- |",
    ]
    for name in names:
        values = [
            (
                f"{timed[label]['stages'][name]['ms_per_call']:.3f}"
                if name in timed[label]["stages"]
                else "-"
            )
            for label in ("baseline", "candidate")
        ]
        lines.append(f"| {name} | {' | '.join(values)} |")
    return lines


def summarize(result):
    lines = [
        f"# Bromax paired {result.get('backend', 'cpu').upper()} benchmark",
        "",
        f"Status: {result['status']}",
        "",
        "Timing labels are exploratory; physical/ensemble validation is not run (#22).",
        "No performance threshold is a required PR check.",
        "",
        "| Case | Candidate/baseline time | Exploratory 95% interval | " "Outcome |",
        "| --- | --- | --- | --- |",
    ]
    for case in result["cases"]:
        if "comparison" in case:
            value = case["comparison"]
            lower, upper = value["exploratory_95_percent_interval"]
            lines.append(
                f"| {case['name']} | {value['candidate_time_ratio']:.4f} | "
                f"{lower:.4f}–{upper:.4f} | {value['outcome']} |"
            )
    for case in result["cases"]:
        if "gpu_stages" in case:
            lines.extend(gpu_table(case))
    if "error" in result:
        lines.extend(["", "Error: " + result["error"]])
    return "\n".join(lines) + "\n"


def main():
    parser = argparse.ArgumentParser(description="Paired canonical benchmark")
    parser.add_argument("--baseline", type=Path, required=True)
    parser.add_argument("--candidate", type=Path, required=True)
    parser.add_argument("--baseline-build", type=Path, required=True)
    parser.add_argument("--candidate-build", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--tag", action="append", default=[])
    parser.add_argument(
        "--cuda",
        action="store_true",
        help="compare CUDA builds, with the nonbonded and, where supported, PME work "
        "on the GPU, and record their GPU stage times in separate runs",
    )
    args = parser.parse_args()
    args.output = args.output.resolve()
    args.output.mkdir(parents=True, exist_ok=False)
    manifest = json.loads(MANIFEST.read_text())
    result = {
        "status": "incomplete",
        "corpus": manifest,
        "manifest_sha256": digest(MANIFEST),
        "cases": [],
        "platform": platform.platform(),
        "runner_class": os.environ.get("RUNNER_LABEL", "local"),
        "affinity": sorted(os.sched_getaffinity(0)),
        "ranks": 1,
        "threads": 2,
        "backend": "cuda" if args.cuda else "cpu",
        "gpu_driver_runtime": "not used",
        "thermal_power_clocks": "Readable sysfs snapshots per sample; not controlled",
        "started_utc": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()),
    }
    try:
        selected_cases = select_cases(manifest, args.tag)
        command(["lscpu", "--json"], args.output, args.output / "cpu.json")
        if args.cuda:
            result["gpu_driver_runtime"] = gpu_device()
        trees = {
            "baseline": (args.baseline.resolve(), args.baseline_build.resolve()),
            "candidate": (args.candidate.resolve(), args.candidate_build.resolve()),
        }
        origin = subprocess.check_output(
            ["git", "remote", "get-url", "origin"], cwd=trees["baseline"][0], text=True
        ).strip()
        if not re.fullmatch(
            r"(?:https://github.com/|git@github.com:|ssh://git@github.com/)"
            r"fabiobove-dr/bromax(?:\.git)?",
            origin,
        ):
            raise ValueError("Baseline origin must be the Bromax fork")
        subprocess.run(
            ["git", "merge-base", "--is-ancestor", "HEAD", "origin/main"],
            cwd=trees["baseline"][0],
            check=True,
        )
        result["builds"] = {}
        for label, (source, build) in trees.items():
            check_corpus(manifest, source)
            folder = args.output / label
            folder.mkdir()
            result["builds"][label] = build_info(
                source, build, folder, gpu="CUDA" if args.cuda else "disabled"
            )
            command(
                [
                    "ctest",
                    "--test-dir",
                    str(build),
                    "--output-on-failure",
                    "--no-tests=error",
                    "--parallel",
                    "2",
                    "--output-junit",
                    str(folder / "junit.xml"),
                ],
                source,
                folder / "ctest.log",
            )
            result["builds"][label]["builtin_validation"] = "passed"
        check_comparable(result["builds"]["baseline"], result["builds"]["candidate"])
        for case in selected_cases:
            if case["benchmark"]["paired_samples"] != 5:
                raise ValueError(
                    "Unsupported sample count; update the inference policy"
                )
            if case["name"] != Path(case["name"]).name or case["name"] in {
                "",
                ".",
                "..",
            }:
                raise ValueError("Case name must be a single safe path component")
            record = {
                "name": case["name"],
                "tags": case["tags"],
                "pairs": [],
                "preparation": {},
            }
            result["cases"].append(record)
            folders = {}
            for label, (source, build) in trees.items():
                folder = args.output / label / case["name"]
                record["preparation"][label] = prepare(
                    case,
                    source,
                    build / "bin/gmx",
                    folder,
                    manifest["seed_policy"]["benchmark_ld_seed"],
                )
                folders[label] = folder
            for filename in ("resolved.mdp", "processed.top"):
                if scientific_text(folders["baseline"] / filename) != scientific_text(
                    folders["candidate"] / filename
                ):
                    raise ValueError(
                        f"Resolved scientific parameters differ: "
                        f"{case['name']} {filename}"
                    )
            if tpr_physics(folders["baseline"] / "tpr-dump.txt") != tpr_physics(
                folders["candidate"] / "tpr-dump.txt"
            ):
                raise ValueError(f"Resolved TPR physics differ: {case['name']}")
            for sample in range(5):
                order = (
                    ["baseline", "candidate"]
                    if sample % 2 == 0
                    else ["candidate", "baseline"]
                )
                pair = {"order": order}
                record["pairs"].append(pair)
                for label in order:
                    run = folders[label] / f"sample-{sample}"
                    run.mkdir()
                    executable = trees[label][1] / "bin/gmx"
                    command_args = launch(executable, folders[label], case, args.cuda)
                    before = telemetry()
                    start = time.perf_counter()
                    command(command_args, run, run / "console.log")
                    text = (run / "run.log").read_text()
                    if "resetting all time and cycle counters" not in text.lower():
                        raise ValueError("Warm-up timing reset missing")
                    pair[label] = {
                        **performance(text),
                        "command": command_args,
                        "selected": (
                            gpu_placement(text) if args.cuda else selections(text)
                        ),
                        "wallcycle_rows": [
                            line.strip()
                            for line in text.splitlines()
                            if re.match(
                                r"\s+(Force|Neighbor search|PME |Update\s)", line
                            )
                        ],
                        "process_wall_seconds": time.perf_counter() - start,
                        "telemetry_before": before,
                        "telemetry_after": telemetry(),
                    }
                (args.output / "results.json").write_text(
                    json.dumps(result, indent=2) + "\n"
                )
                if args.cuda and (
                    pair["baseline"]["selected"] != pair["candidate"]["selected"]
                ):
                    raise ValueError(f"GPU work differs: {case['name']}")
            record["comparison"] = comparison(record["pairs"])
            if args.cuda:
                record["gpu_stages"] = {}
                for label, folder in folders.items():
                    run = folder / "gpu-stages"
                    run.mkdir()
                    executable = trees[label][1] / "bin/gmx"
                    command(
                        launch(executable, folder, case, True),
                        run,
                        run / "console.log",
                        {"GMX_ENABLE_GPU_TIMING": "1"},
                    )
                    record["gpu_stages"][label] = gpu_stages(
                        (run / "run.log").read_text()
                    )
        result["status"] = "complete"
    except Exception as error:
        result["status"] = "failed"
        result["error"] = str(error)
        raise
    finally:
        (args.output / "results.json").write_text(json.dumps(result, indent=2) + "\n")
        (args.output / "summary.md").write_text(summarize(result))


if __name__ == "__main__":
    main()
