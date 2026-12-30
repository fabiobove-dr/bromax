# Contributing to Bromax

Bromax is an independent fork of [GROMACS](https://www.gromacs.org). Most of the
code is the work of the [GROMACS developers](AUTHORS). They do not maintain
Bromax and do not support it, so please bring questions about Bromax here.

[AGENTS.md](AGENTS.md) has the technical rules, for people and for coding
agents. This page is the short way in and does not add rules of its own.

## Report something

Use the [issue forms](https://github.com/fabiobove-dr/bromax/issues/new/choose).
Try to repeat an error with the GROMACS release closest to your version. If it is
there too, it is probably a GROMACS error; tell us, and report it to
[GROMACS](https://gitlab.com/gromacs/gromacs/-/issues) under their rules.

Issues are public. Do not attach unpublished structures or trajectories,
credentials, or data that you may not share. A small public system that shows
the same problem is the best input.

## Change something

1. Open an issue first, unless the change is small and obvious.
2. Fork this repository and branch from its updated `main`.
3. Build and test the modules you changed. The tool needs CMake, Ninja, Python
   and FFTW, and works on Linux only:

   ```sh
   python3 admin/dev.py test
   ```

   [Presets and local loop](docs/dev-manual/build-system.rst) describes it.
   `admin/dev.py bisect` finds the commit that broke a test.
4. Open a pull request to `main` of `fabiobove-dr/bromax`, one topic each, and
   fill in the template. It is merged as one commit after the checks pass.

What a change needs depends on what it touches:

| Change | Needed |
| --- | --- |
| Documentation | Nothing to build |
| Behavior | A test that fails without the change |
| Results of a simulation | The [equivalence](docs/user-guide/bromax-performance-accuracy.rst) you claim, bitwise, numerical or statistical, and the check that shows it |
| Speed | Repeated runs before and after, with workload, hardware and build; see [benchmarks](admin/benchmarks/README.md). A result without a gain is worth reporting too |
| GPU code | The [local GPU check](admin/gpu/README.md), because the hosted checks have no GPU |
| Code taken from GROMACS or elsewhere | The original commit and authors, and a compatible license; see the [upstream policy](docs/dev-manual/bromax-upstream.md) |

Contributions are under the license of the project, LGPL 2.1 or later.

Bromax does not send its changes to GROMACS. If you want your own work to go
there, propose it yourself, following the GROMACS
[contribution guide](https://manual.gromacs.org/current/dev-manual/contribute.html).
Tools and agents must never do so on their own.

## Work done with AI tools

Such tools are welcome for reviews, tests and code. The person who opens the
pull request answers for all of it:

- Read and understand the change before you submit it.
- Run the checks you report. Never submit test results, timings or references
  that a tool wrote without producing them.
- Check citations, and the origin and license of the code.
- Say in the pull request when a tool did a substantial part. Prompts and
  private research data are not needed.

## Citing

Work that uses Bromax cites the commit and the GROMACS papers. See
[Citation](README.md#citation).
