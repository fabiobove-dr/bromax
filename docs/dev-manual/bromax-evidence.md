# Bromax evidence ledger

What Bromax has changed since its upstream baseline, and what was measured.
The baseline is upstream GROMACS `main` at `3b6ed77e4e` (2026-09-24), see
[upstream synchronization](bromax-upstream.md). This page is a summary with
pointers; the full data, commands and limits are in the linked pull requests
and issue comments.

Rules for this page:

- a performance row names the workload, hardware, build and how often it was
  repeated, and links to the raw numbers;
- a result that showed no gain is recorded as carefully as one that did;
- nothing here is a controlled-host benchmark unless the row says so. Every
  timing so far comes from one laptop (see [Hardware](#hardware)), which is
  enough to decide what to work on and not enough for a release claim.

## Performance compared with the baseline

`main` at `a9e10754d9` against the baseline commit, measured on 2026-12-26.
PR #81 and the finer grid in PME tuning, both later, are not part of it. Both were built from clean checkouts with identical options and
each prepared its own run input with its own `gmx grompp`, so a changed
default is part of the comparison. One rank, 8 OpenMP threads pinned to the
performance cores, `-notunepme`, counters reset after the first fifth of the
run. Sixteen pairs per workload in two batches of eight, the starting build
rotated every round. Gains are in ns/day; the workloads are replicated boxes
of the corpus water system.

| Workload | PME grid, baseline to `main` | Median ns/day, baseline to `main` | Median gain | Middle half of the pairs | Pairs faster |
| --- | --- | --- | --- | --- | --- |
| GPU-resident, 21,600 atoms | 52 to 52 | 631.6 to 621.6 | -0.1 % | -2.6 to +1.0 % | 8 of 16 |
| GPU-resident, 72,900 atoms | 80 to 80 | 240.4 to 240.5 | +0.1 % | -0.3 to +0.9 % | 10 of 16 |
| GPU-resident, 583,200 atoms | 160 to 160 | 25.5 to 25.4 | -0.1 % | -0.5 to +0.3 % | 6 of 16 |
| GPU-resident, 72,900 atoms, `fourierspacing = 0.102` | 96 to 90 | 219.9 to 227.4 | +4.4 % | +1.7 to +5.4 % | 13 of 16 |
| CPU only, 72,900 atoms | 80 to 80 | 28.5 to 28.5 | -0.1 % | -0.5 to +0.6 % | 7 of 16 |
| CPU only, 72,900 atoms, `main` with `GMX_NBNXM_SIMD_AUTOTUNE` | 80 to 80 | 28.5 to 30.3 | +6.3 % | +5.9 to +7.7 % | 15 of 16 |

Reading:

- With default settings Bromax runs at the speed of its baseline on these
  workloads. No general speedup is claimed.
- The two gains are the two changes in the next section, each only where it
  applies: a box whose grid moves from 96 to 90 points, and a CPU run that
  opts in to the kernel timing.
- Medians are reported because single runs are sometimes much slower: in the
  five default-settings rows, five of the 80 pairs differ by more than 10 %,
  in both directions and on both builds. The laptop reaches 97 °C under
  these runs, so thermal throttling is the likely cause; that was not
  verified. The per-round numbers are in the pull request that added this
  section.
- The kernel timing chose the 2xMM layout in 15 of 16 runs. In the remaining
  run it measured a gain below its 5 % margin and kept the default.

This is a local, exploratory comparison on one laptop, not the fixed-host
benchmark of [#51](https://github.com/fabiobove-dr/bromax/issues/51), and it
uses water only. It compares Bromax with the development commit it started
from, not with a GROMACS release.

### A published membrane system

`main` at `653227687c`, which includes PR #81 and PR #82, against the baseline
commit on `benchMEM` from the
[GROMACS benchmark set](https://www.mpinat.mpg.de/grubmueller/bench) of the Max
Planck Institute for Multidisciplinary Sciences (CC BY 4.0): a protein in a
united-atom lipid membrane with water, 81,743 atoms, of which 11,348 (13.9 %)
have no charge, PME grid 96x96x80. Both builds read the same run input. PME and
nonbonded work ran on the GPU; the update ran on the CPU, because the input
constrains all bonds. Eight pairs each on 2026-12-27, counters reset at half of
the run, all pairs counted.

| PME tuning | Median ns/day, baseline to `main` | Median gain | Middle half of the pairs | Pairs faster |
| --- | --- | --- | --- | --- |
| Off (`-notunepme`) | 153.9 to 156.0 | +1.4 % | +1.1 to +1.7 % | 8 of 8 |
| On (default) | 152.3 to 156.5 | +3.2 % | +2.6 to +7.2 % | 8 of 8 |

- With tuning off the grid is the same, and skipping the neutral atoms (PR #81)
  is the likely source of the gain; it was not isolated from the other changes
  since the baseline.
- With tuning on, `main` chose 100x100x80 or 90x90x80 at the unchanged cut-off
  in seven of eight runs.
- The first round was disturbed: other processes, not identified, used one to
  two cores, and the slowest run reached 42 ns/day. It gives gains of +242 and
  +24 %, which mean nothing. Without it the ranges are +1.0 to +2.1 % and +1.0
  to +17.6 %.

This is one real system on one laptop. Two protein-ligand systems of the same
set (`hif2a_eq`, `cmet_eq`) were tried once and set aside: they are limited by
the CPU, and single timings of the same settings differed by a factor of two.

### Against the stable release

Method: [comparing Bromax with a GROMACS release](bromax-release-comparison.md).

GROMACS 2026.4 (official source archive, SHA256 `58eda609...1098b6`), the
baseline and `main` at `653227687c` on the same `benchMEM` input with the same
build options and layout as above, `-notunepme`, 20,000 steps with the counters
reset at half. On 2026-12-29 the four runs of a round (`main` twice, to show the
noise) started in rotating order for 40 minutes, a time fixed beforehand, which
gave 21 rounds. All of them are counted. The interval is a 95 % bootstrap
interval of the median.

| Comparison | Median ns/day | Median gain | 95 % interval | Middle half of the pairs | Pairs faster |
| --- | --- | --- | --- | --- | --- |
| `main` to `main`, the same executable | 146.7 to 149.7 | -0.1 % | -0.3 to +0.6 % | -0.3 to +0.6 % | 9 of 21 |
| 2026.4 to baseline | 155.4 to 151.0 | -1.2 % | -1.8 to -1.1 % | -1.9 to -1.0 % | 2 of 21 |
| Baseline to `main`, first run | 151.0 to 146.7 | +1.2 % | -2.4 to +1.6 % | -3.4 to +1.8 % | 14 of 21 |
| Baseline to `main`, second run | 151.0 to 149.7 | +1.5 % | +0.9 to +1.9 % | +0.9 to +2.0 % | 17 of 21 |
| 2026.4 to `main`, first run | 155.4 to 146.7 | +0.2 % | -4.2 to +0.2 % | -6.7 to +0.6 % | 11 of 21 |
| 2026.4 to `main`, second run | 155.4 to 149.7 | +0.5 % | -0.2 to +0.8 % | -2.5 to +0.8 % | 13 of 21 |

- **No speedup over GROMACS 2026.4 is shown on this system.** The development
  commit Bromax started from was about 1 % slower than 2026.4, and `main` is
  about as much faster than that commit.
- Runs fall into two groups, near 156 and near 146 ns/day. `main` was below
  150 ns/day in 13 and 12 of 21 runs, 2026.4 in 8 and the baseline in 9, so its
  median ns/day is lower although the median of the pairs is not. Half of the
  lost time is longer waiting for the GPU. Whether `main` causes slow runs more
  often or this is chance is not resolved.
- An interrupted series of six rounds on 2026-12-27 gave medians of -1.8 %
  (2026.4 to baseline), +2.8 % (baseline to `main`) and +1.1 % (2026.4 to
  `main`), with three runs far below the others (134, 90 and 86 ns/day).
- Laptop on mains power with the `balanced` profile and a desktop session open;
  the GPU stayed near 73 °C. Later changes to `main` are not part of it.

## Changes that affect performance

| Change | Where it applies | Measured | Status |
| --- | --- | --- | --- |
| PME grid sizes 90, 180 and 360 are reachable ([PR #77](https://github.com/fabiobove-dr/bromax/pull/77)) | A box dimension that needs 85 to 90, 169 to 180 or 337 to 360 grid points; `gmx grompp` chose 96, 192 and 384 | GPU-resident, 72,900-atom water, 90 against 96 points, four alternating rounds: +4.6 to +5.3 % ns/day. Against the baseline, 16 pairs: median +4.4 % (table above). CPU with FFTW, three rounds: -2.9 to +3.3 %, inside the spread. 180 and 360 not timed | Default since #77 |
| Start-up choice between the 4xM and 2xMM CPU nonbonded kernels ([PR #78](https://github.com/fabiobove-dr/bromax/pull/78)) | CPU nonbonded kernels on builds that have both layouts (AVX2_256 and wider) | 2xMM against the default 4xM, 72,900-atom water, CPU only: +3.7 to +9.4 % over six rounds on 8 pinned threads (mean +6.3 %); positive in 11 of 12 further pairs over three thread layouts. End to end with the timing switched on, against the baseline, 16 pairs: median +6.3 % (table above) | Opt-in, `GMX_NBNXM_SIMD_AUTOTUNE`; default unchanged |
| CUDA PME spread and gather skip atoms with zero charge ([PR #81](https://github.com/fabiobove-dr/bromax/pull/81)) | CUDA, a single charge grid (no perturbed charges), systems that contain atoms without charge | GPU-resident water with charges zeroed on part of the molecules, six paired rounds against `a9e10754d9`: +4.0 % with a quarter of the atoms neutral, +8.2 % (72,900 atoms) and +9.3 % (583,200) with half. With no neutral atoms: -0.3 and -0.1 %, half of the rounds faster. The system is artificial; for a real one see `benchMEM` above | Default on CUDA since #81; other backends unchanged |
| PME tuning also times the next finer grid at the unchanged cut-off ([PR #82](https://github.com/fabiobove-dr/bromax/pull/82)) | `gmx mdrun -tunepme` (the default) with the PME FFT on a GPU and `fourierspacing` set | GPU-resident water with tuning on, against `d4c37be7f8`, all pairs of two batches. 52 points initially (21,600 atoms): median +6.1 %, middle half +4.3 to +9.1 %, 13 of 14 pairs faster; 56 points chosen in every run. 96 points (72,900 atoms): median +1.7 %, 12 of 14; 100 points chosen in 12. Controls that keep 80, 90 and 160 points: medians +0.1 to +0.9 %. The first batch was noisy, with pairs of the same grid up to 27 % apart | Default; off with `-reprod` and `-notunepme` |

## Measured and not implemented

Screens run before writing any code. Each asked whether a setting other than
the current one is faster at all on the test machine.

| Question | Result | Decision | Data |
| --- | --- | --- | --- |
| Is another pair-list lifetime (`-nstlist`) or dynamic pruning interval faster? | CPU: every lifetime from 20 to 100 steps within about 2 % of the default, order changing between rounds. GPU: the default is best or tied; the default pruning interval is fastest in every round on both | No tuner | [#14](https://github.com/fabiobove-dr/bromax/issues/14#issuecomment-8094824193) |
| Does an explicit rank/thread layout beat the automatic division on a CPU with performance and efficiency cores? | CPU only: the automatic layout is the fastest tested. GPU-resident: within 1 % of the best | No change; multi-socket and multi-GPU hosts not measured | [#3](https://github.com/fabiobove-dr/bromax/issues/3#issuecomment-8095242579) |
| Is the fixed 23,000-atom switch between the two PME GPU spread/gather flavours wrong? | The chosen flavour wins by 8 to 9 % at 72,900 and 583,200 atoms; between 5,400 and 21,600 atoms the sign changes from round to round | No tuner | [#1](https://github.com/fabiobove-dr/bromax/issues/1#issuecomment-8095652318) |
| Is a CPU gather after a GPU PME spread worth implementing? | The CPU gather alone takes 0.35 ms per step against 1.13 ms for the whole all-GPU step | Not planned | [workplan](bromax-workplan.md), PR #71 |
| Is there time to recover in CUDA Graph handling (`GMX_CUDA_GRAPH`) on one GPU? | Graphs on against off, eight rounds: +2.6 % at 21,600 atoms, +0.6 % at 72,900, -1.4 % at 583,200. All graph handling is at most 1.6 % of the run | No change; several ranks or GPUs not measured | [#2](https://github.com/fabiobove-dr/bromax/issues/2#issuecomment-8104027371), [#4](https://github.com/fabiobove-dr/bromax/issues/4#issuecomment-8104027757) |
| Does the stream synchronization on pressure-coupling steps cost a GPU-resident run? | All of pressure coupling costs 0.3 % at the default interval of 20 steps and 1.4 % at 10 steps. Only coupling at every step is expensive (30 %), mostly from the per-step virial | No change | [#16](https://github.com/fabiobove-dr/bromax/issues/16#issuecomment-8104028119) |
| Is another block size faster for the leap-frog, coordinate conversion and force reduction kernels on CUDA? | Best case 20 % of a kernel that takes 0.7 % of the GPU time; no gain from 64 threads and a loss from 32 for the largest of the three. Kernel times only | No selector, constants kept | [#18](https://github.com/fabiobove-dr/bromax/issues/18#issuecomment-8120583702) |

## Open, with a measured gain

| Finding | Measured | Why it is open |
| --- | --- | --- |
| 2xMM is the faster CPU kernel layout on the test CPU | See the row for PR #78 above | Making it the default needs a quiet, controlled host and more than one CPU model. [#5](https://github.com/fabiobove-dr/bromax/issues/5) |

## Correctness fixes

| Fix | What was wrong |
| --- | --- |
| [PR #47](https://github.com/fabiobove-dr/bromax/pull/47), [PR #55](https://github.com/fabiobove-dr/bromax/pull/55) | The Verlet buffer estimate did not match the pair list of the scalar CPU kernels, nor that of a forced plain-C 1x1 kernel |
| [PR #61](https://github.com/fabiobove-dr/bromax/pull/61) | Essential dynamics and flooding did not update periodic shifts at every call |
| [PR #72](https://github.com/fabiobove-dr/bromax/pull/72) | CUDA GPU timing could abort the run and counted regions from earlier steps |
| [PR #74](https://github.com/fabiobove-dr/bromax/pull/74) | The GPU Ewald table built by PME load balancing was never freed with the analytical kernel |
| [PR #77](https://github.com/fabiobove-dr/bromax/pull/77) | The PME grid table could not reach three of its sizes |

## Verification added

| What runs | When |
| --- | --- |
| GCC and Clang Linux builds: Release and Debug, thread-MPI, MPI, serial and double precision, with CTest; changed-file clang-format, clang-tidy and Python checks; one aggregate merge gate | Every pull request and push to `main` |
| CPU repeat-run and checkpoint-restart identity under `-reprod`, on one rank and on domain decomposition with up to four ranks and a separate PME rank | Every pull request (thread-MPI Release jobs) |
| NVE integrator convergence on the canonical corpus | Every pull request and push to `main` that can affect the `gmx` executable, as part of the merge gate |
| Five seeded NVT/NPT ensemble and Maxwell-Boltzmann replicates, calibrated locally with 20 seeds | Weekly and on dispatch |

Not covered by automation: GPU runs (no hosted GPU), the ensemble checks in
double precision or with domain decomposition, and any timing.

## Code removed

About 27,700 lines deleted against 6,300 added since the baseline, over 301
files. The larger removals: internal BLAS/LAPACK routines that nothing can
reach (PR #68, about 19,400 lines), GitLab-only infrastructure (PR #40, about
7,300), library functions that nothing calls (PR #70, about 750). Each removal
rests on the [reachability inventory](bromax-reachability.md).

## Hardware

All timings above: Intel Core i7-13700HX laptop (8 performance and 8 efficiency
cores, 24 hardware threads), NVIDIA RTX 4070 Laptop GPU, driver 580.196.07,
CUDA 13.0, GCC 13.3, Release, mixed precision, inside a Docker container.
The `powersave` governor and laptop cooling make single runs vary by several
percent, which is why every comparison alternates its variants and is repeated.
On 2026-12-27 the CPU reached 97 to 100 °C and moved between 1.3 and 4.5 GHz
during CPU-heavy runs, with the `power-saver` profile active.

## Evidence file of one commit

The checks of a commit write reports in four formats. `admin/evidence.py`
reads them into one JSON file and prints that file as a table for a pull
request, so that statuses and numbers are not copied by hand:

```sh
commit=$(git rev-parse HEAD)
python3 admin/evidence.py collect --source "$commit" --output evidence.json \
    --ctest gcc-release=build/junit.xml \
    --reproducibility gcc-release=reproducibility/result.json \
    --physical integrator=physical-validation.log \
    --paired water=results/results.json \
    --not-run 'cuda/qualification=no GPU on the hosted runners'
python3 admin/evidence.py summary evidence.json --commit "$commit"
python3 admin/evidence.py validate evidence.json --commit "$commit"
```

The source is the commit that was built and tested. In a pull request run of
GitHub Actions that is the merge commit of the run (`GITHUB_SHA`), which the
reproducibility reports record, and not the head of the branch.

| Option | Report | Checks |
| --- | --- | --- |
| `--ctest` | the file of `ctest --output-junit` | one for the whole run |
| `--reproducibility` | `result.json` of `admin/reproducibility/cpu.py` | one |
| `--cuda` | `result.json` of `admin/gpu/qualify.py` | one |
| `--physical` | the log of `tests/physicalvalidation` | one for each test of each system |
| `--paired` | `results.json` of `admin/benchmarks/paired.py` | one, never required |
| `--not-run`, `--skip` | none, the caller gives the reason | one |

A check has the status `pass` only if its report says so:

- `fail`: the report names a failure;
- `inconclusive`: the report is missing or cannot be read, a test in the
  CTest file did not run, the reproducibility check ran a selection, or the
  timing did not finish;
- `not-run`: the caller states that the check could not run, for example
  without a GPU;
- `skip`: the caller states that the check does not apply to the change.

The kind of a check says how to read a failure. A `deterministic` check
compares with a fixed bound or byte for byte. A failed `statistical` check
is a rejected hypothesis: it has to be repeated before it counts as a
numerical defect. A `measurement` is a timing; it is never required and no
performance claim follows from the table.

`summary` and `validate` print nothing but errors, and fail, for a file that
is not of this schema, has no full commit as source, has two checks with one
id, lacks a field, has a number without unit, holds a report made for
another commit, or names a report file that changed afterwards. With
`--commit` they also fail for a file made for another commit.

The schema is `bromax-evidence/1`:

| Field | Content |
| --- | --- |
| `schema`, `source`, `created` | version, checked commit, UTC time of collection |
| `checks[].id` | reader and label, with system and test for physical validation |
| `checks[].kind` | `deterministic`, `statistical`, `measurement` or `unknown` |
| `checks[].status` | `pass`, `fail`, `skip`, `not-run` or `inconclusive` |
| `checks[].required` | false for timings |
| `checks[].reason` | what failed or why there is no result |
| `checks[].source` | the commit that the report records, or empty |
| `checks[].equivalence` | optional: the tier that the check establishes, such as `bitwise` |
| `checks[].metrics[]` | `id`, `value`, `unit`, optional `interval` |
| `checks[].artifacts[]` | `path`, `sha256` and `bytes` of the report that was read |

A later version only adds fields. A reader ignores fields it does not know
and refuses a file with a higher version number.

The file is an index of the reports and does not replace them: commands,
logs and inputs stay in the reports, which the file names by hash. It does
not decide a merge.

In `Bromax CI` each Linux job and the integrator job records its own checks.
The job `Evidence summary` joins these records with `collect --evidence`,
prints the table on the page of the run and keeps the joined file as the
artifact `evidence` for 30 days. A job that did not write its reports
appears with `inconclusive` checks. The job is not part of
`Bromax CI result`: a fault in the summary does not block a merge, and a
green summary does not replace the result. For the table of a run:

```sh
gh run download <run id> --repo fabiobove-dr/bromax --name evidence --dir evidence
python3 admin/evidence.py summary evidence/evidence.json
```
