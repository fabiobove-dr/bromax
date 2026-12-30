# Bromax scientific development and benchmarking handoff

*Operational plan. The queue below is a snapshot of 2026-12-28 at `2c4c5a4e74`;
GitHub holds the current state of issues, checks and reviews.*

## Objective and success definition

Bromax is an independently maintained GROMACS-derived molecular-dynamics engine.
Improve accuracy **where a genuine numerical/physical defect is demonstrated**,
repeatability and computational throughput without changing the requested
model to manufacture speedups. Preserve precision, integrator/timestep, force
field, topology, cutoffs, PME error settings, constraints and ensemble definitions.
Statistical ensemble equivalence is not the same as trajectory bitwise identity.

A Docker image pins the userspace/toolchain **only**. The host CPU, GPU, driver,
kernel, clocks, power/thermals and memory bandwidth still affect results.
Scientific tests may run in GitHub CI. **Performance comparisons and associated
optimization acceptance decisions are deferred to a declared fixed host with
an immutable Docker image ID/digest.** Do not make numerical speedup claims from
hosted GitHub runners, small microbenchmarks or builds alone.

## Execution queue

[Roadmap #107](https://github.com/fabiobove-dr/bromax/issues/107) is the live
queue and succeeds the closed #33. The acceptance criteria of each issue stay
authoritative; this page records what has landed and what is left. Measured
results are summarized in the [evidence ledger](bromax-evidence.md).

Work a small number of independent issues at a time (two or three). Before
editing, state the hypothesis, the equivalence tier, the test command, the
metric and the threshold that would count. Record every result, also negative
and inconclusive ones.

### Lane A: fast, trustworthy daily development

| Issue | Landed | Left |
| --- | --- | --- |
| #97 presets and local loop | #111: CMake presets, `admin/dev.py` | Closed |
| #99 SIMD coverage | #112: AVX2_256 job in the merge gate | Closed |
| #84 scientific merge check | #108: NVE integrator validation is required | Closed |
| #98 CI critical path | #114, #117, #120, #127. Start of a run to the end of its last job, median of push runs on `main`: 1040 s (nine runs) to 612 s (five runs), with two more required jobs and the same runner time | Closed. The `Test` step of the gcc Debug job is now the longest part and was not examined |
| #100 regression fixtures | #118: archive from the Actions cache, partial extraction fails. #119: one CTest test per regression case. Running cases at the same time was faster only with more threads than cores and was not adopted | Closed |
| #101 provenance of builds and runs | #110: resolved libraries, required fields, refused overrides. #128: environment record and the kernel that each run selected. #130: external MPI library with its launcher. #136: a CUDA build on request, with GPU and driver | Closed. No mode for modified trees is planned |
| #102 failure reproduction and bisection | #131: `admin/dev.py bisect` finds the first commit that fails a unit or mdrun test, in its own worktree and build. The CPU reproducibility check runs one named configuration with `--only` and names where two outputs first differ | Closed |
| #103 evidence envelope and PR summary | #133: `admin/evidence.py` joins the CTest, reproducibility, physical validation and timing reports of a commit and prints the table. #134: each CI run publishes it | Closed. Archive of release results moved to #94 |

### Lane B: scientific and performance qualification

| Issue | Landed | Left |
| --- | --- | --- |
| #86 independent oracles | #121: forces, energies and virials against independent results | Closed |
| #87 PME grid legality | #109: grid dimensions set by the user are not refined | Closed |
| #104 LINCS dH/dlambda with sd | #113: step-averaged force | Closed |
| #89 free-energy and constraint cases | #122, #124, #125 (SHAKE on one rank), #126 (lambda at an md-vv restart) | Closed |
| #30 reproducibility semantics | Tiers documented in the user guide. CPU repeat and restart check in CI with up to four ranks (#45, #73), in mixed and double precision, with thread-MPI and with Open MPI (#130); timing-based tuners are off under `-reprod` and tested | Closed. GPU identity on a fixed layout moved to #85 |
| #85 trusted CUDA correctness and sanitizers | Earlier fixes on hardware: #72 (GPU timing), #74 (Ewald table leak). #135: undefined spline values, found by `initcheck`. #136: `admin/gpu/qualify.py` runs the GPU tests, the comparison with the CPU and four sanitizer tools on the local GPU. Repeated GPU runs are not bitwise identical, and `mdrun` refuses `-reprod` with them | Closed. A second architecture, several GPUs, HIP and SYCL need other hardware |
| #51 stable-release comparator and published workloads | #83: first comparison on a published membrane system; numerical equivalence with the baseline and with 2026.4 on three published inputs; timing against 2026.4 on `benchMEM` with an A/A control, no speedup shown; [protocol](bromax-release-comparison.md) | A second workload with usable timings, the fixed host |
| #25 GPU timing | #72: no abort, no stale regions. #138: no stream waits, PME stages are timed again, and the table says when stages overlap. `paired.py --cuda` records the stage times of two builds | Timing of update, constraints and halo exchange, if #17 or #29 needs it; a profiler shows them now |
| #88 autotuning order bias and uncertainty | Selection routine `gmx::autotune` (#76). #137: candidates run in both orders, and the gain needs a confidence limit from paired samples; the clock and the settings are checked | A/A and A/B trials on a second CPU architecture, together with #5 |
| #5 CPU kernel layout at start-up | #78: opt-in with `GMX_NBNXM_SIMD_AUTOTUNE`, off under `-reprod` | Default stays until measured on more than one CPU model, after #88 |
| #15 PME grid choice | #77: 90, 180 and 360 points reachable. #82: PME tuning with a GPU FFT also tries the next finer grid. #109 | Runs without PME tuning, FFTW, other GPU backends |
| #26 zero-charge atoms in PME | #81: CUDA spread and gather skip them with one charge grid | Other backends, perturbed charges |

### Lane C: candidates that need a profile first

| Issue | State |
| --- | --- |
| #105 listed forces and constraints on CPU | Not started: profile realistic biomolecular inputs first |
| #90 trajectory and checkpoint I/O, many replicas | Not started: profile first |
| #29 GPU task readiness, then #27 output reduction, then #17 transfer scheduling | After #85 and #25, and only with evidence of a bottleneck |
| #19 displacement-based DD limits, #23 GPU virtual sites | After a representative workload is qualified (#51) |
| #91 reachability and duplication audits | [Inventory](bromax-reachability.md) with a baseline of eight configurations, `admin/reachability.py compare` for new candidates, and a review of duplicated code |
| #106 fuzzing of file readers | XTC, TRR, energy, checkpoint and run input file readers and seeking in XTC files fuzzed and fixed, run by hand with the `fuzz` preset |

Held as hypotheses until a qualified workload or other hardware shows a
bottleneck: #1, #2, #3, #4, #14, #16. Each has a local screen in its issue that
found nothing worth implementing on the laptop; do not repeat the same screen.
#18 and #21 are closed as not planned. For #21, a CPU gather after a GPU PME
spread was never implemented and no invalid path is reachable; one local
measurement (71 715-atom water box, one laptop GPU, 8 threads) puts the CPU
gather alone at 0.35 ms per step against 1.13 ms for the whole all-GPU step.
Reopen it only with a workload or machine that shows a need.

### Lane D: community and distribution

#93 (attribution, citation, license) is done except for what a first release
needs, see [attribution](bromax-attribution.md). #92 is the
[README](../../README.md). #96 is [CONTRIBUTING.md](../../CONTRIBUTING.md) and the
issue forms; a private way to report security problems needs a decision of the
maintainer. Open: #94 (version identity and preview releases) and #95
(documentation site). Do not distribute a stable release that is not qualified,
and do not invent a DOI, a version or a release claim.

## Change and merge discipline

1. Inspect `AGENTS.md`, existing PRs, main/head SHA, and issue acceptance
   criteria. Do not overwrite user changes or upstream GROMACS.
2. Branch only from current fork `main`. One issue/scope per PR; avoid
   mixing numerical, CI, and performance changes.
3. Classify the required equivalence:
   **bitwise on a declared supported layout**, **numerical within unchanged
   tolerances**, or **physical/statistical with stated tests and uncertainty**.
4. Add regression tests that fail on the old behavior, where feasible.
   Preserve conservative paths, `-reprod` semantics, and checkpoint continuity.
5. For correctness/CI-only changes, validate the actual configuration in
   GitHub CI. No claims from queued, cancelled, skipped or failed jobs.
6. For performance changes, stop at a reviewable PR pending the fixed-machine
   benchmark. Record the exact proposed host profile, hardware, corpus, binary
   hashes and scientific outputs required for sign-off.
7. Squash-merge to **this fork only**, only when applicable gates pass. Close
   a GitHub issue as completed only when its acceptance criteria are met;
   close a false-premise issue as *not planned* with source evidence.

## Dedicated-host benchmark handoff (future stage)

- Prepare clean Bromax baseline and candidate checkouts and a **separate**
  pinned stable GROMACS baseline for #51.
- Build and retain a Docker image with immutable image ID or registry digest;
  retain source SHA, flags, compiler, precision, driver, CPU/GPU IDs, kernel,
  affinity and clock/thermal policy. Never pool SSE2/AVX2/GPU profiles.
- Check corpus integrity, resolved input physical settings and numerical/
  statistical validation **before** timing. Follow #32 and #22/#30.
- Compare baseline/candidate in alternating paired order on the same declared
  machine. Repeated runs and uncertainty; report complete trajectories,
  memory/power only if measured, ns/day and end-to-end wall time.
- Compare Bromax incremental improvements separately from absolute GROMACS
  stable-release competitiveness. Version differences must not be credited to
  Bromax optimizations without attribution.

The previous GitHub-hosted `benchmark.yml` is now manual-only and exploratory;
no scheduled or PR-triggered speed comparisons run by default. It remains
available for diagnostics and is **not** a substitute for this local stage.
