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
#    if GMX_GPU_CUDA
#        include "gromacs/gpu_utils/devicebuffer.h"
#        include "gromacs/gpu_utils/gpuregiontimer.cuh"
#    else
#        include "gromacs/gpu_utils/gpuregiontimer.h"
#    endif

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
        timer.collectLastRange();
        EXPECT_EQ(timer.getTotalTime(), 0.0);

        timer.openTimingRegion(deviceStream);
        timer.closeTimingRegion(deviceStream);
        timer.collectLastRange();
        EXPECT_EQ(timer.getTotalTime(), 2.5);
        // A step that does not use the timer must not count the old region again
        timer.collectLastRange();
        EXPECT_EQ(timer.getTotalTime(), 2.5);

        double other = 1.0;
        timer.openTimingRegion(deviceStream);
        timer.closeTimingRegion(deviceStream);
        timer.collectLastRange(&other);
        EXPECT_EQ(other, 3.5);
        EXPECT_EQ(timer.getTotalTime(), 2.5);
        EXPECT_EQ(timer.getCallCount(), 2);

        timer.openTimingRegion(deviceStream);
        timer.closeTimingRegion(deviceStream);
        timer.reset();
        timer.collectLastRange();
        EXPECT_EQ(timer.getTotalTime(), 0.0);
    }
}

#    if GMX_GPU_CUDA
TEST(GpuRegionTimerTest, CollectsRegionsWithoutSynchronization)
{
    for (const auto& testDevice : getTestHardwareEnvironment()->getTestDeviceList())
    {
        testDevice->deviceContext().activate();
        const DeviceStream& deviceStream = testDevice->deviceStream();
        DeviceBuffer<char>  buffer;
        const int           size = 1 << 26;
        allocateDeviceBuffer(&buffer, size, testDevice->deviceContext());

        GpuRegionTimer timer;
        double         even = 0;
        double         odd  = 0;
        const auto     run  = [&](const int numRegions)
        {
            for (int i = 0; i < numRegions; i++)
            {
                timer.openTimingRegion(deviceStream);
                // The regions with an odd index do ten times the work
                for (int repeat = 0; repeat < (i % 2 == 0 ? 1 : 10); repeat++)
                {
                    clearDeviceBufferAsync(&buffer, 0, size, deviceStream);
                }
                timer.closeTimingRegion(deviceStream);
                timer.collectLastRange(i % 2 == 0 ? &even : &odd);
            }
        };

        // All regions are added to their own total, also those that are in flight at the end
        run(100);
        timer.finish();
        EXPECT_EQ(timer.getCallCount(), 100);
        EXPECT_GT(even, 0);
        EXPECT_GT(odd, 3 * even);

        // Regions in flight at a reset are not added later
        run(100);
        timer.reset();
        const double evenAtReset = even;
        const double oddAtReset  = odd;
        deviceStream.synchronize();
        timer.finish();
        EXPECT_EQ(even, evenAtReset);
        EXPECT_EQ(odd, oddAtReset);

        freeDeviceBuffer(&buffer);
    }
}
#    endif

} // namespace
} // namespace test
} // namespace gmx

#endif // GMX_GPU
