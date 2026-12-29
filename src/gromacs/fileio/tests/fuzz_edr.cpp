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
 * Fuzz target for reading energy files, for use with libFuzzer.
 *
 * \ingroup module_fileio
 */
#include "gmxpre.h"

#include <cstdint>
#include <cstdlib>

#include <stdexcept>
#include <string>

#include "gromacs/fileio/enxio.h"
#include "gromacs/trajectory/energyframe.h"
#include "gromacs/utility/basedefinitions.h"

#include "fuzzfile.h"

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size)
{
    const std::string& fileName = gmx::test::writeFuzzFile(data, size, ".edr");

    // Do not stop at the first inconsistency, so that more of the reader is tested
    static const int s_noFatal = setenv("GMX_ENX_NO_FATAL", "1", 1);
    GMX_UNUSED_VALUE(s_noFatal);

    ener_file_t file = nullptr;
    t_enxframe  frame;
    init_enxframe(&frame);
    try
    {
        file = open_enx(fileName, "r");
        readEnxNames(file);
        while (do_enx(file, &frame)) {}
    }
    catch (const std::runtime_error&)
    {
    }
    free_enxframe(&frame);
    if (file)
    {
        done_ener_file(file);
    }
    return 0;
}
