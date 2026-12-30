# Bromax

<!-- Modified for Bromax since 2026-10-12, see the Git history for the date of each change. -->

[![CI of main](https://github.com/fabiobove-dr/bromax/actions/workflows/ci.yml/badge.svg?branch=main)](https://github.com/fabiobove-dr/bromax/actions/workflows/ci.yml?query=branch%3Amain)
[![License: LGPL 2.1 or later](https://img.shields.io/badge/license-LGPL--2.1--or--later-blue)](COPYING)
![Platform: Linux](https://img.shields.io/badge/platform-Linux-lightgrey)
![Status: experimental](https://img.shields.io/badge/status-experimental-orange)

An independently maintained fork of [GROMACS](https://www.gromacs.org) for
benchmark-driven work on molecular dynamics performance, numerical
verification and maintainability.

> **Bromax is not an official GROMACS release and is not endorsed by the
> GROMACS authors.** For production work use
> [official GROMACS](https://manual.gromacs.org/current/download.html).

## Built on GROMACS

Almost all of this code is GROMACS, the work of the
[GROMACS developers](AUTHORS) and the project initiators Erik Lindahl, Berk
Hess and David van der Spoel. Bromax started from a development version of
GROMACS 2027 and imports later changes under a
[written policy](docs/dev-manual/bromax-upstream.md).

- GROMACS: [website](https://www.gromacs.org),
  [source](https://gitlab.com/gromacs/gromacs),
  [manual](https://manual.gromacs.org), [user forum](https://forums.gromacs.org)
- [Papers to cite](#citation)
- [License](COPYING) and [what Bromax does to respect it](docs/dev-manual/bromax-attribution.md)

Please do not ask the GROMACS developers for help with Bromax. Use the
[Bromax issues](https://github.com/fabiobove-dr/bromax/issues).

## Goals

- Make simulations faster only where a repeated measurement shows it, and
  publish the results that show no gain too.
- Keep the requested precision, time step, cut-offs, PME accuracy and
  integrators. Speed never comes from a silent change of the model.
- Find and fix errors, and check the results automatically.

Bromax does not aim to replace GROMACS, to rename its programs or to change its
file formats. Linux is the only supported platform.

## State of the project

There is no release and no version number yet. `main` is a development version.

### Speed

**With default settings, ordinary systems run at the speed of GROMACS.** On a
published membrane system (`benchMEM`, 82,000 atoms) no speedup over GROMACS
2026.4 was found. These changes help where they apply, compared with the GROMACS
commit that Bromax started from:

| Change | Where it applies | Median gain |
| --- | --- | --- |
| [PME grids of 90, 180 and 360 points](https://github.com/fabiobove-dr/bromax/pull/77) | GPU, a box that needs such a grid | 4 % |
| [PME tuning also tries the next finer grid](https://github.com/fabiobove-dr/bromax/pull/82) | GPU, from 52 to 56 points | 6 % |
| [PME skips atoms without charge](https://github.com/fabiobove-dr/bromax/pull/81) | CUDA, artificial systems with a quarter to half of the atoms neutral | 4 to 9 % |
| [Kernel choice at start-up](https://github.com/fabiobove-dr/bromax/pull/78), opt-in with `GMX_NBNXM_SIMD_AUTOTUNE` | CPU only, one CPU model | 6 % |

All timings come from one laptop (Core i7-13700HX, RTX 4070 Laptop). They show
what to work on and are not release benchmarks. The
[evidence ledger](docs/dev-manual/bromax-evidence.md) has the workloads,
commits, spread and the experiments that found nothing.

### Correctness

Fixes include the Verlet buffer of scalar kernels, periodic shifts in essential
dynamics, restarts of `md-vv` with changing lambda, a GPU memory leak in PME
tuning, and reading of damaged trajectory, energy, checkpoint and run input
files.

| Checked | When |
| --- | --- |
| Unit, integration and regression tests with GCC and Clang, in mixed and double precision, with thread-MPI and MPI | every pull request that changes code |
| Identical results of repeated and restarted CPU runs with `-reprod` | every pull request that changes code |
| Energy convergence of the integrators | every pull request that can affect `gmx` |
| Ensembles of temperature and pressure coupling, a statistical test | weekly |
| CUDA | by hand, on [one local GPU](admin/gpu/README.md) |

The CI badge covers the pull request checks. It says nothing about GPUs or about
the scientific validity of a particular simulation. HIP, SYCL and OpenCL code is
inherited from GROMACS and not tested here.

### Planned

The [roadmap](https://github.com/fabiobove-dr/bromax/issues/107) and the
[workplan](docs/dev-manual/bromax-workplan.md) list what is open.

## Build on Linux

On Ubuntu 24.04, for the CPU:

```sh
sudo apt install build-essential cmake git libfftw3-dev python3
git clone https://github.com/fabiobove-dr/bromax.git
cd bromax
cmake -S . -B build -DCMAKE_INSTALL_PREFIX="$HOME/bromax"
cmake --build build --parallel "$(nproc)"
cmake --install build
```

The program keeps the name `gmx`. Install it in a directory of its own, as above,
so that it does not overwrite an official GROMACS, and check which one runs:

```sh
source "$HOME/bromax/bin/GMXRC"
gmx --version
```

The version contains `bromax`. To build and run the tests as well:

```sh
cmake --build build --parallel "$(nproc)" --target check
```

For an NVIDIA GPU add `-DGMX_GPU=CUDA` to the first `cmake` command. Hosted
checks do not cover this build, so [qualify it](admin/gpu/README.md) on your own
GPU. All other options are in the
[GROMACS installation guide](https://manual.gromacs.org/current/install-guide/index.html);
its source for this version is in [docs/install-guide](docs/install-guide/index.rst).

## Contributing

Report errors and ideas in the
[issues](https://github.com/fabiobove-dr/bromax/issues) and send
[pull requests](https://github.com/fabiobove-dr/bromax/pulls) to `main` of this
repository, one topic each. Changes to simulations need tests and numerical
validation, and claims about speed need repeated measurements before and after.
[CONTRIBUTING.md](CONTRIBUTING.md) explains how, and [AGENTS.md](AGENTS.md) has
the full rules, for people and for coding agents.

Bromax takes changes from GROMACS and does not send branches or pull requests
there.

## Citation

If you use Bromax, cite the commit you used and the GROMACS papers. GROMACS is
mainly funded by academic research grants, and citations support it.
[CITATION.cff](CITATION.cff) has the metadata for both.
[CITATION-GROMACS.cff](CITATION-GROMACS.cff) is the unchanged citation file of
GROMACS 2026.3, for work that uses that release.

- H. J. C. Berendsen, D. van der Spoel and R. van Drunen.
  GROMACS: A message-passing parallel molecular dynamics implementation.
  Comp. Phys. Comm. 91, 43-56 (1995).
  <https://doi.org/10.1016/0010-4655(95)00042-E>
- B. Hess, C. Kutzner, D. van der Spoel and E. Lindahl.
  GROMACS 4: Algorithms for highly efficient, load-balanced, and scalable
  molecular simulation.
  J. Chem. Theory Comput. 4, 435-447 (2008).
  <https://doi.org/10.1021/ct700301q>
- S. Pronk, S. Páll, R. Schulz, P. Larsson, P. Bjelkmar, R. Apostolov,
  M. R. Shirts, J. C. Smith, P. M. Kasson, D. van der Spoel, B. Hess and
  E. Lindahl.
  GROMACS 4.5: a high-throughput and highly parallel open source molecular
  simulation toolkit.
  Bioinformatics 29, 845-854 (2013).
  <https://doi.org/10.1093/bioinformatics/btt055>
- S. Páll, M. J. Abraham, C. Kutzner, B. Hess and E. Lindahl.
  Tackling Exascale Software Challenges in Molecular Dynamics Simulations with
  GROMACS.
  In S. Markidis and E. Laure (Eds.), Solving Software Challenges for Exascale,
  Lecture Notes in Computer Science 8759, 3-27 (2015).
  <https://doi.org/10.1007/978-3-319-15976-8_1>
- M. J. Abraham, T. Murtola, R. Schulz, S. Páll, J. C. Smith, B. Hess and
  E. Lindahl.
  GROMACS: High performance molecular simulations through multi-level parallelism
  from laptops to supercomputers.
  SoftwareX 1, 19-25 (2015).
  <https://doi.org/10.1016/j.softx.2015.06.001>

## License

GROMACS and Bromax are free software under the GNU Lesser General Public
License, version 2.1 or later, without any warranty; see [COPYING](COPYING).
Libraries bundled in `src/external` have their own licenses.

The GROMACS authors ask the following of everyone who distributes a modified
version or uses part of GROMACS in another program, and it holds for copies of
Bromax too:

> Scientific software is a little special compared to most other programs. Both
> you, we, and all other GROMACS users depend on the quality of the code, and when
> we find bugs (every piece of software has them) it is crucial that we can correct
> it and say that it was fixed in version X of the file or package release. For the
> same reason, it is important that you can reproduce other people's result from a
> certain GROMACS version.
>
> If you still want to distribute a modified version or use part of GROMACS in your
> own program, remember that the entire project must be licensed according to the
> requirements of the LGPL v2.1 license under which you received this copy of
> GROMACS. We request that it must clearly be labeled as derived work. It should not
> use the name "official GROMACS", and make sure support questions are directed to
> you instead of the GROMACS developers. Sorry for the hard wording, but it is meant
> to protect YOUR research results!
