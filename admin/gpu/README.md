# CUDA qualification

`qualify.py` checks a CUDA build on the GPU of a local machine. Hosted CI has no
GPU and does not compile CUDA, so a pull request that touches GPU code needs this
run in addition to the hosted checks. It says nothing about speed.

```sh
python3 -m unittest discover -s admin/gpu
python3 admin/gpu/qualify.py --build build/cuda --output qualification
```

Build the preset `cuda` with the targets `all tests` first. Run only a commit that
was reviewed: the build and its tests run with the rights of the user on the machine
that has the GPU. Never run it for pull requests of others automatically. In a
container, pass the GPU (`docker run --gpus all`), mount the source and the build at
the paths they were configured with, and give the identity of the image with
`--image "$(docker image inspect --format '{{.Id}}' <image>)"`.

A complete run took 4.5 minutes on an RTX 4070 Laptop, of which the GPU tests took
four. `--no-tests` leaves them out while looking for a failure; the result is then
`incomplete`.

## What it checks

The three cases of the [canonical corpus](../../tests/corpus/README.md) run on one
rank with two OpenMP threads. `PLACEMENTS` in `qualify.py` lists where each case has
its nonbonded, PME, bonded and update work.

| Check | Content | Limit |
| --- | --- | --- |
| `gpu-tests` | CTest labels `QuickGpuTest` and `SlowGpuTest` with `GMX_TEST_REQUIRED_NUMBER_OF_DEVICES=1`; they include perturbed charges and the kernels with neutral atoms | the tests' own |
| `<case>/<placement>/forces` | forces, potential energy terms and virial of step 0 against the CPU | forces 5e-4, energies 5e-5, relative to the value or to 100 kJ/mol(/nm); virial 5e-5 of its largest element |
| `<case>/<placement>/path` | 200 steps twice, and once restarted at step 100; the energies of the five frames of each path against a CPU rerun of the same coordinates | energies as above |
| `<case>/<placement>/<tool>` | 20 steps under `memcheck`, `initcheck`, `synccheck` and `racecheck` of Compute Sanitizer | no report |

The limits for forces and energies are those of `FreeEnergyReferenceTest`, whose
references hold for CPU and GPU. The one for the virial is that for energies.

The log of each run has to state that the work was on the GPU, and that no other work
was. For CUDA Graph the time table has to count graph launches.

## Results

`result.json` has one entry for each planned check, `summary.md` the same as a table.
The build identity is that of the [CPU check](../reproducibility/README.md): clean
sources, matching commit, loaded libraries with hashes; `device` adds the GPU and the
driver.

- `pass`, `fail`: as they say. Anything that goes wrong in a check is a `fail`.
- `unsupported`: `mdrun` refused the placement with the expected message, for example
  PME on the GPU for a case with Lennard-Jones PME. Another message is a `fail`.
- `not-run`: no GPU, no sanitizer, or left out with `--no-tests`.

The whole is `passed` only if every check is `pass` or `unsupported`, and
`incomplete` if one did not run. Everything except `passed` has the exit code 1.
`admin/evidence.py collect --cuda qualification=result.json` adds it to the evidence
file, in place of the `cuda/qualification` that the CI reports as `not-run`.

Reproducibility is recorded and not required. `mdrun` refuses `-reprod` with
nonbonded work on a GPU, so there is no bitwise tier to check: `repeat identical` and
`restart identical` say whether the files happened to be equal.

One `memcheck` report is known and does not fail: a single allocation that cuFFT keeps
until the context is reset, which a program without Bromax shows too (#44). A second
report, or one that does not come from cuFFT, fails.

## Limits

One GPU, one rank, mixed precision, CUDA. No statement about several GPUs, PME
decomposition, other architectures, HIP or SYCL. Neutral atoms next to charged ones
are covered by the unit tests, not by a case here.
