# Bromax continuous integration

All workflows run in `fabiobove-dr/bromax`; they never push to or open PRs
against upstream GROMACS. Tokens have read-only repository permissions and
checkout does not retain credentials. GitHub Actions requires no GitLab
runner, token or project. `ci.yml` is the PR/push control plane: feature branches run through
`pull_request`; only `main` runs on `push`, avoiding duplicate builds.
Superseded runs for a PR/ref are cancelled.

## Pull requests and main

`linux.yml` configures, builds the application and all built-in tests, then runs
CTest with GCC 13 and Clang 18 in Release and Debug. Additional GCC Release
configurations exercise thread-MPI disabled, external OpenMPI, and double
precision. These CPU jobs use FFTW and SIMD=None for portable coverage. One more
GCC Release job builds with AVX2_256, the only hosted coverage of the SIMD
kernels. It fails, as not run, on a processor without AVX2 and FMA. After CTest,
`check_simd.py` requires that kernel tests of both nonbonded layouts (4xM and
2xMM) were executed and that `mdrun` selects the expected layout; the simulation
tests then run again with 2xMM. All of these are correctness checks, not
performance benchmarks. OpenMPI permits local
oversubscription for tests on hosted runners, with binding disabled.

`build_cmake.yml` retains Windows x64/ARM64 and macOS Clang/OpenCL coverage.
Both build matrices are reusable workflows called after `quality.yml` passes.
The control plane always runs, including documentation-only PRs. The quality
checks classify the diff against the Bromax merge base; documentation-only
changes skip compiled-code jobs while reporting the stable `PR quality gate`
and `Bromax CI result` checks. Select the full displayed check names in branch
protection after the first run; never require an intentionally skipped matrix
job for documentation-only changes.

The `Evidence summary` job joins what the Linux and integrator jobs recorded
with `admin/evidence.py` into one table on the page of the run and into the
`evidence` artifact; see `docs/dev-manual/bromax-evidence.md`. It is not a
required check and `Bromax CI result` does not depend on it.

Changed C/C++ formatting uses the inherited `.gitattributes` selection and
clang-format 18.1.8. Copyright checks use `admin/copyright.sh`. Changed Python
uses the repository Black/flake8 configurations. Workflows are checked with
checksum-verified actionlint. Patches/logs are uploaded when checks fail.

When compiled-code checks are required, the CPU smoke job configures with
Clang 18 and builds the application/tests to generate headers and Ninja's actual
include-dependency database. It runs the `UnitTest` CTest label and clang-tidy
on changed translation units and transitive consumers of changed headers,
using the existing per-directory `.clang-tidy` settings. Diagnostics are
reported only for the changed files themselves, so inherited warnings in
unchanged headers or consumer sources do not block the PR. A header with more
than 100 consumers is analysed in an evenly spaced sample of 100 of them to
stay within the job timeout. A source whose `.clang-tidy` disables every check,
as in `src/gromacs/linearalgebra`, is skipped. The broader matrices run only after this gate. CPU analysis reports sources absent from its compile
database; it cannot replace CUDA/HIP/SYCL/OpenCL configuration checks. Compiler
cache entries are shared with the equivalent Linux Clang Release build.

Run helper tests locally with `python3 .github/scripts/test_pr_quality.py`.
`python3 .github/scripts/ci_timing.py <run id>...` prints the duration of every job
and of its longer steps for the given runs, as tab-separated rows, with the time
from the start of a run to the end of its last job. It needs an authenticated
`gh`. These are CI latencies; they say nothing about simulation performance.
The stable final check verifies that requested matrix coverage passed and that
only intentionally skipped jobs were skipped.

Compiler caches are separated by compiler/build mode and CMake configuration.
Each build resets the ccache counters, so the statistics step of a job shows the
hits and misses of that run only. Debug builds may keep 1 GB of objects, the
other builds 600 MB.
Linux jobs upload JUnit results, CTest output, configure/build/test logs and
CMake diagnostics for seven days, including failed runs. Windows/macOS jobs
retain CTest and CMake diagnostics.

## Scientific coverage and fixtures

The current source tree supplies unit/integration tests, including simulation
tests. Supplemental regression fixtures are the upstream GROMACS 2026.4
release archive from `https://ftp.gromacs.org/regressiontests/`, verified with
SHA256 by the native `tests/CMakeLists.txt` downloader. Its LGPL license and
provenance remain in the archive. The upstream GitHub regression-test mirror
is stale (2020); it is deliberately not used. Release fixtures are not claimed
to cover every new 2027 development feature. Updating the fixture version and
checksum requires a reviewed PR and compatibility tests.

