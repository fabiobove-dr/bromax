# Paired performance benchmarking

`benchmark.yml` is a **legacy exploratory, manual-only** comparison of Bromax
`main` against a fork candidate using canonical corpus v1 (#32). Automatic
weekly runs and PR-triggered performance comparisons are disabled while the
project prepares a designated fixed-machine Docker benchmark phase (#49/#51).
Scientific correctness CI remains enabled. The hosted comparison is available
for explicitly requested diagnostics only and **must not** serve as the final
speedup claim. It builds both revisions on the same ubuntu-24.04 runner using
GCC 13, Release, FFTW, SIMD=Auto, mixed precision, CPU-only thread-MPI and
identical options. Hosted CPU models vary between runs; pairs only compare
within one run and must be grouped by recorded hardware/toolchain.

After merge:

```sh
gh workflow run benchmark.yml --repo fabiobove-dr/bromax \
  -f candidate=<commit-or-branch> -f tag=argon
```

Empty candidate uses the workflow commit; `tag=cpu` selects all cases. Repeat
a same-commit run to characterize noise. Baseline always checks out this fork's
main; the runner requires its SHA to be reachable from `origin/main`, clean
tracked sources and executable SHA matching the source checkout. This also
prevents stale local binaries from being credited to a newer commit.

`build_info` in `paired.py`, which `admin/reproducibility/cpu.py` also uses,
refuses a build unless all of the following hold:

- the source has no tracked changes and no untracked, non-ignored files in
  `src`, `cmake`, `api` or `share`;
- `gmx --version` reports exactly that commit, without the `(dirty)` mark, and
  every configuration field that the comparison needs;
- the loader resolves every shared library, and `libgromacs` comes from the
  given build directory. A build configured with shared libraries has to load it;
- the environment has no variable starting with `GMX`, `LD_`, `OMP_`, `GOMP_` or
  `KMP_`. Unset them first. `OMP_NUM_THREADS` is allowed because child commands
  do not inherit it.

`results.json` records path and SHA256 of the executable and of each resolved
library. For the environment that the runs inherit it records a SHA256 over all
variables, their names, and the values of `PATH` and of the MPI, CUDA, MKL and
OpenBLAS variables; other values can hold secrets and are left out. Each timed
run records its command and the `Using ...` lines of its log, which name the
nonbonded kernel, the pair-list setup, the ranks and the threads that mdrun
used.
Both builds of a pair must report the same configuration and load
identical external libraries. Libraries opened at run time with `dlopen` and
changes to ignored files are not detected. There is no mode that accepts a
modified source tree: commit the change on a branch and build that commit.
A GPU build is refused without `--cuda`. The paired benchmark needs mixed precision and
thread-MPI; the reproducibility check also accepts double precision and an
external MPI library, whose launcher is then recorded with its SHA256.

## Execution and scientific guards

The standard-library runner reuses corpus integrity/tag selection, then runs
CTest on both builds with existing unit/integration/regression tolerances.
Failure blocks timing and retains logs/JUnit. Child commands clear inherited
`OMP_NUM_THREADS` so tests can select their own required thread counts; measured
mdrun calls explicitly request two threads. The caller's environment is preserved. GPU labels in CPU CTest output
do not imply execution on GPU hardware. Long ensemble/kinetic/physical tests
remain #22; their absence is explicit in the summary, not presented as a pass.

Each case generates a working MDP with the corpus's duration and fixed random
seeds, preserving all other settings and original velocities. Both sides'
resolved MDP, processed topology and TPR physics dump must match. Comparison
ignores only MDP/topology comments and the dump's version/path banner; numerical
values/defaults, grids, topology, coordinates and velocities remain compared.
A legitimate change to these representations must be reviewed, not accepted by
weakening this guard. PME tuning is disabled (`-notunepme`) for comparable grids
and cutoffs. CPU kernels, one thread-MPI rank, two OpenMP threads and pinning are
explicit; automatic timing-based resource division is not part of this test.

Run five baseline/candidate pairs, reversing order on alternating pairs.
`-resetstep 1000` excludes warm-up from GROMACS counters within each 6000-step
process. The log must confirm reset. Report ms/step and ns/day from the counters;
separately record total process wall time including startup. Raw logs retain
wall-cycle counters and outputs. JSON contains each pair/order, commands,
metadata, input/TPR/executable hashes and available sysfs frequency, temperature
and power snapshots. Unreadable counters are unavailable; clocks/thermals are
not controlled on hosted runners. Copy full CMake caches, resolved parameters,
processed topologies and energy/log outputs into the artifact.

## Exploratory comparison

Use paired log(candidate ms/step / baseline ms/step). Report the geometric mean
time ratio and a Student-t 95% interval (five pairs, four degrees of freedom).
Labels are improvement if the entire interval is below 1, regression if above
1, and indistinguishable/noise otherwise. This assumes approximately normal,
independent paired log differences. Five observations cannot establish that
assumption or calibrate every hosted runner. Timing quantization and zero
observed variance do not establish reproducibility. Labels are exploratory,
not scientific equivalence or automatic PR rejection. Establish per-hardware
historical variance before introducing required thresholds (#9).

No accuracy setting or tolerance is relaxed to obtain a faster result.
Benchmark timing is separate from the corpus's longer scientific runs.

## Local reproduction and extension

Build two clean source checkouts with the same flags, including `all tests`
and the native pinned regression fixtures. Run:

```sh
python3 -m unittest discover -s admin/benchmarks
python3 admin/benchmarks/paired.py \
  --baseline /path/to/main --baseline-build /path/to/main/build \
  --candidate /path/to/candidate --candidate-build /path/to/candidate/build \
  --tag argon --output /path/to/new-results
```

Output must be a new directory; existing results are never overwritten.
`results.json` and `summary.md` are also written for failures after setup, with
partial pairs explicitly incomplete. GitHub uploads results/build/test logs on
success or failure and retains artifacts for 30 days. Historical comparisons
must download/retain the artifacts before expiry.

## CUDA builds

`--cuda` compares two CUDA builds on the GPU of this machine:

- Nonbonded work runs on the GPU. PME does too where `mdrun` supports it for the
  case, otherwise on the CPU. The update stays on the CPU. The log of every run has
  to state the GPU work, and both builds of a pair have to place it alike.
- After the pairs, each build runs each case once more with
  `GMX_ENABLE_GPU_TIMING`. `results.json` gets count, seconds and milliseconds per
  call of each stage under `gpu_stages`, `summary.md` a table. These runs are not
  part of the comparison, because recording the times costs time.
- `overlap` is true when the stages ran in several GPU streams. A stage then
  includes waiting for other streams, so the times must not be added up. Update,
  constraints and halo exchange have no timers; use a profiler for them.

The corpus systems have up to 2700 atoms, far less than a GPU is made for. The
result shows whether something changed on them, not the performance of a real system.
Hosted CI has no GPU and does not run this mode. Do not send untrusted PR code to a
machine with a GPU.
