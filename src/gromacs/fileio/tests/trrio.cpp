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
 * Tests for reading damaged TRR files
 *
 * \ingroup module_fileio
 */
#include "gmxpre.h"

#include "gromacs/fileio/trrio.h"

#include <climits>
#include <cstdint>

#include <filesystem>
#include <fstream>
#include <vector>

#include <gtest/gtest.h>

#include "gromacs/fileio/oenv.h"
#include "gromacs/fileio/trxio.h"
#include "gromacs/trajectory/trajectoryframe.h"
#include "gromacs/utility/vectypes.h"

#include "testutils/testasserts.h"
#include "testutils/testfilemanager.h"

struct t_fileio;

namespace gmx
{
namespace test
{
namespace
{

//! Writes one frame with a box, and by default positions, for each number of atoms
void writeFrames(const std::filesystem::path& fileName,
                 const std::vector<int>&      numAtomsOfFrames,
                 bool                         withPositions = true)
{
    const matrix box  = { { 3, 0, 0 }, { 0, 3, 0 }, { 0, 0, 3 } };
    t_fileio*    fio  = gmx_trr_open(fileName, "w");
    int          step = 0;
    for (const int numAtoms : numAtomsOfFrames)
    {
        const std::vector<RVec> x(numAtoms, RVec(1, 2, 3));
        const rvec*             positions = withPositions ? as_rvec_array(x.data()) : nullptr;
        gmx_trr_write_frame(fio, step, step, 0, box, numAtoms, positions, nullptr, nullptr);
        step++;
    }
    gmx_trr_close(fio);
}

//! Overwrites a big-endian value in a file
void damage(const std::filesystem::path& fileName, int offset, int32_t value)
{
    std::fstream file(fileName, std::ios::in | std::ios::out | std::ios::binary);
    file.seekp(offset);
    for (int shift = 24; shift >= 0; shift -= 8)
    {
        file.put(static_cast<char>(static_cast<uint32_t>(value) >> shift));
    }
    ASSERT_TRUE(file.good());
}

//! Returns how many frames can be read
int countFrames(const std::filesystem::path& fileName)
{
    gmx_output_env_t* oenv = nullptr;
    output_env_init_default(&oenv);
    t_trxframe   frame;
    t_trxstatus* status    = nullptr;
    int          numFrames = 0;
    if (read_first_frame(oenv, &status, fileName, &frame, nullptr, TRX_READ_X))
    {
        do
        {
            numFrames++;
        } while (read_next_frame(oenv, status, &frame));
    }
    done_frame(&frame);
    close_trx(status);
    output_env_done(oenv);
    return numFrames;
}

// Positions in the file of the values that the tests damage
constexpr int sc_stringSizeOffset = 4;
constexpr int sc_stringOffset     = 8;
constexpr int sc_numAtomsOffset   = 64;

TEST(TrrTest, RejectsTooLongVersionString)
{
    TestFileManager             fileManager;
    const std::filesystem::path fileName = fileManager.getTemporaryFilePath("damaged.trr");
    writeFrames(fileName, { 1000 });
    ASSERT_EQ(countFrames(fileName), 1);
    damage(fileName, sc_stringSizeOffset, 8001);
    damage(fileName, sc_stringOffset, 8000);
    EXPECT_EQ(countFrames(fileName), 0);
}

TEST(TrrTest, StopsOnImpossibleNumberOfAtoms)
{
    TestFileManager             fileManager;
    const std::filesystem::path fileName = fileManager.getTemporaryFilePath("damaged.trr");
    writeFrames(fileName, { 12 });
    damage(fileName, sc_numAtomsOffset, -1);
    GMX_EXPECT_DEATH_IF_SUPPORTED(countFrames(fileName), "Invalid number of atoms");
    damage(fileName, sc_numAtomsOffset, INT_MAX);
    GMX_EXPECT_DEATH_IF_SUPPORTED(countFrames(fileName), "too short for a frame");
}

TEST(TrrTest, ReadsFrameWithOnlyABox)
{
    TestFileManager             fileManager;
    const std::filesystem::path fileName = fileManager.getTemporaryFilePath("box.trr");
    writeFrames(fileName, { 12 }, false);
    // Nothing in the file has this size, so it should not decide about the memory either
    damage(fileName, sc_numAtomsOffset, INT_MAX);
    gmx_output_env_t* oenv = nullptr;
    output_env_init_default(&oenv);
    t_trxframe   frame;
    t_trxstatus* status = nullptr;
    EXPECT_TRUE(read_first_frame(oenv, &status, fileName, &frame, nullptr, TRX_READ_X));
    EXPECT_TRUE(frame.bBox);
    EXPECT_FALSE(frame.bX);
    EXPECT_EQ(frame.x, nullptr);
    done_frame(&frame);
    close_trx(status);
    output_env_done(oenv);
}

TEST(TrrTest, StopsOnFrameWithMoreAtomsThanTheFirst)
{
    TestFileManager             fileManager;
    const std::filesystem::path fileName = fileManager.getTemporaryFilePath("growing.trr");
    writeFrames(fileName, { 12, 5, 12 });
    EXPECT_EQ(countFrames(fileName), 3);
    writeFrames(fileName, { 12, 1000 });
    GMX_EXPECT_DEATH_IF_SUPPORTED(countFrames(fileName), "more than the 12 of the first frame");
}

} // namespace
} // namespace test
} // namespace gmx
