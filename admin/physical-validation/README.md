# Canonical integrator convergence in GitHub CI

This is **scientific validation**, not a performance benchmark. The physical
validation workflow uses the existing checksummed corpus v1 and inherited
GROMACS `physical_validation` test definitions without shortening integration
duration, tuning tolerances, or updating references.

The first, deterministic PR check selects only the canonical NVE water
integrator-convergence test with `--tag integrator --physical-validation`.
The source MDP, topology and initial coordinates are unchanged. The
`-n 3 -t 0.25` convergence requirement comes from the original suite.
Its durations are 1000/2000/4000/8000 integration steps at successively
halved timesteps, so results are **not** evidence of long-time ensemble
accuracy or throughput improvement.

Run it manually with
[the workflow](../../.github/workflows/integrator-validation.yml). `ci.yml`
requires it for every PR that can affect the `gmx` executable, the canonical
inputs or this workflow. Fixed Python 3.11 and NumPy/SciPy/PyMBAR versions support
the inherited physical-analysis code; the C++ test executable is GCC 13
Release, CPU-only, single-rank, mixed precision, SSE2. Outputs and full
build/analysis logs are retained on failures for 14 days.

This workflow does not replace upstream GROMACS regression CTests, Bromax
`-reprod`/checkpoint checks, or the later fixed-machine benchmark protocol.
The PR check tests **only** one NVE integrator case. The scheduled ensemble
replicates are described below. Double precision, domain decomposition and
GPUs are not covered by either.

Reproduce locally using the same toolchain and package pins (or equivalent
recorded versions), a clean Bromax checkout, and the commands in the workflow.
The GitHub-hosted CPU model is **not fixed**, so no comparative timing
information should be inferred from this job.

# Ensemble and kinetic-energy replicates

The `ensemble` job of
[a separate workflow](../../.github/workflows/physical-validation.yml) runs every Saturday at 04:41 UTC and on
manual dispatch. It never runs on pull requests and is not a merge gate. Each of
its five matrix jobs takes one of the corpus `validation_ld_seeds`, in order,
and calls `ensemble.sh <seed> <gmx> <output directory>`, which:

1. selects the corpus cases tagged `ensemble` (rigid-water NVT and argon NPT);
2. writes the inherited state points with the suite's `--prepare`;
3. appends `ld-seed` to every working MDP. The inputs set no seed, velocities
   come from the coordinate file, and the stochastic thermostat and barostat
   are the only consumers, so the seed fixes the replicate;
4. runs every state point for the unchanged 500000 steps of 2 fs (1 ns), with
   energies every 1000 steps;
5. analyses with the unchanged thresholds at verbosity 1, which prints every
   estimate with its uncertainty and reference value.

The build and the analysis environment are those of the integrator job.
Resolved MDPs, energy files, logs and the analysis output are kept as artifacts
for 90 days, also when a job fails.

## What each check decides

| Check | Statistic | Threshold | Per replicate |
| --- | --- | --- | --- |
| `ensemble` | Two simulations at neighbouring temperature and/or pressure. The ratio of their energy (and volume) distributions has a known slope; the maximum-likelihood estimate is compared with it in units of its estimated standard deviation ("quantiles"). | fails above 4 | 5 estimates: water dT = 9 K; argon dT = 3 K, dP = 75 bar, and both at once (2 estimates) |
| `kin_mb` | Kolmogorov-Smirnov test of the kinetic-energy trajectory against the Maxwell-Boltzmann distribution at the target temperature. | fails if p < 0.01 | 2 tests: water and argon base state points |

A correct simulation fails these checks at a known rate:

- `kin_mb` rejects with probability 0.01 per test by construction. A scheduled
  run has 10 such tests, so at least one rejection is expected in 1 - 0.99^10 =
  9.6 % of runs of a correct code, and two or more in 0.4 %.
- `ensemble` at 4 standard deviations rejects with probability 6.3e-5 per
  estimate if the estimator is normal and its uncertainty is right, which is
  0.16 % per scheduled run of 25 estimates.

## Local calibration of these rates

On 2026-12-26 the same script ran for 20 seeds (20261012 to 20261031; the first
five are the corpus seeds) on `main` at `05f050f2ef`: GCC 13.3, Release, SSE2,
no MPI, mixed precision, two OpenMP threads, i7-13700HX, the pinned analysis
packages. Nothing was rejected.

| Quantity | Observed | Expected for the nominal distribution |
| --- | --- | --- |
| `ensemble` deviations, 100 estimates | root mean square 1.14, largest 2.48 | root mean square 1.00 |
| of which above 2, 3, 4 | 7, 0, 0 | 4.6, 0.3, 0.006 |
| `kin_mb` p-values, 40 tests | smallest 0.025 | uniform between 0 and 1 |
| of which below 0.01, 0.05, 0.5 | 0, 2, 23 | 0.4, 2, 20 |
| distance of the p-values from uniform (Kolmogorov-Smirnov D) | 0.16 | below 0.215 at the 5 % level |

The p-values are consistent with the 1 % rate. The deviations are a little
wider than a unit normal: a root mean square of 1.14 from 100 estimates is two
standard errors above 1, and the four argon estimates of one seed share a
trajectory, so they are not independent. If 1.14 is the true width, the limit
of 4 lies at 3.5 real standard deviations and the `ensemble` rejection rate is
about 1 % per scheduled run instead of 0.16 %. Twenty replicates cannot measure
rates this small; they show that neither check misbehaves grossly, which is
enough for a scheduled report and not for a PR gate.

## Reading a scheduled run

The seeds are fixed, so a scheduled run is not a new random sample: on the same
executable and processor model it repeats the previous one. The values change
when a code change alters floating-point results, or when the hosted runner
selects other FFTW kernels on another processor model. Read a red job as follows:

- one `kin_mb` rejection among the ten: expected in about one run in ten of a
  correct code. Record it; compare the other seeds;
- any `ensemble` rejection, two or more `kin_mb` rejections in one run, or the
  same check failing for most seeds: not explained by the rates above.
  Investigate the changes since the last passing run before merging further
  numerical changes.

To test a numerical-kernel PR against physical behaviour, dispatch the workflow
on its branch (`gh workflow run physical-validation.yml --ref <branch>`) and
compare with the latest run on `main`.

Locally, with a matching `gmx` and the pinned Python packages on `PATH`:

```sh
OMP_NUM_THREADS=2 admin/physical-validation/ensemble.sh 20261012 build/bin/gmx results
```
