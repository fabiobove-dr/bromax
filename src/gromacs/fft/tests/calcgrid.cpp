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

//! Returns the grid sizes for \p box, keeping the positive sizes in \p grid
IVec completeGrid(const matrix box, const real spacing, const int minPoints, IVec grid)
{
    calcFftGrid(nullptr, box, spacing, minPoints, &grid[XX], &grid[YY], &grid[ZZ]);
    return grid;
}

TEST(CalcFftGridTest, ExceedsRequestedSpacingOnlyByRounding)
{
    const real spacing = 0.12;
    for (const int size : { 6, 25, 44, 80, 90, 180, 360 })
    {
        for (const real excess : { 0.0, 0.0005 })
        {
            const real   length = (size + excess) * spacing;
            const matrix box    = { { length, 0, 0 }, { 0, length, 0 }, { 0, 0, length } };
            int          nx = 0, ny = 0, nz = 0;
            const real   maxSpacing = calcFftGrid(nullptr, box, spacing, 1, &nx, &ny, &nz);
            EXPECT_EQ(nx, size) << "excess " << excess;
            EXPECT_LE(maxSpacing, spacing * (1 + 0.001 / size + 4 * GMX_REAL_EPS));
        }
        const real   length = (size + 0.002) * spacing;
        const matrix box    = { { length, 0, 0 }, { 0, length, 0 }, { 0, 0, length } };
        EXPECT_GT(completeGrid(box, spacing, 1, { 0, 0, 0 })[XX], size);
    }
}

TEST(CalcFftGridTest, UsesLengthsOfTriclinicVectors)
{
    // The vectors have lengths 5, 5 and 7
    const matrix box = { { 5, 0, 0 }, { 3, 4, 0 }, { 2, 3, 6 } };
    EXPECT_EQ(completeGrid(box, 0.1, 1, { 0, 0, 0 }), IVec(52, 52, 72));
}

TEST(CalcFftGridTest, HonorsMinimumNumberOfPoints)
{
    const matrix box = { { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 5 } };
    EXPECT_EQ(completeGrid(box, 0.5, 6, { 0, 0, 0 }), IVec(6, 6, 10));
}

TEST(CalcFftGridTest, KeepsSizesSetByTheUser)
{
    const matrix box = { { 5, 0, 0 }, { 0, 5, 0 }, { 0, 0, 5 } };
    EXPECT_EQ(completeGrid(box, 0.1, 6, { 37, 0, 0 }), IVec(37, 52, 52));
    EXPECT_EQ(completeGrid(box, 0.1, 6, { 37, 0, 90 }), IVec(37, 52, 90));
    EXPECT_EQ(completeGrid(box, 0, 6, { 37, 41, 90 }), IVec(37, 41, 90));
}

TEST(FftGridFollowsSpacingTest, RecognizesSizesSetByTheUser)
{
    const matrix box = { { 5, 0, 0 }, { 0, 5, 0 }, { 0, 0, 5 } };
    EXPECT_TRUE(fftGridFollowsSpacing(box, 0.1, 6, { 52, 52, 52 }));
    EXPECT_FALSE(fftGridFollowsSpacing(box, 0.1, 6, { 37, 52, 52 }));
    EXPECT_FALSE(fftGridFollowsSpacing(box, 0.1, 6, { 52, 52, 90 }));
    // A run input file with all sizes set by the user has no spacing
    EXPECT_FALSE(fftGridFollowsSpacing(box, 0, 6, { 52, 52, 52 }));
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
