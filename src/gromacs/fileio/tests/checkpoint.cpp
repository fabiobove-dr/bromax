/*
 * This file is part of the GROMACS molecular simulation package.
 *
 * Copyright 2020- The GROMACS Authors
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
 *
 * \brief Tests routines in checkpoint.h .
 *
 * \author Christian Blau <blau@kth.se>
 */

#include "gmxpre.h"

#include "gromacs/fileio/checkpoint.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>

#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "gromacs/compat/pointers.h"
#include "gromacs/fileio/gmxfio.h"
#include "gromacs/fileio/trxio.h"
#include "gromacs/mdrunutility/mdmodulesnotifiers.h"
#include "gromacs/mdtypes/checkpointdata.h"
#include "gromacs/mdtypes/df_history.h"
#include "gromacs/mdtypes/energyhistory.h"
#include "gromacs/mdtypes/md_enums.h"
#include "gromacs/mdtypes/observableshistory.h"
#include "gromacs/mdtypes/pullhistory.h"
#include "gromacs/mdtypes/state.h"
#include "gromacs/trajectory/trajectoryframe.h"
#include "gromacs/utility/exceptions.h"
#include "gromacs/utility/fatalerror.h"
#include "gromacs/utility/keyvaluetree.h"
#include "gromacs/utility/keyvaluetreebuilder.h"
#include "gromacs/utility/real.h"
#include "gromacs/utility/stringutil.h"

#include "testutils/testasserts.h"
#include "testutils/testfilemanager.h"

