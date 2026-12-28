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
 * Any file content has to end in frames, in a failed read or in a fatal error. A
 * crash, a report of a sanitizer, a call of exit() and a large allocation are defects.
 *
 * \ingroup module_fileio
 */
#include "gmxpre.h"

#include <unistd.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>

#include <filesystem>
#include <stdexcept>
#include <string>

#include "gromacs/fileio/xtcio.h"
#include "gromacs/utility/fatalerror.h"
#include "gromacs/utility/futil.h"
#include "gromacs/utility/smalloc.h"

struct t_fileio;

namespace
{

//! Turns a fatal error, which is a valid end of reading a damaged file, into an exception
void throwOnFatalError(const char* /*title*/,
                       const std::string& message,
                       const std::filesystem::path& /*file*/,
                       int /*line*/)
{
    throw std::runtime_error(message);
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size)
{
    // The file type comes from the name, and the reader needs a file that it can seek in
    static const std::string s_fileName = "/dev/shm/fuzz-" + std::to_string(getpid()) + ".xtc";
    static const bool        s_isSetUp  = []()
    {
        gmx_set_error_handler(throwOnFatalError);
        return std::atexit([]() { std::remove(s_fileName.c_str()); }) == 0;
    }();
    FILE* file = std::fopen(s_fileName.c_str(), "wb");
    if (!s_isSetUp || file == nullptr || std::fwrite(data, 1, size, file) != size || std::fclose(file) != 0)
    {
        std::abort();
    }

    int       numAtoms = 0;
    int64_t   step;
    real      time;
    real      precision;
    matrix    box;
    rvec*     x = nullptr;
    gmx_bool  isOk;
    t_fileio* fio = open_xtc(s_fileName, "r");
    try
    {
        if (read_first_xtc(fio, &numAtoms, &step, &time, box, &x, &precision, &isOk))
        {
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
