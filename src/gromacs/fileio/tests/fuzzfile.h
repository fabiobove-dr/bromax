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
 * Shared part of the fuzz targets that read a file with libFuzzer.
 *
 * Any file content has to end in data, in a failed read or in a fatal error. A
 * crash, a report of a sanitizer, a call of exit() and a large allocation are defects.
 *
 * \ingroup module_fileio
 */
#ifndef GMX_FILEIO_TESTS_FUZZFILE_H
#define GMX_FILEIO_TESTS_FUZZFILE_H

#include <unistd.h>

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>

#include <filesystem>
#include <stdexcept>
#include <string>

#include <sys/resource.h>

#include "gromacs/utility/fatalerror.h"

namespace gmx
{
namespace test
{

//! Turns a fatal error, which is a valid end of reading a damaged file, into an exception
inline void throwOnFatalError(const char* /*title*/,
                              const std::string& message,
                              const std::filesystem::path& /*file*/,
                              int /*line*/)
{
    throw std::runtime_error(message);
}

/*! \brief Writes the input of the fuzzer to a file and returns its name
 *
 * The file type comes from the \p extension, and the readers need a file that they can seek in.
 */
inline const std::string& writeFuzzFile(const uint8_t* data, size_t size, const char* extension)
{
    static const std::string s_fileName = "/dev/shm/fuzz-" + std::to_string(getpid()) + extension;
    static const bool        s_isSetUp  = []()
    {
        gmx_set_error_handler(throwOnFatalError);
        // A reader that stops with a fatal error leaves its file open
        rlimit limit;
        getrlimit(RLIMIT_NOFILE, &limit);
        limit.rlim_cur = limit.rlim_max;
        setrlimit(RLIMIT_NOFILE, &limit);
        return std::atexit([]() { std::remove(s_fileName.c_str()); }) == 0;
    }();
    FILE* file = std::fopen(s_fileName.c_str(), "wb");
    if (!s_isSetUp || file == nullptr || std::fwrite(data, 1, size, file) != size || std::fclose(file) != 0)
    {
        std::abort();
    }
    return s_fileName;
}

} // namespace test
} // namespace gmx

#endif