namespace gmx
{
namespace test
{
namespace
{

TEST(Checkpoint, ReadingThrowsWhenValueNotPresent)
{
    KeyValueTreeObject kvtObject;
    std::int64_t       readValue = 0;
    EXPECT_THROW_GMX(readKvtCheckpointValue(compat::make_not_null(&readValue), "non", "sense", kvtObject),
                     gmx::InternalError);
}

TEST(Checkpoint, ReadingDoesNotThrowWhenValuePresent)
{
    int64_t             value      = 37;
    std::string         name       = "checkpointedInteger";
    std::string         identifier = "testingmodule";
    KeyValueTreeBuilder kvtBuilder;
    writeKvtCheckpointValue(value, name, identifier, kvtBuilder.rootObject());
    const auto kvtObject = kvtBuilder.build();
    int64_t    readValue = 0;
    EXPECT_NO_THROW_GMX(
            readKvtCheckpointValue(compat::make_not_null(&readValue), name, identifier, kvtObject));
}

TEST(Checkpoint, KvtRoundTripInt64)
{
    int64_t             value      = INT64_MAX;
    std::string         name       = "checkpointedInteger";
    std::string         identifier = "testingmodule";
    KeyValueTreeBuilder kvtBuilder;
    writeKvtCheckpointValue(value, name, identifier, kvtBuilder.rootObject());
    const auto kvtObject = kvtBuilder.build();
    int64_t    readValue = 0;
    readKvtCheckpointValue(compat::make_not_null(&readValue), name, identifier, kvtObject);
    EXPECT_EQ(value, readValue);
}

TEST(Checkpoint, KvtRoundTripReal)
{
    real                value      = 926.7;
    std::string         name       = "checkpointedReal";
    std::string         identifier = "testingmodule";
    KeyValueTreeBuilder kvtBuilder;
    writeKvtCheckpointValue(value, name, identifier, kvtBuilder.rootObject());
    const auto kvtObject = kvtBuilder.build();
    real       readValue = 0;
    readKvtCheckpointValue(compat::make_not_null(&readValue), name, identifier, kvtObject);
    EXPECT_EQ(value, readValue);
}

//! Turns a fatal error into an exception
[[noreturn]] void throwOnFatalError(const char* /*title*/,
                                    const std::string& message,
                                    const std::filesystem::path& /*file*/,
                                    int /*line*/)
{
    throw std::runtime_error(message);
}

//! Writes a small checkpoint file that has most of the optional parts
void writeCheckpoint(const std::filesystem::path& fileName)
{
    t_state state;
    state.setFlags(enumValueToBitMask(StateEntry::X) | enumValueToBitMask(StateEntry::V));
    state.changeNumAtoms(2);
    state.x[1]   = { 1, 2, 3 };
    state.v[1]   = { 4, 5, 6 };
    state.dfhist = std::make_shared<df_history_t>(2);

    ObservablesHistory observables;
    observables.energyHistory                           = std::make_unique<energyhistory_t>();
    observables.energyHistory->nsum                     = 1;
    observables.energyHistory->ener_sum                 = { 1, 2 };
    observables.energyHistory->ener_sumSqDev            = { 3, 4 };
    observables.energyHistory->deltaHForeignLambdas     = std::make_unique<delta_h_history_t>();
    observables.energyHistory->deltaHForeignLambdas->dh = { { 5, 6 }, { 7 } };
    observables.pullHistory                             = std::make_unique<PullHistory>();
    observables.pullHistory->numValuesInXSum            = 1;
    observables.pullHistory->pullCoordinateSums.resize(1);
    observables.pullHistory->pullGroupSums.resize(1);

    CheckpointHeaderContents header = {};
    header.file_version             = CheckPointVersion::CurrentVersion;
    header.double_prec              = GMX_DOUBLE;
    header.natoms                   = state.numAtoms();
    header.nlambda                  = 2;
    header.flags_state              = state.flags();

    std::vector<gmx_file_position_t> outputFiles(1);
    WriteCheckpointDataHolder        modularSimulatorData;
    write_checkpoint_data(fileName,
                          header,
                          true,
                          LambdaWeightCalculation::No,
                          &state,
                          &observables,
                          MDModulesNotifiers(),
                          &outputFiles,
                          &modularSimulatorData);
}

//! Reads a checkpoint file in both ways, returns whether that ended without an error
bool readsCheckpoint(const std::filesystem::path& fileName)
{
    bool       success = true;
    t_trxframe frame;
    clear_trxframe(&frame, true);
    FILE*                       list   = std::fopen("/dev/null", "w");
    const std::function<void()> read[] = { [&]() { read_checkpoint_trxframe(fileName, &frame); },
                                           [&]() { list_checkpoint(fileName, list); } };
    for (const auto& function : read)
    {
        try
        {
            function();
        }
        catch (const std::runtime_error&)
        {
            success = false;
        }
        catch (const GromacsException&)
        {
            success = false;
        }
    }
    std::fclose(list);
    done_frame(&frame);
    return success;
}

/*! \brief Damages each value of a checkpoint file in turn and reads the file, then exits with 0
 *
 * That covers any count, type and size in the file. A wrong value can be harmless, so that
 * reading may succeed, but it should never end the process.
 */
[[noreturn]] void readDamagedCheckpointsAndExit(const std::filesystem::path& fileName)
{
    gmx_set_error_handler(throwOnFatalError);
    writeCheckpoint(fileName);
    if (!readsCheckpoint(fileName))
    {
        std::fprintf(stderr, "Can not read the file without damage\n");
        std::exit(1);
    }
    const int size      = std::filesystem::file_size(fileName);
    int       numErrors = 0;
    for (int offset = 0; offset < size; offset += 4)
    {
        for (const char* value : { "\xff\xff\xff\xff", "\x7f\xff\xff\xff", "\x00\x00\x04\x00" })
        {
            std::fprintf(stderr, "Offset %d of %d\n", offset, size);
            writeCheckpoint(fileName);
            {
                std::fstream file(fileName, std::ios::in | std::ios::out | std::ios::binary);
                file.seekp(offset);
                file.write(value, 4);
            }
            numErrors += readsCheckpoint(fileName) ? 0 : 1;
        }
    }
    std::exit(numErrors > 0 ? 0 : 1);
}

#if GTEST_HAS_DEATH_TEST
// Needs a process of its own, because the error handler can not be restored
TEST(CheckpointFileDeathTest, StopsWithAnErrorOnDamagedFiles)
{
    TestFileManager             fileManager;
    const std::filesystem::path fileName = fileManager.getTemporaryFilePath("state.cpt");
    EXPECT_EXIT(readDamagedCheckpointsAndExit(fileName), ::testing::ExitedWithCode(0), "");
}
#endif

} // namespace
} // namespace test
} // namespace gmx
