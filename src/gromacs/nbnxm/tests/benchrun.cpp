/*
 * This file is part of the GROMACS molecular simulation package.
 *
 * Copyright 2026- The GROMACS Authors
 * and the project initiators Erik Lindahl, Berk Hess and David van der Spoel.
 * Consult the AUTHORS/COPYING files and https://www.gromacs.org for details.
 *
 * GROMACS is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public License
 * as published by the Free Software Foundation; either version 2.1
 * of the License, or (at your option) any later version.
 *
 * GROMACS is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with GROMACS; if not, see
 * https://www.gnu.org/licenses, or write to the Free Software Foundation,
 * Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA.
 *
 * If you want to redistribute modifications to GROMACS, please
 * consider that scientific software is very special. Version
 * control is crucial - bugs must be traceable. We will be happy to
 * consider code for inclusion in the official distribution, but
 * derived work must not be called official GROMACS. Details are found
 * in the README & COPYING files - if they are missing, get the
 * official version at https://www.gromacs.org.
 *
 * To help us fund GROMACS development, we humbly ask that you cite
 * the research papers on the package. Check out https://www.gromacs.org.
 */
/*! \internal \file
 * \brief
 * Tests the single kernel run that start-up kernel tuning times.
 *
 * \ingroup module_nbnxm
 */
#include "gmxpre.h"

#include "config.h"

#include <functional>

#include <gtest/gtest.h>

#include "gromacs/ewald/ewald_utils.h"
#include "gromacs/mdlib/gmx_omp_nthreads.h"
#include "gromacs/nbnxm/benchmark/bench_setup.h"
#include "gromacs/nbnxm/nbnxm_simd.h"

namespace gmx
{
namespace test
{
namespace
{

//! Prepares and runs the kernel \p kernel twice with \p coulombType
void runKernelTwice(const NbnxmBenchMarkKernels kernel,
                    const NbnxmBenchMarkCoulomb coulombType,
                    const int                   numPairsearchThreads = GMX_OPENMP ? 2 : 1,
                    const int                   numNonbondedThreads  = GMX_OPENMP ? 2 : 1)
{
    NbnxmKernelBenchOptions options;
    options.numThreads   = numNonbondedThreads;
    options.nbnxmSimd    = kernel;
    options.coulombType  = coulombType;
    options.ewaldcoeff_q = calc_ewaldcoeff_q(options.pairlistCutoff, 1e-5);

    gmx_omp_nthreads_set(ModuleMultiThread::Pairsearch, numPairsearchThreads);
    gmx_omp_nthreads_set(ModuleMultiThread::Nonbonded, numNonbondedThreads);

    std::function<void()> run;
    ASSERT_NO_THROW(run = prepareKernelBenchRun(2, options));
    EXPECT_NO_THROW(run());
    EXPECT_NO_THROW(run());
}

TEST(PrepareKernelBenchRunTest, RunsAvailableKernels)
{
    for (const auto coulombType : { NbnxmBenchMarkCoulomb::Pme, NbnxmBenchMarkCoulomb::ReactionField })
    {
        runKernelTwice(NbnxmBenchMarkKernels::SimdNo, coulombType);
        if (sc_haveNbnxmSimd4xmKernels)
        {
            runKernelTwice(NbnxmBenchMarkKernels::Simd4XM, coulombType);
        }
        if (sc_haveNbnxmSimd2xmmKernels)
        {
            runKernelTwice(NbnxmBenchMarkKernels::Simd2XMM, coulombType);
        }
    }
}

#if GMX_OPENMP
// The number of threads can be set separately for the two, see gmx_omp_nthreads.h
TEST(PrepareKernelBenchRunTest, RunsWithDifferentNumbersOfSearchAndNonbondedThreads)
{
    runKernelTwice(NbnxmBenchMarkKernels::SimdNo, NbnxmBenchMarkCoulomb::Pme, 8, 1);
    runKernelTwice(NbnxmBenchMarkKernels::SimdNo, NbnxmBenchMarkCoulomb::Pme, 1, 8);
}
#endif

} // namespace
} // namespace test
} // namespace gmx
