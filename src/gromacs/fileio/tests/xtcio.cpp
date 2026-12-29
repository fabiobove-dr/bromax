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
// Modified for Bromax since 2026-12-29, see the Git history for the date of each change.
/*! \internal \file
 * \brief
 * Tests for XTC file I/O routines
 *
 * \author Petter Johansson <pettjoha@kth.se>
 * \ingroup module_fileio
 */
#include "gmxpre.h"

#include "gromacs/fileio/xtcio.h"

#include <climits>
#include <cstdint>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <limits>
#include <optional>
#include <string>
#include <vector>

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include "gromacs/fileio/gmxfio.h"
#include "gromacs/fileio/oenv.h"
#include "gromacs/fileio/timecontrol.h"
#include "gromacs/fileio/trxio.h"
#include "gromacs/trajectory/trajectoryframe.h"
#include "gromacs/utility/smalloc.h"
#include "gromacs/utility/stringutil.h"
#include "gromacs/utility/vectypes.h"

#include "testutils/generate_frame_data.h"
#include "testutils/refdata.h"
#include "testutils/testasserts.h"
#include "testutils/testfilemanager.h"
#include "testutils/testmatchers.h"

struct t_fileio;

namespace gmx
{
namespace test
{
namespace
{

using ::testing::Pointwise;

class XtcTest : public ::testing::Test
{
public:
    XtcTest() {}
    gmx::test::TestFileManager fileManager_;
};

TEST_F(XtcTest, WriteAndRead)
{
    const std::filesystem::path fn = fileManager_.getTemporaryFilePath("traj.xtc");

    constexpr int     nframes = 3;
    constexpr int     natoms  = 10; // must be > 9 to activate compression (lets us check precision)
    constexpr int64_t steps[nframes]      = { 42, -5, 0 };
    constexpr real    times[nframes]      = { 50.5, -501.0, 0.0 };
    constexpr real    precisions[nframes] = { 1000, 100, 1000 };

    // Generate per-frame data for box and x
    std::array<matrix, nframes> boxes;
    std::for_each(boxes.begin(), boxes.end(), MatrixFrameDataGenerator());
    std::array<std::array<RVec, natoms>, nframes> positions;
    std::for_each(positions.begin(), positions.end(), TrajectoryFrameDataGenerator());

    {
        SCOPED_TRACE("Create a new file and write the frames into it");
        t_fileio* fio = open_xtc(fn, "w");
        for (int frame = 0; frame < nframes; ++frame)
        {
            SCOPED_TRACE(formatString("write_xtc for frame %d", frame));
            ASSERT_TRUE(write_xtc(fio,
                                  natoms,
                                  steps[frame],
                                  times[frame],
                                  boxes[frame],
                                  as_rvec_array(positions[frame].data()),
                                  precisions[frame]));
        }
        close_xtc(fio);
    }
    {
        SCOPED_TRACE("Open the file and read the frames from it");
        t_fileio* fio = open_xtc(fn, "r");
        int       natomsRead;
        int64_t   step;
        real      time;
        real      precision;
        matrix    box;
        rvec*     x;
        gmx_bool  bOk;

        for (int frame = 0; frame < nframes; ++frame)
        {
            SCOPED_TRACE(frame == 0 ? "read_first_xtc for frame 0"
                                    : formatString("read_next_xtc for frame %d", frame));
            if (frame == 0)
            {
                ASSERT_TRUE(read_first_xtc(fio, &natomsRead, &step, &time, box, &x, &precision, &bOk));
            }
            else
            {
                ASSERT_TRUE(read_next_xtc(fio, natomsRead, &step, &time, box, x, &precision, &bOk));
            }

            ASSERT_TRUE(bOk);
            ASSERT_EQ(natomsRead, natoms);
            EXPECT_EQ(steps[frame], step);
            EXPECT_REAL_EQ(times[frame], time);
            // if the read precision is -1, compression was not activated (see note about natoms)
            EXPECT_REAL_EQ(precisions[frame], precision);
            EXPECT_THAT(arrayRefFromArray(box, DIM),
                        Pointwise(RVecEq(relativeToleranceAsFloatingPoint(1.0, 1e-7)),
                                  arrayRefFromArray(boxes[frame], DIM)));
            EXPECT_THAT(arrayRefFromArray(x, natoms),
                        Pointwise(RVecEq(absoluteTolerance(1.0 / precision)), positions[frame]));
        }
        {
            SCOPED_TRACE("Reading subsequent frames should now fail gracefully");
            ASSERT_FALSE(read_next_xtc(fio, natomsRead, &step, &time, box, x, &precision, &bOk));
        }

        sfree(x);
        close_xtc(fio);
    }
}

TEST_F(XtcTest, ReadTrajectoryFromSimulationDataBase)
{
    TestReferenceData    data;
    TestReferenceChecker checker(data.rootChecker());
    checker.setDefaultTolerance(relativeToleranceAsFloatingPoint(1.0, 1e-7));

    t_fileio* fio = open_xtc(fileManager_.getInputFilePath("spc2-traj.xtc"), "r");

    int      natoms;
    int64_t  step;
    real     time;
    real     prec;
    matrix   box;
    rvec*    x;
    gmx_bool bOk;

    ASSERT_TRUE(read_first_xtc(fio, &natoms, &step, &time, box, &x, &prec, &bOk));
    checker.checkInteger(natoms, "natoms");

    int frame = 0;
    do
    {
        checker.checkInteger(step, formatString("step (frame %d)", frame).c_str());
        checker.checkReal(time, formatString("time (frame %d)", frame).c_str());
        checker.checkReal(prec, formatString("prec (frame %d)", frame).c_str());
        checker.checkSequence(constArrayRefFromArray(box, 3),
                              formatString("box (frame %d)", frame).c_str());
        checker.checkSequence(constArrayRefFromArray(x, natoms),
                              formatString("x (frame %d)", frame).c_str());
        ++frame;
    } while (read_next_xtc(fio, natoms, &step, &time, box, x, &prec, &bOk));

    sfree(x);
    close_xtc(fio);
}

//! Writes one frame with the default precision
void writeFrame(const std::filesystem::path& fileName, const std::vector<RVec>& x)
{
    const matrix box = { { 3, 0, 0 }, { 0, 3, 0 }, { 0, 0, 3 } };
    t_fileio*    fio = open_xtc(fileName, "w");
    ASSERT_TRUE(write_xtc(fio, gmx::ssize(x), 0, 0, box, as_rvec_array(x.data()), 1000));
    close_xtc(fio);
}

//! Reads the first frame, returns no positions when that fails
std::vector<RVec> readFrame(const std::filesystem::path& fileName)
{
    int               numAtoms;
    int64_t           step;
    real              time;
    real              precision;
    matrix            box;
    rvec*             x = nullptr;
    gmx_bool          isOk;
    t_fileio*         fio = open_xtc(fileName, "r");
    std::vector<RVec> result;
    if (read_first_xtc(fio, &numAtoms, &step, &time, box, &x, &precision, &isOk))
    {
        result.assign(x, x + numAtoms);
    }
    sfree(x);
    close_xtc(fio);
    return result;
}

//! Positions of water-like groups, which are stored as runs of small differences
std::vector<RVec> clusteredPositions(int numAtoms)
{
    std::vector<RVec> x;
    x.reserve(numAtoms);
    for (int i = 0; i < numAtoms; i++)
    {
        const int group = i / 3;
        x.emplace_back(0.3_real * group + 0.1_real * (i % 3), 0.2_real * group, 0.05_real * (i % 3));
    }
    return x;
}

TEST_F(XtcTest, ReadsBackPositionsThatAreFarApart)
{
    const std::filesystem::path fileName = fileManager_.getTemporaryFilePath("far.xtc");
    // With a distance of 2^24 / precision no difference is small, from 2^30 a coordinate takes 32 bits
    for (const real distance : { 20000.0_real, 120000.0_real })
    {
        SCOPED_TRACE(formatString("distance %g", distance));
        std::vector<RVec> x;
        x.reserve(12);
        for (int i = 0; i < 12; i++)
        {
            x.emplace_back(distance * i, 0.0_real, 1.0_real);
        }
        writeFrame(fileName, x);
        EXPECT_THAT(readFrame(fileName),
                    Pointwise(RVecEq(relativeToleranceAsFloatingPoint(1.0, 1e-6)), x));
    }
}

//! A 32-bit value of a frame to overwrite
struct DamagedValue
{
    //! What is damaged
    const char* name;
    //! Position in the file
    int offset;
    //! The new value
    int32_t value;
};

//! Overwrites a big-endian value in a file
void damage(const std::filesystem::path& fileName, const DamagedValue& damagedValue)
{
    std::fstream file(fileName, std::ios::in | std::ios::out | std::ios::binary);
    file.seekp(damagedValue.offset);
    for (int shift = 24; shift >= 0; shift -= 8)
    {
        file.put(static_cast<char>(static_cast<uint32_t>(damagedValue.value) >> shift));
    }
    ASSERT_TRUE(file.good());
}

TEST_F(XtcTest, RejectsDamagedFrames)
{
    const std::filesystem::path fileName        = fileManager_.getTemporaryFilePath("damaged.xtc");
    const DamagedValue          damagedValues[] = {
        { "more atoms than in the header", 52, 1000 },
        { "negative number of atoms", 52, -1 },
        { "empty range of coordinates", 72, -1 },
        { "negative index of the small size", 84, -1000000 },
        { "index of the small size without a size", 84, 8 },
        { "too large index of the small size", 84, 1000000 },
        { "negative amount of data", 88, -1 },
        { "more data than the buffer holds", 88, 100000 },
        { "less data than the atoms need", 88, 4 },
    };
    // The buffers for up to 16 atoms are on the stack
    for (const int numAtoms : { 12, 60 })
    {
        for (const DamagedValue& damagedValue : damagedValues)
        {
            SCOPED_TRACE(formatString("%d atoms, %s", numAtoms, damagedValue.name));
            writeFrame(fileName, clusteredPositions(numAtoms));
            ASSERT_EQ(readFrame(fileName).size(), numAtoms);
            damage(fileName, damagedValue);
            EXPECT_TRUE(readFrame(fileName).empty());
        }
    }
}

TEST_F(XtcTest, SurvivesDamagedCoordinates)
{
    const std::filesystem::path fileName = fileManager_.getTemporaryFilePath("damaged.xtc");
    writeFrame(fileName, clusteredPositions(60));
    const int size = std::filesystem::file_size(fileName);
    // Runs that are too long and sizes that leave the table: valid or not, only memory errors matter
    for (int offset = 92; offset + 4 <= size; offset++)
    {
        for (const int32_t value : { 0, -1, INT_MAX, 0x55555555 })
        {
            writeFrame(fileName, clusteredPositions(60));
            damage(fileName, { "coordinates", offset, value });
            EXPECT_LE(readFrame(fileName).size(), 60);
        }
    }
}

TEST_F(XtcTest, StopsOnImpossibleNumberOfAtoms)
{
    const std::filesystem::path fileName = fileManager_.getTemporaryFilePath("damaged.xtc");
    for (const int32_t numAtoms : { -1, INT_MAX })
    {
        writeFrame(fileName, clusteredPositions(12));
        damage(fileName, { "atoms in the header", 4, numAtoms });
        GMX_EXPECT_DEATH_IF_SUPPORTED(readFrame(fileName), "Invalid number of atoms");
    }
}

//! Writes a frame of 12 atoms for each time
void writeTimes(const std::filesystem::path& fileName, const std::vector<real>& times)
{
    const matrix            box = { { 3, 0, 0 }, { 0, 3, 0 }, { 0, 0, 3 } };
    const std::vector<RVec> x   = clusteredPositions(12);
    t_fileio*               fio = open_xtc(fileName, "w");
    for (const real time : times)
    {
        ASSERT_TRUE(write_xtc(fio, gmx::ssize(x), 0, time, box, as_rvec_array(x.data()), 1000));
    }
    close_xtc(fio);
}

//! Seeks to \p seekTime after the first frame, returns the time of the frame there, if any
std::optional<real> timeAfterSeek(const std::filesystem::path& fileName, const real seekTime)
{
    int                 numAtoms;
    int64_t             step;
    real                time;
    real                precision;
    matrix              box;
    rvec*               x = nullptr;
    gmx_bool            isOk;
    t_fileio*           fio = open_xtc(fileName, "r");
    std::optional<real> result;
    if (read_first_xtc(fio, &numAtoms, &step, &time, box, &x, &precision, &isOk)
        && xtc_seek_time(fio, seekTime, numAtoms, TRUE) == 0
        && read_next_xtc(fio, numAtoms, &step, &time, box, x, &precision, &isOk))
    {
        result = time;
    }
    sfree(x);
    close_xtc(fio);
    return result;
}

TEST_F(XtcTest, SeeksToTime)
{
    const std::filesystem::path fileName = fileManager_.getTemporaryFilePath("times.xtc");
    std::vector<real>           times    = { 0, 2, 4, 6, 8, 10, 12, 14, 16, 18, 20 };
    writeTimes(fileName, times);
    EXPECT_EQ(timeAfterSeek(fileName, 6), 6);
    EXPECT_EQ(timeAfterSeek(fileName, 11), 12);
    EXPECT_EQ(timeAfterSeek(fileName, 100), std::nullopt);

    std::reverse(times.begin(), times.end());
    writeTimes(fileName, times);
    EXPECT_EQ(timeAfterSeek(fileName, 6), 6);
    EXPECT_EQ(timeAfterSeek(fileName, 11), 10);
}

TEST_F(XtcTest, ReadsEachFrameOnceWhenTimesGoBack)
{
    const std::filesystem::path fileName = fileManager_.getTemporaryFilePath("times.xtc");
    // As in a file made of overlapping parts
    writeTimes(fileName, { 0, 2, 4, 3, 2, 8, 9, 1 });
    TimeControl timeControl;
    timeControl.begin = 3;
    gmx_output_env_t* oenv;
    output_env_init_default(&oenv);
    t_trxstatus*      status;
    t_trxframe        frame;
    std::vector<real> times;
    for (bool haveFrame = read_first_frame(oenv, &status, fileName, &frame, &timeControl, TRX_READ_X);
         haveFrame && times.size() < 10;
         haveFrame = read_next_frame(oenv, status, &frame))
    {
        times.push_back(frame.time);
    }
    // The search needs increasing times to find the first frame from the start time, which is 4 here
    EXPECT_THAT(times, ::testing::ElementsAre(3, 8, 9));
    sfree(frame.x);
    close_trx(status);
    output_env_done(oenv);
}

TEST_F(XtcTest, SeekFailsWhenATimeIsNotANumber)
{
    const std::filesystem::path fileName = fileManager_.getTemporaryFilePath("times.xtc");
    writeTimes(fileName, std::vector<real>(11, std::numeric_limits<real>::quiet_NaN()));
    EXPECT_EQ(timeAfterSeek(fileName, 6), std::nullopt);
}

} // namespace
} // namespace test
} // namespace gmx
