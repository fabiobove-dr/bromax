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
 * Tests the automatic choice of PME grid sizes.
 *
 * \ingroup module_fft
 */
#include "gmxpre.h"

#include "gromacs/fft/calcgrid.h"

#include <vector>

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include "gromacs/utility/real.h"
#include "gromacs/utility/vectypes.h"

namespace gmx
{
namespace test
{
namespace
{

//! Returns the grid size chosen for a cubic box that needs at least \p minSize points
int chosenGridSize(const int minSize)
{
    const real spacing = 0.1;
    const real length  = (minSize - 0.5) * spacing;
    matrix     box     = { { length, 0, 0 }, { 0, length, 0 }, { 0, 0, length } };
    int        nx = 0, ny = 0, nz = 0;
    const real maxSpacing = calcFftGrid(nullptr, box, spacing, 1, &nx, &ny, &nz);
    EXPECT_EQ(nx, ny);
    EXPECT_EQ(nx, nz);
    EXPECT_LE(maxSpacing, spacing);
    return nx;
}

TEST(CalcFftGridTest, NeverCoarserThanRequestedAndOnlyAllowedSizes)
{
    for (int minSize = 1; minSize <= 700; minSize++)
    {
        const int size = chosenGridSize(minSize);
        EXPECT_GE(size, minSize);
        if (size > 44)
        {
            EXPECT_TRUE((size % 4 == 0 && size != 140) || size == 90)
                    << "size " << size << " for minimum " << minSize;
        }
    }
}

TEST(CalcFftGridTest, ReachesSizesBuiltFromFortyFive)
{
    // 90, 180 and 360 are 45 times a power of two: the first entry of the table
    EXPECT_EQ(chosenGridSize(85), 90);
    EXPECT_EQ(chosenGridSize(90), 90);
    EXPECT_EQ(chosenGridSize(169), 180);
    EXPECT_EQ(chosenGridSize(180), 180);
    EXPECT_EQ(chosenGridSize(337), 360);
}

TEST(CalcFftGridTest, KeepsNeighbouringChoices)
{
    EXPECT_EQ(chosenGridSize(26), 28);
    EXPECT_EQ(chosenGridSize(45), 48);
    EXPECT_EQ(chosenGridSize(51), 52);
    EXPECT_EQ(chosenGridSize(84), 84);
    EXPECT_EQ(chosenGridSize(91), 96);
    EXPECT_EQ(chosenGridSize(129), 144);
    EXPECT_EQ(chosenGridSize(181), 192);
}

TEST(NextFinerFftGridsTest, CubicGridGivesOneCandidate)
{
    EXPECT_THAT(nextFinerFftGrids({ 52, 52, 52 }), ::testing::ElementsAre(IVec(56, 56, 56)));
    EXPECT_THAT(nextFinerFftGrids({ 96, 96, 96 }), ::testing::ElementsAre(IVec(100, 100, 100)));
}

TEST(NextFinerFftGridsTest, RefinesEqualDimensionsTogether)
{
    EXPECT_THAT(nextFinerFftGrids({ 52, 96, 52 }),
                ::testing::ElementsAre(IVec(56, 96, 56), IVec(52, 100, 52)));
    EXPECT_THAT(nextFinerFftGrids({ 44, 52, 160 }),
                ::testing::ElementsAre(IVec(48, 52, 160), IVec(44, 56, 160), IVec(44, 52, 168)));
}

TEST(NextFinerFftGridsTest, AcceptsSizesOutsideTheTable)
{
    // Users can set any size with fourier-nx/ny/nz
    EXPECT_THAT(nextFinerFftGrids({ 53, 53, 53 }), ::testing::ElementsAre(IVec(56, 56, 56)));
}

} // namespace
} // namespace test
} // namespace gmx
