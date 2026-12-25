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
 * Tests for the GPU region timer wrapper.
 *
 * \ingroup module_gpu_utils
 */
#include "gmxpre.h"

#include "config.h"

#if GMX_GPU
#    include <gtest/gtest.h>

#    include "gromacs/gpu_utils/device_stream.h"
#    include "gromacs/gpu_utils/gputraits.h"

#    include "testutils/test_hardware_environment.h"

// CommandEvent must be declared before the wrapper is defined
#    include "gromacs/gpu_utils/gpuregiontimer.h"

namespace gmx
{
namespace test
{
namespace
{

//! Timer implementation that reports a fixed span and counts how often it is read
class FixedSpanTimerImpl
{
public:
    void          openTimingRegion(const DeviceStream& /*deviceStream*/) {}
    void          closeTimingRegion(const DeviceStream& /*deviceStream*/) {}
    double        getLastRangeTime() { return ++numReads_, 2.5; }
    void          reset() {}
    CommandEvent* fetchNextEvent() { return nullptr; }
    //! Number of times the last span was read
    int numReads_ = 0;
};

TEST(GpuRegionTimerWrapperTest, CountsEachClosedRegionOnce)
{
    for (const auto& testDevice : getTestHardwareEnvironment()->getTestDeviceList())
    {
        const DeviceStream&                       deviceStream = testDevice->deviceStream();
        GpuRegionTimerWrapper<FixedSpanTimerImpl> timer;

        // Nothing was timed yet, so there is nothing to report
        EXPECT_EQ(timer.getLastRangeTime(), 0.0);

        timer.openTimingRegion(deviceStream);
        timer.closeTimingRegion(deviceStream);
        EXPECT_EQ(timer.getLastRangeTime(), 2.5);
        // A step that does not use the timer must not count the old region again
        EXPECT_EQ(timer.getLastRangeTime(), 0.0);

        timer.openTimingRegion(deviceStream);
        timer.closeTimingRegion(deviceStream);
        EXPECT_EQ(timer.getLastRangeTime(), 2.5);

        EXPECT_EQ(timer.getTotalTime(), 5.0);
        EXPECT_EQ(timer.getCallCount(), 2);

        timer.openTimingRegion(deviceStream);
        timer.closeTimingRegion(deviceStream);
        timer.reset();
        EXPECT_EQ(timer.getLastRangeTime(), 0.0);
        EXPECT_EQ(timer.getTotalTime(), 0.0);
    }
}

} // namespace
} // namespace test
} // namespace gmx

#endif // GMX_GPU
