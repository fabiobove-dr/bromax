# Bromax reachability inventory

This is the inventory requested by
[#13](https://github.com/fabiobove-dr/bromax/issues/13): code and tooling that
Bromax could remove or build more narrowly, with the evidence for each group.
Nothing is removed here. Proven removals are tracked in focused follow-up
issues.

## Method

`admin/reachability.py` measures link-time reachability. Each configuration is
built with static libraries, one section per function and linker garbage
collection. A global function of `libgromacs` is reachable when it survives in
`gmx` or in at least one test executable. A function is reported only when it
is unreachable in **every** configuration that defines it, so code used by one
precision, parallelization or backend is kept.

The builds use `-O0`. With optimization, a function that is called only inside
its own source file is inlined and its unused out-of-line copy looks dead: the
first `-O3` measurement of the CPU configuration reported 1424 functions, the
`-O0` build 908.

Baseline: `main` at `abdf9a028a`, GCC 13.3, CUDA 13.0, Ubuntu 24.04 container,
measured on 2026-12-25.

| Configuration | Options that differ |
| --- | --- |
| `cpu` | mixed precision, `GMX_SIMD=AVX2_256`, thread-MPI, FFTW |
| `double` | double precision, `GMX_SIMD=None`, thread-MPI |
| `mpi` | external MPI (OpenMPI) |
| `serial` | no MPI, no OpenMP |
| `fftpack` | `GMX_FFT_LIBRARY=fftpack` |
| `cuda` | `GMX_GPU=CUDA`, thread-MPI |
| `cudampi` | `GMX_GPU=CUDA`, external MPI |

All seven use the internal BLAS/LAPACK, because the container has no external
one. Without it those sources are not compiled at all.

## Result

864 global functions in 266 sources are unreachable in every configuration
that defines them (0.48 MB of unoptimized code):

| Where | Functions | Sources without any reachable function |
| --- | --- | --- |
| Internal BLAS/LAPACK | 89 | 89 of 217 |
| Vendored libraries in `src/external` | 378 | 3 (thread-MPI) |
| Other Bromax sources | 397 | 1 |

The 89 internal BLAS/LAPACK routines have since been removed
([#62](https://github.com/fabiobove-dr/bromax/issues/62)). The same seven
builds of that change report 775 functions in 177 sources, no source without a
reachable function in the two BLAS/LAPACK directories, and no new candidate.

### 1. Safe to remove

- **89 internal BLAS/LAPACK routines** (3 BLAS, 86 LAPACK), mainly the singular
  value decomposition chain. No reachable internal routine called them and no
  source outside the two directories named them. In the mixed-precision `-O3`
  build they were 404 kB of 10.3 MB of global function text (3.9%) and 19.5 s
  of 1910 s of compile CPU time, measured once. Removed in
  [#62](https://github.com/fabiobove-dr/bromax/issues/62).
- **68 functions without callers** in other Bromax sources (two precision
  variants count twice), about 11 kB of unoptimized code; the gain is
  maintenance, not size. Reviewed in
  [#63](https://github.com/fabiobove-dr/bromax/issues/63):
  - 52 removed (38 names): free functions such as `gmx_sparsematrix_print`,
    `opt2parg_enum`, `xvgr_box` and `gmx_mtop_nres`, twelve `gmx_fio_doe_*`
    and `gmx_fio_ndoe_*` serializers with their unused wrapper macros, and
    one private member function. None was declared in an installed header.
  - 16 kept. `gmx_wallcycle::checkStart` and `checkStop` are called when
    `DEBUG_WCYCLE` is set. `gmx_set_error_handler` is the only way to replace
    the fatal error handler. `logHardwareDetectionWarnings` is the only
    reader of the warnings that device detection collects, so its missing
    caller is a question about diagnostics, not dead code. The other twelve
    are public member functions that complete a class interface
    (`SurfaceAreaCalculator` setters, `StatePropagatorData` and `AtomProxy`
    accessors, `ModularSimulatorAlgorithmBuilderHelper` registration
    functions, `TextTableFormatter` and `WarningHandler` helpers); removing
    them would only add divergence from upstream.

### 2. Build redundancy

Needed in some configurations, compiled in more:

- 112 of the remaining 128 internal BLAS/LAPACK sources are reachable in one
  precision only: the mixed-precision build compiles 52 routines it cannot
  call (231 kB, 12 s of compile CPU time), the double-precision build 60. No
  follow-up issue: the cost is small and only exists without external
  BLAS/LAPACK.
- `gpu_utils/gpueventsynchronizer_helpers.cpp` and
  `mdlib/constraint_gpu_helpers.cpp` are compiled in CPU-only builds, where
  nothing calls them.
- `nbnxm/pairlist_simd_kernel.cpp` and `pbcutil/pbc_simd.cpp` are compiled
  with `GMX_SIMD=None`, where they are empty of reachable code.
- Three thread-MPI sources (`errhandler.cpp`, `lock.cpp`, `tmpi_malloc.cpp`)
  are compiled without thread-MPI.

The last three items are a few kilobytes each. They are listed for
completeness, not as work to schedule.

### 3. Legacy fork infrastructure

Removed in [#64](https://github.com/fabiobove-dr/bromax/issues/64):

- `admin/ccache-wrapper-c.in`, `admin/ccache-wrapper-cxx.in`, `admin/iwyu.sh`
  and `admin/iwyu.imp` had no reference anywhere in the tree.
- `CTestConfig.cmake` only configured dashboard submission to the upstream
  CDash server. Local `ctest` runs, including `ctest -D ExperimentalTest`, do
  not need it.

`admin/ci-scripts/` and `admin/containers/` have no workflow caller either,
but `github-actions.rst` documents them as retained on purpose, so they are
not candidates.

### 4. Keep

Unreachable in these builds, but not dead:

- **Vendored libraries**: Colvars (197 functions), TNG (126), thread-MPI (43),
  XDR (12). They are upstream code with their own API surface; trimming them
  would make every upstream synchronization harder.
- **Public API**: 73 functions are named in `api/`, `python_packaging/` or the
  analysis template. gmxapi and nblib need shared libraries and are not linked
  in these builds. `AnalysisDataDisplacementModule` has no user in the tree
  but is an installed legacy API header.
- **Special member functions and operators**: 142, typically copy or move
  operations and base-object constructors the compiler emits.
- **Optional features these builds do not enable**: 39 functions in H5MD, CP2K
  QM/MM, Colvars and NN-potential options, NVSHMEM, GPU interface stubs, and
  the generated selection scanner.
- **75 functions whose name also occurs in other sources**: overloads or
  backend-specific callers. They need a case-by-case review before any claim.

False positives that the build matrix removed:

- `fft/fft.cpp` (`gmx_fft_transpose_2d`) is unreachable with FFTW and CUDA and
  used by the FFTPACK backend.
- The GPU-aware MPI functions of halo exchange and PME-PP communication are
  unreachable with thread-MPI and used in the `cudampi` build.
- 396 host-side functions of CUDA sources disappeared from the `cuda` result
  once those sources were also compiled without inlining.

## Baseline and repeated audit

`admin/reachability-baseline.json` holds the state of every function that is
unreachable somewhere, for `main` at `10073e1686`, measured on 2026-12-29 with
GCC 13.3 and CUDA 13.0. It covers the seven configurations above and `api`, a
build with shared libraries that shows what gmxapi and nblib need. For it, `scan`
links `libgromacs` again with only the functions exported that those libraries
import, so garbage collection keeps these and everything they call.
Together they give 687 unreachable functions; the `api` build removes 8 false
positives. `reachability.py compare` lists what is new since the baseline and
sorts it:

| Class | In the baseline | Before a removal |
| --- | --- | --- |
| vendored | 378 | not a candidate |
| special member or operator | 125 | not a candidate, usually emitted by the compiler |
| public API | 74 | not a candidate without a decision about the API |
| named in other sources | 42 | read these sources: overload, other backend or real caller |
| optional feature | 30 | build that feature |
| generated | 14 | not a candidate |
| no caller found | 24 | check headers, macros and the reasons under [Safe to remove](#1-safe-to-remove) |

The classes come from names and paths. They order the review and prove nothing.
The audit is advisory and not part of CI. One configuration, for example `cpu`,
is enough for a routine check, such as after an upstream import. Update the
baseline when all eight were measured.

Of the functions without a caller, three were removed after the measurement: `xdr_real`,
`xdr3drcoord` and `pullCheckPbcWithinGroups`. Nothing in the tree has called them
for years, and the review in #63 did not list them. The others stay:
`gmx_run_cmain` and `runCommandLineModule` are documented for programs that use
the library, `setUmbrellaGridpointToGridpoint` is called by an inline function in
a header, and the rest are the member functions kept in #63.

## Duplicated code

Measured at the same commit with PMD CPD 7.31.0, for 2179 handwritten sources
(no vendored or generated code, SIMD kernels or tests) and blocks of at least
100 tokens. Without the internal BLAS/LAPACK there are 350 blocks. Most of the
repeated code is in ARPACK, in SIMD implementations for different instruction
sets, and in the HIP and SYCL versions of PME, which differ on purpose or
came from a translation.

The largest blocks outside these groups were compared line by line:

| Code | Lines | Result |
| --- | --- | --- |
| `gmx_order.cpp`, `gmx_hydorder.cpp`: tetrahedral order | 86 | Same outline, but different grids and output, and no tests. Not merged. |
| `mimic.cpp`, `rerun.cpp`: setup of the simulator | 114 | Almost identical. Upstream keeps the simulators separate, and merging them would make each upstream import harder. |
| `surfacearea.cpp`: two parts of the dodecahedron points | 79 | Same steps with other names within one function. Stable code; the gain is small. |
| `bonded.cpp`: end of the dihedral functions | 40 | Short sequence of calls in kernels. Not merged. |

No duplicate is worth a pull request now. The same sources have 16,068
functions, 131 of them with a cyclomatic complexity above 50 (lizard), led by
`do_md` (359), `check_ir` (315) and `gmx_trjconv` (247). These numbers describe
the code; there is no target for them.

```
git ls-files src api | grep -E '\.(cpp|h|cu|cuh|clh|cl)$' \
    | grep -vE '^src/external|kernels_simd_|/tests/|_test' \
    | xargs grep -LE 'automatically generated|generated by|Do not edit' > files.txt
pmd cpd --minimum-tokens 100 --language cpp --file-list files.txt --format csv \
    --no-fail-on-violation --no-fail-on-error
lizard -l cpp -f files.txt --csv
```

## Limits

- Not built: SYCL, HIP and OpenCL (no toolkit on the machine; OpenCL failed at
  configuration), external BLAS/LAPACK, MKL, other SIMD levels, HDF5, CP2K,
  PLUMED, libtorch, MiMiC, and clients outside the tree. The first inventory did
  not cover gmxapi and nblib either; the `api` build does.
  A candidate must be checked by source search against these before removal.
- Only global functions are counted. Unused static functions are already
  compiler warnings; unused inline functions, templates and data are not seen.
- A virtual function is reachable whenever its class is, even if never called.
- The byte counts come from `-O0` objects unless stated otherwise and from one
  local build. They size the inventory; they are not performance claims.

## Reproducing

Configure each build as described at the top of `admin/reachability.py`, build
the `all` and `tests` targets, then:

```
python3 admin/reachability.py scan <build-dir> <name>.json
python3 admin/reachability.py summary cpu.json double.json mpi.json ...
python3 admin/reachability.py baseline <commit> cpu.json ... > admin/reachability-baseline.json
python3 admin/reachability.py compare cpu.json
python3 admin/reachability.py selftest
```

`summary` prints the tables above and, on its last line, the full candidate
list as JSON. For `api`, configure with `-DBUILD_SHARED_LIBS=ON` and without the
linker option. Each of the eight builds took 4 to 7 minutes on eight efficiency
cores of a laptop in use, with 1 to 8 GB of disk space.
