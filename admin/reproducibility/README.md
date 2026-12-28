# CPU repeat and checkpoint checks

Run from a clean fork checkout with its matching CPU executable, in mixed or
double precision, with thread-MPI or an external MPI library:

```sh
python3 -m unittest discover -s admin/reproducibility
python3 admin/reproducibility/cpu.py --build build --output reproducibility
```

To repeat one failing configuration, select it by the name of its output folder:

```sh
python3 admin/reproducibility/cpu.py --build build --output again \
    --only '^ens_argon_md_pme_vr_cr-2ranks-0pme-1threads$'
```

`--only` takes a regular expression. A run with a selection reports the status
`partial` and says in its summary that it is not a pass of the check.

The runner reuses the canonical, checksummed corpus and benchmark helpers for
build provenance and subprocess handling. It rejects dirty tracked sources,
stale executables, GPU builds, builds without MPI, and existing output directories.
The CI calls it after ordinary CTest in the Release jobs with thread-MPI (GCC
and Clang, mixed precision; GCC, double precision; GCC, AVX2_256) and in the GCC
job with an external MPI library.
Linux and quality workflow steps explicitly use Bash with pipeline failure
propagation, so a failing compiler/test cannot be hidden by `tee` logs. Clang
OpenMP development headers are explicitly installed.
CTest also removes the ambient `OMP_NUM_THREADS` so tests that explicitly
request one thread do not conflict with the job environment.

Each of the three corpus cases runs in these layouts:

| Ranks | Separate PME ranks | OpenMP threads | Cases |
| --- | --- | --- | --- |
| 1 | 0 | 1 | all |
| 1 | 0 | 2 | all |
| 2 | 0 | 1 | all; domain decomposition 2 x 1 x 1 |
| 4 | 1 | 1 | the two PME water cases; domain decomposition 3 x 1 x 1 |

That is 11 configurations. With thread-MPI, mdrun starts the ranks (`-ntmpi`).
With an external MPI library the launcher that CMake found for the build
(`MPIEXEC_EXECUTABLE`, `MPIEXEC_NUMPROC_FLAG`) starts them, and its path and
SHA256 are part of the build provenance; a rank count above the number of
cores needs the oversubscription setting of that MPI library. Only the default
binary names (`gmx`, `gmx_d`, `gmx_mpi`, `gmx_mpi_d`) are found.
Rank counts and `-npme` are explicit, so mdrun fails
rather than choosing another layout. Under `-reprod` dynamic load balancing
stays off, which the log of each multi-rank run records.
Within each configuration, two independent 200-step `-reprod` runs and a
100-step run followed by an appended checkpoint restart to step 200 must have
identical nonempty TRR and EDR SHA256 hashes. Comparisons are within each layout;
results of different rank or thread counts are not compared with each other. CPU
work is explicit, and inherited `OMP_NUM_THREADS` is removed from child processes
in favor of explicit `-ntomp`. There is no wall-time stopping condition.

The multi-rank layouts reuse the checksummed corpus inputs only for this
identity check. Corpus v1 still permits one rank for benchmarks and scientific
validation; these runs are neither.

Working MDPs change only duration, output intervals (every ten steps), and the
first recorded corpus validation seed for `ld-seed` and `gen-seed`. They retain
the input timestep, interactions, cutoffs, precision and coupling algorithms.
These are short repeat/restart checks, not the corpus's long physical-validation
runs or performance measurements. No statistical threshold is changed.

Artifacts contain source/executable provenance, the environment record of the
benchmark helpers, what mdrun reports to have used in each configuration
(nonbonded kernel, pair-list setup, ranks, threads), build cache, corpus checksum,
resolved MDP, processed topology, TPR/checkpoints, raw TRR/EDR and logs, commands,
output hashes, and a JSON/Markdown result even after a caught setup/run failure.
Normal CI retains them for seven days. Missing, empty or unequal files fail.
For unequal files the error and `divergence-<run>.txt` in the folder of the
configuration name the first frame, and the first value in it, where the text
dumps of the two files differ. `gmx dump` prints six digits, so a smaller
difference is reported as not visible. Existing outputs are never silently
overwritten. A restart appends only after mdrun
validates the checkpoint and existing output files.

GPU, external MPI, double precision, more than four ranks, more than one
separate PME rank, dynamic load balancing, changing compiler/hardware,
signal-driven stopping and other integrators/features are outside this check.
See the user performance guide for the adaptive-choice audit and equivalence
tiers. This representative coverage does not close all of issue #30.
