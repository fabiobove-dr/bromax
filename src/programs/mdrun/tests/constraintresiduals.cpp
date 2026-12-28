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
 * Checks constraint lengths and energy conservation in simulations with constraints.
 *
 * The lengths of all constraints are measured in the trajectory and compared with the
 * lengths in the run input file. The energy fluctuations of simulations over the same time with
 * different time steps are compared, because they are proportional to the square of the
 * time step for a correct integration of the constrained equations of motion.
 *
 * \ingroup module_mdrun_integration_tests
 */
#include "gmxpre.h"

#include <cmath>

#include <algorithm>
#include <array>
#include <numeric>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "gromacs/fileio/tpxio.h"
#include "gromacs/mdtypes/inputrec.h"
#include "gromacs/mdtypes/state.h"
#include "gromacs/pbcutil/pbc.h"
#include "gromacs/topology/ifunc.h"
#include "gromacs/topology/topology.h"
#include "gromacs/trajectory/energyframe.h"
#include "gromacs/trajectory/trajectoryframe.h"
#include "gromacs/utility/stringutil.h"

#include "testutils/testfilemanager.h"
#include "testutils/trajectoryreader.h"

#include "energyreader.h"
#include "moduletest.h"

namespace gmx
{
namespace test
{
namespace
{

//! A distance that is kept fixed by a constraint algorithm
struct FixedDistance
{
    int    i;
    int    j;
    double length;
};

//! The largest and the root-mean-square relative deviation of a set of distances
struct Residual
{
    double max        = 0;
    double sumSquares = 0;
    int    count      = 0;

