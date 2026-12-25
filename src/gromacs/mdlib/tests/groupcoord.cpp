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
 * Tests that collective group positions stay whole across periodic image changes.
 *
 * \ingroup module_mdlib
 */
#include "gmxpre.h"

#include "gromacs/mdlib/groupcoord.h"

#include <array>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "gromacs/mdtypes/md_enums.h"
#include "gromacs/pbcutil/pbc.h"
#include "gromacs/utility/arrayref.h"
#include "gromacs/utility/mpicomm.h"
#include "gromacs/utility/stringutil.h"
#include "gromacs/utility/vec.h"
#include "gromacs/utility/vectypes.h"

#include "testutils/testasserts.h"

namespace gmx
{
namespace test
{
namespace
{

/*! \brief Moves a whole three-atom group through the box and checks the collective positions
 *
 * The local coordinates are put in the box every \p wrapInterval steps, as
 * mdrun does at search steps. The shifts are updated at every call, as
 * essential dynamics does, so the result must not depend on \p wrapInterval.
 */
void checkGroupStaysWhole(const matrix box, const int wrapInterval)
{
    // The group is a subset of the local atoms, in a different order
    const std::array<int, 3> localAtomIndices = { 4, 1, 3 };
    const std::array<int, 3> collectiveIndex  = { 0, 1, 2 };
    const int                numGroupAtoms    = 3;

    // A whole group straddling the upper x and y box faces
    std::vector<RVec> xWhole = { { 4.9, 3.95, 1.0 }, { 5.05, 4.1, 1.1 }, { 4.8, 4.05, 0.9 } };

    std::vector<RVec> xLocal(6, { 1.0, 1.0, 1.0 });
    for (int i = 0; i < numGroupAtoms; i++)
    {
        xLocal[localAtomIndices[i]] = xWhole[i];
    }
    put_atoms_in_box(PbcType::Xyz, box, xLocal);

    // As for essential dynamics, the reference starts whole and the shifts start at zero
    std::vector<RVec> xOld = xWhole;
    std::vector<RVec> xCollective(numGroupAtoms);
    std::vector<IVec> shifts(numGroupAtoms, { 0, 0, 0 });
    std::vector<IVec> extraShifts(numGroupAtoms);

    const MpiComm mpiComm(MpiComm::SingleRank{});
    // Move 1.5 box lengths forward along x and y, then back, with small
    // internal motion, so every atom changes its periodic image repeatedly.
    const int  numSteps  = 120;
    const RVec stepDrift = { 0.125, 0.1, -0.03 };
    for (int step = 0; step < numSteps; step++)
    {
        const real direction = (step < numSteps / 2) ? 1.0 : -1.0;
        for (int i = 0; i < numGroupAtoms; i++)
        {
            const RVec displacement =
                    direction * stepDrift + RVec{ 0.0, 0.0, real(0.01) * ((i + step) % 3 - 1) };
            xWhole[i] += displacement;
            xLocal[localAtomIndices[i]] += displacement;
        }
        if (step % wrapInterval == 0)
        {
            put_atoms_in_box(PbcType::Xyz, box, xLocal);
        }

        communicate_group_positions(mpiComm,
                                    as_rvec_array(xCollective.data()),
                                    as_ivec_array(shifts.data()),
                                    as_ivec_array(extraShifts.data()),
                                    TRUE,
                                    as_rvec_array(xLocal.data()),
                                    numGroupAtoms,
                                    numGroupAtoms,
                                    localAtomIndices.data(),
                                    collectiveIndex.data(),
                                    as_rvec_array(xOld.data()),
                                    box);

        SCOPED_TRACE(formatString("step %d, wrap interval %d", step, wrapInterval));
        for (int i = 0; i < numGroupAtoms; i++)
        {
            EXPECT_REAL_EQ_TOL(xCollective[i][XX], xWhole[i][XX], absoluteTolerance(1e-4));
            EXPECT_REAL_EQ_TOL(xCollective[i][YY], xWhole[i][YY], absoluteTolerance(1e-4));
            EXPECT_REAL_EQ_TOL(xCollective[i][ZZ], xWhole[i][ZZ], absoluteTolerance(1e-4));
        }
    }
}

TEST(GroupCoordTest, GroupStaysWholeWhenWrappedEveryStep)
{
    const matrix box = { { 5, 0, 0 }, { 0, 4, 0 }, { 0, 0, 3 } };
    checkGroupStaysWhole(box, 1);
}

TEST(GroupCoordTest, GroupStaysWholeIndependentlyOfTheWrapInterval)
{
    const matrix box = { { 5, 0, 0 }, { 0, 4, 0 }, { 0, 0, 3 } };
    checkGroupStaysWhole(box, 10);
    checkGroupStaysWhole(box, 7);
}

TEST(GroupCoordTest, GroupStaysWholeInTriclinicBox)
{
    const matrix box = { { 5, 0, 0 }, { 1, 4, 0 }, { 0.5, -1, 3 } };
    checkGroupStaysWhole(box, 1);
    checkGroupStaysWhole(box, 10);
}

} // namespace
} // namespace test
} // namespace gmx
