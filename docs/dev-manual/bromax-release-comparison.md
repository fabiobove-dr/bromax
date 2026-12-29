# Comparing Bromax with a GROMACS release

How to compare Bromax with a stable GROMACS release so that the numbers mean
something. Results are in the [evidence ledger](bromax-evidence.md).

## Two questions, two comparisons

| Question | Baseline | Tool |
| --- | --- | --- |
| What did a Bromax change do? | a commit of Bromax `main` | `admin/benchmarks/paired.py`, which refuses any other origin |
| How does Bromax compare with what users have? | an official release | this protocol |

A difference to a release also contains the upstream development between the release
and the commit that Bromax started from. Time that commit too, in the same rounds,
and report the three steps: release to baseline, baseline to Bromax, release to
Bromax. Only the second is the work of Bromax. Do not weaken the origin check of
`paired.py` to make it accept a release.

## 1. Fix what is compared

- Release: the official source archive, its version and SHA256. No distribution
  package, because its build options differ.
- Same compiler, `CMAKE_BUILD_TYPE`, SIMD level, FFT library, GPU toolkit,
  precision and MPI choice for all builds. Compare `gmx --version`.
- Published input with source, license and SHA256. Do not add it to the repository
  unless its license allows it.

## 2. Show that all versions simulate the same thing

**Input.** An older version does not read a run input written by a newer one. Use one
of these, and say which:

- one run input that every version reads, for example the published file. The
  physics is then the same by construction, and changed defaults of `gmx grompp`
  are not part of the comparison;
- each version runs its own `gmx grompp` on the same sources. Changed defaults are
  then part of the comparison, and every difference has to be explained.

**Settings.** Compare `gmx dump -s` and the `Input Parameters` of the logs. Only
entries that one version does not know may differ. For 2026.4 and Bromax `main` at
`653227687c`, on `benchMEM`, `hif2a_eq` and `cmet_eq`, the dumps differ in two
places, both without effect:

| Difference | Reason |
| --- | --- |
| `output-control` block | printed by newer versions only |
| `dftb-electrostatic-coupling` | new option of the CP2K interface, not used here |

Compare from the log of each timed run as well: pair-list setup and `nstlist`,
nonbonded kernel, PME grid, and what runs on the GPU. PME tuning chooses grid and
cut-off by timing. Compare with `-notunepme` first; a comparison with tuning is a
separate one, which reports the grid of every run.

**Forces and energies.** Compute the starting coordinates with each version, on the
CPU and on the GPU, and the release twice on the GPU. The difference between the
versions should not exceed that of the release with itself by more than the
tolerances of the existing tests. This is numerical equivalence at one point. Energy
drift, ensembles and restarts need runs of their own; without them, say so.

**Known differences that break scripts,** not physics:

- variables that start with `GMX_NBNXN` in the release start with `GMX_NBNXM` in
  Bromax. One that is not known is ignored without a message;
- the tables of the log name the kernels `NxN` in the release and `NxM` in Bromax.

## 3. Time them

1. Decide the number of rounds or the duration, and the measure, before the first
   run. Do not stop because of a result.
2. In each round run every version once and one of them twice. The pair of equal
   executables shows the noise; a difference inside it is no difference.
3. Rotate the version that starts. Reset the counters after warm-up.
4. Use the same ranks, threads and pinning, and run nothing else.
5. Record the CPU, GPU, driver, power profile, power source and temperature, and the
   environment. `OMP_DISPLAY_ENV=verbose` shows how OpenMP threads wait: on hybrid
   CPUs that alone changed the speed by 7 to 27 %
   ([#141](https://github.com/fabiobove-dr/bromax/issues/141)). Use one setting for
   all versions.

## 4. Report

- Median of the paired differences with an interval, the middle half of the pairs,
  the number of faster pairs, and the same for the pair of equal executables.
- Every round, also the disturbed ones, and series that were interrupted.
- Results without a gain as prominently as others.
- Which of the checks of section 2 were not done.
- One system on one machine is a result for that system on that machine.