    double rms() const { return std::sqrt(sumSquares / count); }
};

//! Adds the deviations of \p distances in one frame to \p residual
void addResidual(const std::vector<FixedDistance>& distances,
                 const t_pbc&                      pbc,
                 const TrajectoryFrame&            frame,
                 Residual*                         residual)
{
    for (const FixedDistance& distance : distances)
    {
        rvec dx;
        pbc_dx(&pbc, frame.x()[distance.i], frame.x()[distance.j], dx);
        const double length =
                std::sqrt(double(dx[XX]) * dx[XX] + double(dx[YY]) * dx[YY] + double(dx[ZZ]) * dx[ZZ]);
        const double deviation = std::fabs(length / distance.length - 1);
        residual->max          = std::max(residual->max, deviation);
        residual->sumSquares += deviation * deviation;
        residual->count++;
    }
}

/*! \brief A time step and the largest deviations that are accepted for LINCS with its default settings
 *
 * The deviations depend on the velocities. The limits hold for the velocities in the input.
 */
struct TimeStep
{
    int    numSteps;
    double lincsMax;
    double lincsRms;
};

//! The simulations all take 0.2 ps, so the time steps are 2, 1 and 0.5 fs
const std::array<TimeStep, 3> c_timeSteps = {
    { { 100, 5e-5, 1.2e-5 }, { 200, 2e-5, 3e-6 }, { 400, 1e-5, 1.6e-6 } }
};

//! The integrator and the algorithm for the constraints of the solute
struct Settings
{
    const char* name;
    const char* integrator;
    const char* algorithm;
};

class ConstraintResidualsTest : public MdrunTestFixture, public ::testing::WithParamInterface<Settings>
{
public:
    //! Stores the value in the XML report and checks that it is within the limits
    static void check(const std::string& name, double value, double lower, double upper)
    {
        RecordProperty(name, formatString("%.3g (limits %.3g %.3g)", value, lower, upper));
        EXPECT_GE(value, lower) << name;
        EXPECT_LE(value, upper) << name;
    }
};

TEST_P(ConstraintResidualsTest, WithinTolerance)
{
    // Acetamide with constraints on all bonds in 56 water molecules that use SETTLE
    const std::string system = "freeenergy/coulandvdwtogether";
    runner_.topFileName_     = TestFileManager::getInputFilePath(system + "/topol.top").string();
    runner_.groFileName_     = TestFileManager::getInputFilePath(system + "/conf.gro").string();

    // grompp warns that the centre-of-mass motion is not removed
    runner_.setMaxWarn(1);

    // Fluctuation of the conserved energy for each time step
    std::vector<double> fluctuations;
    for (const TimeStep& timeStep : c_timeSteps)
    {
        const int    numSteps     = timeStep.numSteps;
        const double femtoseconds = 200.0 / numSteps;
        // The interactions are smooth at the cutoff, so that they do not disturb the energy
        runner_.useStringAsMdpFile(formatString("integrator = %s\nconstraint-algorithm = %s\ndt = %g\nnsteps = %d\n",
                                                GetParam().integrator,
                                                GetParam().algorithm,
                                                femtoseconds / 1000,
                                                numSteps)
                                   + "constraints = all-bonds\n"
                                     "nstcalcenergy = 1\nnstenergy = 1\nnstxout = 1\n"
                                     "comm-mode = none\n"
                                     "verlet-buffer-tolerance = -1\nnstlist = 5\nrlist = 1.0\n"
                                     "coulombtype = PME\nrcoulomb = 0.9\newald-rtol = 1e-6\n"
                                     "fourierspacing = 0.1\npme-order = 6\n"
                                     "vdw-modifier = force-switch\nrvdw-switch = 0.7\nrvdw = 0.9\n");
        ASSERT_EQ(0, runner_.callGrompp());
        ASSERT_EQ(0, runner_.callMdrun());

        t_inputrec ir;
        t_state    state;
        gmx_mtop_t mtop;
        read_tpx_state(runner_.tprFileName_, &ir, &state, &mtop);
        std::vector<FixedDistance> constraints;
        std::vector<FixedDistance> settles;
        int                        offset = 0;
        for (const gmx_molblock_t& block : mtop.molblock)
        {
            const gmx_moltype_t& type = mtop.moltype[block.type];
            for (int molecule = 0; molecule < block.nmol; molecule++, offset += type.atoms.nr)
            {
                const auto& constraintList = type.ilist[InteractionFunction::Constraints].iatoms;
                for (size_t k = 0; k < constraintList.size(); k += 3)
                {
                    constraints.push_back({ offset + constraintList[k + 1],
                                            offset + constraintList[k + 2],
                                            mtop.ffparams.iparams[constraintList[k]].constr.dA });
                }
                const auto& settleList = type.ilist[InteractionFunction::SETTLE].iatoms;
                for (size_t k = 0; k < settleList.size(); k += 4)
                {
                    const auto& parameters = mtop.ffparams.iparams[settleList[k]].settle;
                    const int   o          = offset + settleList[k + 1];
                    const int   h1         = offset + settleList[k + 2];
                    const int   h2         = offset + settleList[k + 3];
                    settles.push_back({ o, h1, parameters.doh });
                    settles.push_back({ o, h2, parameters.doh });
                    settles.push_back({ h1, h2, parameters.dhh });
                }
            }
        }
        ASSERT_EQ(constraints.size(), 8);
        ASSERT_EQ(settles.size(), 3 * 56);

        t_pbc pbc;
        set_pbc(&pbc, ir.pbcType, state.box);
        Residual              constraintResidual;
        Residual              settleResidual;
        TrajectoryFrameReader trajectory(runner_.fullPrecisionTrajectoryFileName_);
        int                   numFrames = 0;
        for (; trajectory.readNextFrame(); numFrames++)
        {
            const TrajectoryFrame frame = trajectory.frame();
            addResidual(constraints, pbc, frame, &constraintResidual);
            addResidual(settles, pbc, frame, &settleResidual);
        }
        EXPECT_EQ(numFrames, numSteps + 1);

        const auto energyReader = openEnergyFileToReadTerms(runner_.edrFileName_, { "Total Energy" });
        std::vector<double> energies;
        while (energyReader->readNextFrame())
        {
            energies.push_back(energyReader->frame().at("Total Energy"));
        }
        ASSERT_EQ(energies.size(), numSteps + 1);
        const double mean = std::accumulate(energies.begin(), energies.end(), 0.0) / energies.size();
        double sumSquares = 0;
        for (const double energy : energies)
        {
            sumSquares += (energy - mean) * (energy - mean);
        }
        fluctuations.push_back(std::sqrt(sumSquares / energies.size()));

        const std::string suffix = formatString("%gfs", femtoseconds);
        // SHAKE iterates until all deviations are within shake-tol, which is 1e-4 by default
        const bool useShake = std::string(GetParam().algorithm) == "shake";
        check("ConstraintMax" + suffix, constraintResidual.max, 0, useShake ? 1.05e-4 : timeStep.lincsMax);
        check("ConstraintRms" + suffix, constraintResidual.rms(), 0, useShake ? 6e-5 : timeStep.lincsRms);
        // SETTLE is exact, so only rounding remains
        check("SettleMax" + suffix, settleResidual.max, 0, GMX_DOUBLE ? 5e-14 : 1e-5);
        check("SettleRms" + suffix, settleResidual.rms(), 0, GMX_DOUBLE ? 3e-15 : 1.5e-6);
        RecordProperty("EnergyFluctuation" + suffix, formatString("%.4g kJ/mol", fluctuations.back()));
    }
    // Halving the time step should reduce the fluctuations by a factor of 4.
    for (size_t i = 1; i < fluctuations.size(); i++)
    {
        check(formatString("EnergyFluctuationRatio%zu", i), fluctuations[i - 1] / fluctuations[i], 3.7, 4.6);
    }
}

const Settings c_settings[] = { { "MdLincs", "md", "lincs" },
                                { "MdVvLincs", "md-vv", "lincs" },
                                { "MdShake", "md", "shake" } };

INSTANTIATE_TEST_SUITE_P(Algorithms,
                         ConstraintResidualsTest,
                         ::testing::ValuesIn(c_settings),
                         [](const auto& testInfo) { return std::string(testInfo.param.name); });

} // namespace
} // namespace test
} // namespace gmx