These checks do not establish GPU correctness, physical/statistical
equivalence, or a performance baseline. Issues #22, #30 and #32 track those
additional guardrails. Do not infer backend validation from a CPU CI pass.

`integrator-validation.yml` runs the deterministic NVE integrator convergence
check. `ci.yml` calls it after the quality gate, and `Bromax CI result` fails
unless it succeeded. `needs_integrator` in `.github/scripts/pr-quality.py`
decides when it applies: always, except for changes confined to documentation,
unit-test sources and reference data, and directories that the `gmx` executable
does not use. An unknown path runs it.

`physical-validation.yml` runs five seeded replicates of the NVT/NPT ensemble
and kinetic-energy checks every Saturday at 04:41 UTC and on manual dispatch,
never on PRs, and is not a merge gate. See `admin/physical-validation/README.md`
for how to read it.

## Inherited clang-tidy baseline

The PR gate checks changed code. It is **not** a statement that the tree is
free of clang-tidy findings. An informational audit of `main` at `aedf63633e`
(2026-12-25, Clang 18.1.3, CPU-only thread-MPI compilation database without
SIMD, the 1686 translation units outside `src/external`, all headers reported)
found 1270 distinct locations:

| Location | Count | Classification |
| --- | --- | --- |
| Vendored colvars, PLUMED, thread_mpi, Boost STL interfaces, scope_guard | 576 | Third-party style. Not reformatted, to keep import provenance. |
| Generated `config.h` | 229 | `cppcoreguidelines-macro-to-enum` on generated macros. Tooling. |
| Generated selection `parser.cpp` and `scanner.cpp` | 131 | Bison/Flex output. Tooling. |
| Project headers, checks enabled only by other directory configurations | 276 | Style, mostly `readability-identifier-length` in the legacy vector headers. |
| Project files, checks enabled by `src/.clang-tidy` | 58 | Listed below. |

The 58 project findings were: 30 `readability-redundant-inline-specifier`
(style), 18 `cppcoreguidelines-virtual-class-destructor` on interface classes
with a protected virtual destructor (style), 4
`cppcoreguidelines-missing-std-forward`, 2
`readability-avoid-return-with-void-value` and one each of
`misc-redundant-expression` (a configuration constant that is trivially
redundant in a CPU build), `bugprone-forward-declaration-namespace`,
`google-build-namespaces`, `readability-identifier-length` and
`cppcoreguidelines-avoid-non-const-global-variables`. None is a demonstrated
correctness defect. The four forwarding findings are converting view
constructors (`ArrayRef`, `ArrayRefWithPadding`, `SimdArrayRef`,
`makeCheckpointArrayRef`) that must not consume their source; they carry a
justified `NOLINTNEXTLINE`. The others remain and are reported when a PR
changes the file that contains them. GPU-only sources are outside this
compilation database and were not audited.

Reproduce with a Clang 18 build directory:
`run-clang-tidy-18 -p build -header-filter='.*' -quiet '^<source>/(?!src/external/)'`.

## Manual and scheduled checks

Run `gh workflow run ci.yml --repo fabiobove-dr/bromax` for quality gates,
the full matrices, Clang ASAN/UBSAN builds and Sphinx documentation. The weekly
03:23 UTC Monday run exercises the quality gates and broader Linux checks.
Direct manual `linux.yml` runs remain available for isolated diagnosis. Windows/macOS builds can be triggered with
`gh workflow run build_cmake.yml --repo fabiobove-dr/bromax`.

GPU tests require a separately approved hardware runner; no untrusted PR code
is sent to self-hosted machines by these workflows. GitLab-only configuration, templates and upstream dispatch scripts have been
removed after the retained checks passed; shared build/test helpers remain.

For local Linux reproduction, use the configure/build/test commands in
`linux.yml`; set the corresponding compiler and configuration values. Run
`actionlint .github/workflows/*.yml` after editing workflows. Check fixture
download behavior with `cmake -S . -B build -DREGRESSIONTEST_DOWNLOAD=ON`.

Workflow syntax and concurrency follow the official GitHub documentation:
https://docs.github.com/en/actions/reference/workflows-and-actions/workflow-syntax
and https://docs.github.com/en/actions/how-tos/write-workflows/choose-when-workflows-run/control-workflow-concurrency.
