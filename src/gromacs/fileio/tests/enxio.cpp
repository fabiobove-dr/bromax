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
 * Tests for reading and writing energy files
 *
 * \ingroup module_fileio
 */
#include "gmxpre.h"

#include "gromacs/fileio/enxio.h"

#include <climits>
#include <cstdint>

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "gromacs/trajectory/energyframe.h"
#include "gromacs/utility/arrayref.h"
#include "gromacs/utility/cstringutil.h"
#include "gromacs/utility/real.h"
#include "gromacs/utility/smalloc.h"
#include "gromacs/utility/stringutil.h"

#include "testutils/testasserts.h"
#include "testutils/testfilemanager.h"

namespace gmx
{
namespace test
{
namespace
{

//! Writes frames with two energy terms and one block, which has three numbers and by default a string
void writeFrames(const std::filesystem::path& fileName, int numFrames, bool withString = true)
{
    const std::vector<gmx_enxnm_t> names = { { "Bond", "kJ" }, { "Pres", "br" } };
    ener_file_t                    file  = open_enx(fileName, "w");
    writeEnxNames(file, names);
    t_enxframe frame;
    // Determines the size of a frame, so init_enxframe() has to replace what the memory contains
    frame.nsum = numFrames;
    init_enxframe(&frame);
    frame.nre     = 2;
    frame.e_alloc = 2;
    snew(frame.ener, frame.nre);
    frame.ener[1].e = 7;
    add_blocks_enxframe(&frame, 1);
    add_subblocks_enxblock(&frame.block[0], withString ? 2 : 1);
    t_enxsubblock& numbers = frame.block[0].sub[0];
    numbers.type           = XdrDataType::Float;
    numbers.nr             = 3;
    numbers.fval_alloc     = 3;
    snew(numbers.fval, 3);
    numbers.fval[2] = 5;
    if (withString)
    {
        t_enxsubblock& string = frame.block[0].sub[1];
        string.type           = XdrDataType::String;
        string.nr             = 1;
        string.sval_alloc     = 1;
        snew(string.sval, 1);
        string.sval[0] = gmx_strdup("a string longer than a pointer");
    }
    for (int i = 0; i < numFrames; i++)
    {
        frame.step = i;
        frame.t    = i;
        ASSERT_TRUE(do_enx(file, &frame));
    }
    free_enxframe(&frame);
    done_ener_file(file);
}

//! Reads all frames, checks their content and returns their number
int readFrames(const std::filesystem::path& fileName)
{
    ener_file_t file = open_enx(fileName, "r");
    EXPECT_EQ(readEnxNames(file).size(), 2);
    t_enxframe frame;
    init_enxframe(&frame);
    int numFrames = 0;
    while (do_enx(file, &frame))
    {
        EXPECT_EQ(frame.ener[1].e, 7);
        EXPECT_EQ(frame.block[0].sub[0].fval[2], 5);
        if (frame.block[0].nsub > 1)
        {
            EXPECT_STREQ(frame.block[0].sub[1].sval[0], "a string longer than a pointer");
        }
        numFrames++;
    }
    free_enxframe(&frame);
    done_ener_file(file);
    return numFrames;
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

TEST(EnergyFileTest, ReadsBackNumbersAndStrings)
{
    TestFileManager             fileManager;
    const std::filesystem::path fileName = fileManager.getTemporaryFilePath("ener.edr");
    writeFrames(fileName, 2);
    EXPECT_EQ(readFrames(fileName), 2);
}

TEST(EnergyFileTest, ReadsFramesBeforeAnIncompleteOne)
{
    TestFileManager             fileManager;
    const std::filesystem::path fileName = fileManager.getTemporaryFilePath("ener.edr");
    writeFrames(fileName, 1, false);
    const int sizeOfOneFrame = std::filesystem::file_size(fileName);
    writeFrames(fileName, 2, false);
    const int size = std::filesystem::file_size(fileName);
    // The file of a run that was stopped while it was writing can end anywhere
    for (int newSize = size - 4; newSize >= sizeOfOneFrame; newSize -= 4)
    {
        SCOPED_TRACE(formatString("%d of %d bytes", newSize, size));
        std::filesystem::resize_file(fileName, newSize);
        EXPECT_EQ(readFrames(fileName), 1);
    }
}

TEST(EnergyFileTest, StopsOnImpossibleCounts)
{
    TestFileManager             fileManager;
    const std::filesystem::path fileName = fileManager.getTemporaryFilePath("ener.edr");
    writeFrames(fileName, 1);
    // Position of the second frame, without its first value, which is a real
    const int frameOffset = static_cast<int>(std::filesystem::file_size(fileName)) + sizeof(real);

    struct DamagedCount
    {
        const char* name;
        int         offset;
    };
    const DamagedCount damagedCounts[] = { { "energy names", 8 },
                                           { "energy terms", frameOffset + 44 },
                                           { "blocks", frameOffset + 52 },
                                           { "subblocks", frameOffset + 60 },
                                           { "values", frameOffset + 68 } };
    for (const DamagedCount& damagedCount : damagedCounts)
    {
        for (const int32_t value : { -1, INT_MAX })
        {
            SCOPED_TRACE(formatString("%s %d", damagedCount.name, value));
            writeFrames(fileName, 2);
            damage(fileName, damagedCount.offset, value);
            GMX_EXPECT_DEATH_IF_SUPPORTED(
                    readFrames(fileName),
                    formatString("Invalid number of %s .%d.", damagedCount.name, value));
        }
    }
}

} // namespace
} // namespace test
} // namespace gmx
