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
 * Tests for reading damaged run input files
 *
 * \ingroup module_fileio
 */
#include "gmxpre.h"

#include "gromacs/fileio/tpxio.h"

#include <cstdio>
#include <cstdlib>

#include <filesystem>
#include <fstream>
#include <memory>
#include <stdexcept>
#include <string>

#include <gtest/gtest.h>

#include "gromacs/mdtypes/inputrec.h"
#include "gromacs/mdtypes/state.h"
#include "gromacs/topology/atoms.h"
#include "gromacs/topology/symtab.h"
#include "gromacs/topology/topology.h"
#include "gromacs/utility/exceptions.h"
#include "gromacs/utility/keyvaluetree.h"
#include "gromacs/utility/smalloc.h"

#include "testutils/testfilemanager.h"

#include "fuzzfile.h"

namespace gmx
{
namespace test
{
namespace
{

//! Writes a run input file with two molecules of one atom
void writeRunInput(const std::filesystem::path& fileName)
{
    gmx_mtop_t mtop;
    mtop.name = put_symtab(&mtop.symtab, "test");
    mtop.moltype.resize(1);
    gmx_moltype_t& moltype = mtop.moltype[0];
    moltype.name           = put_symtab(&mtop.symtab, "atom");
    init_t_atoms(&moltype.atoms, 1, false);
    moltype.atoms.haveMass    = true;
    moltype.atoms.haveCharge  = true;
    moltype.atoms.haveType    = true;
    moltype.atoms.haveBState  = true;
    moltype.atoms.atomname[0] = moltype.name;
    snew(moltype.atoms.atomtype, 1);
    snew(moltype.atoms.atomtypeB, 1);
    moltype.atoms.atomtype[0]  = moltype.name;
    moltype.atoms.atomtypeB[0] = moltype.name;
    t_atoms_set_resinfo(&moltype.atoms, 0, &mtop.symtab, "atom", 1, ' ', 0, ' ');
    const int excludedAtom[] = { 0 };
    moltype.excls.pushBack(excludedAtom);
    mtop.molblock.resize(1);
    mtop.molblock[0].type = 0;
    mtop.molblock[0].nmol = 2;
    mtop.natoms           = 2;
    mtop.finalize();

    t_inputrec ir;
    ir.fepvals->sc_r_power = 6; // the only supported value
    ir.params              = new KeyValueTreeObject;
    ir.internalParameters  = std::make_unique<KeyValueTreeObject>();

    t_state state;
    state.addEntry(StateEntry::X);
    state.changeNumAtoms(mtop.natoms);
    write_tpx_state(fileName, &ir, &state, mtop);
}

//! Reads a run input file, returns whether that ended without an error
bool readsRunInput(const std::filesystem::path& fileName)
{
    try
    {
        t_inputrec ir;
        t_state    state;
        gmx_mtop_t mtop;
        read_tpx_state(fileName, &ir, &state, &mtop);
        return true;
    }
    catch (const std::runtime_error&)
    {
    }
    catch (const GromacsException&)
    {
    }
    return false;
}

//! Exits with an error when \p isValid is false
void require(bool isValid, const char* description)
{
    if (!isValid)
    {
        std::fprintf(stderr, "Failed: %s\n", description);
        std::exit(1);
    }
}

/*! \brief Damages a file at each position and cuts it at each length, then exits with 0
 *
 * A wrong value can be harmless, so that reading may succeed, but it should never end the process.
 */
[[noreturn]] void readDamagedRunInputsAndExit(const std::filesystem::path& fileName)
{
    gmx_set_error_handler(throwOnFatalError);
    writeRunInput(fileName);
    require(readsRunInput(fileName), "reading without damage");
    const int size = std::filesystem::file_size(fileName);
    for (int offset = 0; offset + 4 <= size; offset++)
    {
        std::fstream file(fileName, std::ios::in | std::ios::out | std::ios::binary);
        char         original[4];
        file.seekg(offset);
        file.read(original, 4);
        for (const char* value : { "\xff\xff\xff\xff", "\x7f\xff\xff\xff" })
        {
            std::fprintf(stderr, "Offset %d of %d\n", offset, size);
            file.seekp(offset);
            file.write(value, 4).flush();
            readsRunInput(fileName);
        }
        file.seekp(offset);
        file.write(original, 4).flush();
    }
    require(readsRunInput(fileName), "reading after the damage was repaired");
    for (int newSize = size - 1; newSize >= 0; newSize--)
    {
        std::filesystem::resize_file(fileName, newSize);
        require(!readsRunInput(fileName), "error for an incomplete file");
    }
    // Without the check for leaks, a read that stops with an error does not release all memory
    std::_Exit(0);
}

#if GTEST_HAS_DEATH_TEST
// Needs a process of its own, because the error handler can not be restored
TEST(RunInputFileDeathTest, StopsWithAnErrorOnDamagedFiles)
{
    TestFileManager             fileManager;
    const std::filesystem::path fileName = fileManager.getTemporaryFilePath("damaged.tpr");
    EXPECT_EXIT(readDamagedRunInputsAndExit(fileName), ::testing::ExitedWithCode(0), "");
}
#endif

} // namespace
} // namespace test
} // namespace gmx
