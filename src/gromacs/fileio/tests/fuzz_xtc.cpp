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
 * Fuzz target for reading XTC trajectories, for use with libFuzzer.
 *
 * \ingroup module_fileio
 */
#include "gmxpre.h"

#include <cstdint>

#include <stdexcept>
#include <string>

#include "gromacs/fileio/gmxfio.h"
#include "gromacs/fileio/gmxfio_xdr.h"
#include "gromacs/fileio/xdrf.h"
#include "gromacs/fileio/xtcio.h"
#include "gromacs/utility/futil.h"
#include "gromacs/utility/smalloc.h"

#include "fuzzfile.h"

struct t_fileio;

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size)
{
    const std::string& fileName = gmx::test::writeFuzzFile(data, size, ".xtc");

    int       numAtoms = 0;
    int64_t   step;
    real      time;
    real      precision;
    matrix    box;
    rvec*     x = nullptr;
    gmx_bool  isOk;
    t_fileio* fio = open_xtc(fileName, "r");
    try
    {
        if (read_first_xtc(fio, &numAtoms, &step, &time, box, &x, &precision, &isOk))
        {
            // As when reading a trajectory from a start time and when appending to it
            const gmx_off_t secondFrame = gmx_fio_ftell(fio);
            for (const real offset : { -1, 0, 1, 3 })
            {
                gmx_fio_seek(fio, secondFrame);
                xtc_seek_time(fio, time + offset, numAtoms, TRUE);
            }
            gmx_fio_seek(fio, secondFrame);
            xdr_xtc_get_last_frame_time(gmx_fio_getfp(fio), gmx_fio_getxdr(fio), numAtoms, &isOk);
            gmx_fio_seek(fio, secondFrame);
            while (read_next_xtc(fio, numAtoms, &step, &time, box, x, &precision, &isOk)) {}
        }
    }
    catch (const std::runtime_error&)
    {
    }
    sfree(x);
    close_xtc(fio);
    return 0;
}
