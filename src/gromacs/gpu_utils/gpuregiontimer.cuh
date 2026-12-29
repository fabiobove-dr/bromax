/*
 * This file is part of the GROMACS molecular simulation package.
 *
 * Copyright 2016- The GROMACS Authors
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
// Modified for Bromax since 2026-12-28, see the Git history for the date of each change.

/*! \libinternal \file
 *  \brief Implements the GPU region timer for CUDA.
 *
 *  \author Aleksei Iupinov <a.yupinov@gmail.com>
 *
 *  \inlibraryapi
 */

#ifndef GMX_GPU_UTILS_GPUREGIONTIMER_CUH
#define GMX_GPU_UTILS_GPUREGIONTIMER_CUH

#include <deque>
#include <vector>

#include "gromacs/gpu_utils/cudautils.cuh"
#include "gromacs/gpu_utils/gputraits.cuh"

#include "gpuregiontimer.h"

/*! \libinternal \brief
 * This is a GPU region timing implementation for CUDA.
 *
 * Each region has its own pair of events. Collected regions wait in a queue until the
 * oldest sc_batchSize of them are complete. The host therefore never waits for the device
 * before finish(). The regions of one timer have to be in one stream, so that they
 * complete in order.
 *
 * Copying/assignment is disabled since the underlying timing events are owned by this.
 */
class GpuRegionTimerImpl
{
    //! A region with the events at its beginning and its end
    struct Region
    {
        cudaEvent_t start = nullptr;
        cudaEvent_t stop  = nullptr;
        //! Where the time has to be added
        double* total = nullptr;
    };
    //! Number of regions that are read together, as each query takes time on the host
    static constexpr int sc_batchSize = 32;
    //! The region that is open or was closed last
    Region current_;
    //! Collected regions, oldest first
    std::deque<Region> pending_;
    //! Regions whose events can be used again
    std::vector<Region> unused_;

    static void destroy(const Region& region)
    {
        if (region.start != nullptr)
        {
            CU_RET_ERR(cudaEventDestroy(region.start), "GPU timing destruction failure");
            CU_RET_ERR(cudaEventDestroy(region.stop), "GPU timing destruction failure");
        }
    }
    //! Adds the time of the oldest collected region, which has to be complete
    void addOldest()
    {
        float milliseconds = 0.0;
        CU_RET_ERR(cudaEventElapsedTime(&milliseconds, pending_.front().start, pending_.front().stop),
                   "GPU timing update failure");
        *pending_.front().total += milliseconds;
        unused_.push_back(pending_.front());
        pending_.pop_front();
    }

public:
    GpuRegionTimerImpl() = default;
    ~GpuRegionTimerImpl()
    {
        reset();
        destroy(current_);
        for (const Region& region : unused_)
        {
            destroy(region);
        }
    }
    //! No copying
    GpuRegionTimerImpl(const GpuRegionTimerImpl&) = delete;
    //! No assignment
    GpuRegionTimerImpl& operator=(GpuRegionTimerImpl&&) = delete;
    //! Moving is disabled but can be considered in the future if needed
    GpuRegionTimerImpl(GpuRegionTimerImpl&&) = delete;

    /*! \brief Will be called before the region start. */
    inline void openTimingRegion(const DeviceStream& deviceStream)
    {
        if (current_.start == nullptr)
        {
            if (unused_.empty())
            {
                CU_RET_ERR(cudaEventCreate(&current_.start), "GPU timing creation failure");
                CU_RET_ERR(cudaEventCreate(&current_.stop), "GPU timing creation failure");
            }
            else
            {
                current_ = unused_.back();
                unused_.pop_back();
            }
        }
        CU_RET_ERR(cudaEventRecord(current_.start, deviceStream.stream()),
                   "GPU timing recording failure");
    }

    /*! \brief Will be called after the region end. */
    inline void closeTimingRegion(const DeviceStream& deviceStream)
    {
        CU_RET_ERR(cudaEventRecord(current_.stop, deviceStream.stream()),
                   "GPU timing recording failure");
    }

    /*! \brief Queues the last region and adds the times of the oldest ones when they are complete */
    inline void collectLastRange(double* total)
    {
        current_.total = total;
        pending_.push_back(current_);
        current_ = Region();
        if (pending_.size() >= sc_batchSize)
        {
            const cudaError_t state = cudaEventQuery(pending_[sc_batchSize - 1].stop);
            if (state != cudaErrorNotReady)
            {
                CU_RET_ERR(state, "GPU timing query failure");
                for (int i = 0; i < sc_batchSize; i++)
                {
                    addOldest();
                }
            }
        }
    }

    /*! \brief Waits for all queued regions and adds their times */
    inline void finish()
    {
        while (!pending_.empty())
        {
            CU_RET_ERR(cudaEventSynchronize(pending_.front().stop), "GPU timing wait failure");
            addOldest();
        }
    }

    /*! \brief Drops the queued regions */
    inline void reset()
    {
        unused_.insert(unused_.end(), pending_.begin(), pending_.end());
        pending_.clear();
    }

    /*! \brief Returns a new raw timing event
     * for passing into individual GPU API calls.
     * This is just a dummy in CUDA.
     */
    static inline CommandEvent* fetchNextEvent() { return nullptr; }
};

//! Short-hand for external use
using GpuRegionTimer = GpuRegionTimerWrapper<GpuRegionTimerImpl, true>;

#endif
