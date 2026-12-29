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
 * Checks forces, energies and virials of mdrun against results that do not
 * come from GROMACS itself.
 *
 * Three kinds of checks are made:
 *
 * - DirectSumTest compares mdrun with a plain double-precision sum over all
 *   pairs that is implemented in this file. It covers Lennard-Jones,
 *   reaction-field and Ewald electrostatics, exclusions, 1-4 interactions and
 *   rectangular and triclinic periodic boundary conditions.
 * - FiniteDifferenceTest compares the forces and the virial of mdrun with
 *   central differences of the energies of mdrun. It covers force fields and
 *   settings for which no reference implementation is available, but it can
 *   not detect an interaction that is missing in both the energy and the force.
 *
 * - LambdaDerivativeTest compares dH/dlambda and the forces of mdrun with
 *   differences of its energies for perturbed systems. The energies and forces of the
 *   end states of one of the systems are also compared with the direct sum.
 *
 * Units are the GROMACS units: nm, kJ/mol, kJ/mol/nm and e. The virial follows
 * the GROMACS convention, W = -1/2 sum_i x_i (x) F_i, so that a homogeneous strain
 * x_a -> x_a + e x_b of the coordinates and the box gives dU/de = 2 W_ab.
 *
 * The original, translated, wrapped and permuted configurations are all compared
 * with the direct sum, which also verifies that the result does not depend on them.
 *
 * These tests verify the implementation, not the accuracy of a force field.
 *
 * \ingroup module_mdrun_integration_tests
 */
#include "gmxpre.h"

#include <cmath>
#include <cstdio>

#include <algorithm>
#include <array>
#include <limits>
#include <string>
#include <tuple>
#include <vector>

#include <gtest/gtest.h>

#include "gromacs/fileio/trrio.h"
#include "gromacs/math/units.h"
#include "gromacs/random/threefry.h"
#include "gromacs/random/uniformrealdistribution.h"
#include "gromacs/trajectory/energyframe.h"
#include "gromacs/trajectory/trajectoryframe.h"
#include "gromacs/utility/arrayref.h"
#include "gromacs/utility/real.h"
#include "gromacs/utility/stringutil.h"
#include "gromacs/utility/textwriter.h"
#include "gromacs/utility/vec.h"
#include "gromacs/utility/vectypes.h"

#include "testutils/cmdlinetest.h"
#include "testutils/trajectoryreader.h"

#include "programs/mdrun/tests/energyreader.h"

#include "moduletest.h"

namespace gmx
{
namespace test
{
namespace
{

//! Machine epsilon of the coordinates, forces and energies in this build
constexpr double c_epsilon = std::numeric_limits<real>::epsilon();

//! The box vectors as rows
using Box = std::array<RVec, DIM>;

//! A configuration to evaluate
struct Configuration
{
    std::vector<RVec> x;
    Box               box;
    //! The coupling parameter, which is only used for perturbed systems
    real lambda = 0;
};

//! Energy, forces and virial of one configuration
struct Evaluation
{
    double                                   energy = 0;
    std::vector<DVec>                        forces;
    std::array<std::array<double, DIM>, DIM> virial = {};
    //! The derivative of the energy with respect to lambda, when requested
    double dhdl = 0;
};

//! The virial components to check; the virial is symmetric
constexpr std::array<std::array<int, 2>, 6> c_virialComponents = {
    { { XX, XX }, { YY, YY }, { ZZ, ZZ }, { XX, YY }, { XX, ZZ }, { YY, ZZ } }
};

//! Applies the homogeneous strain v_a -> v_a + strain v_b to \p vectors
void applyStrain(ArrayRef<RVec> vectors, const std::array<int, 2>& component, double strain)
{
    for (RVec& v : vectors)
    {
        v[component[0]] += strain * v[component[1]];
    }
}

//! Returns the root mean square of the force components
double rmsForce(ArrayRef<const DVec> forces)
{
    double sum = 0;
    for (const DVec& f : forces)
    {
        sum += f.norm2();
    }
    return std::sqrt(sum / (DIM * forces.size()));
}

//! Test fixture with the steps that all tests in this file share
class ForceConsistencyTest : public MdrunTestFixture
{
protected:
    //! Returns options to run on the CPU, because the tolerances have not been checked on GPUs
    static CommandLine cpuCaller()
    {
        CommandLine caller;
        caller.addOption("-nb", "cpu");
        return caller;
    }

    //! Runs mdrun on the prepared input and returns the configuration with its evaluation
    std::tuple<Configuration, Evaluation> evaluateInput()
    {
        EXPECT_EQ(0, runner_.callGrompp());
        EXPECT_EQ(0, runner_.callMdrun(cpuCaller()));

        Configuration configuration;
        Evaluation    evaluation;
        // The frame refers to data of the reader
        TrajectoryFrameReader reader(runner_.fullPrecisionTrajectoryFileName_);
        const TrajectoryFrame frame = reader.frame();
        configuration.x.assign(frame.x().begin(), frame.x().end());
        evaluation.forces.assign(frame.f().begin(), frame.f().end());
        for (int a = 0; a < DIM; a++)
        {
            configuration.box[a] = { frame.box()[a][XX], frame.box()[a][YY], frame.box()[a][ZZ] };
        }

        const std::array<std::string, DIM> axes  = { "X", "Y", "Z" };
        std::vector<std::string>           terms = { "Potential" };
        for (const std::string& a : axes)
        {
            for (const std::string& b : axes)
            {
                terms.push_back(formatString("Vir-%s%s", a.c_str(), b.c_str()));
            }
        }
        const EnergyFrame energies = openEnergyFileToReadTerms(runner_.edrFileName_, terms)->frame();
        evaluation.energy = energies.at("Potential");
        for (int a = 0; a < DIM; a++)
        {
            for (int b = 0; b < DIM; b++)
            {
                evaluation.virial[a][b] = energies.at("Vir-" + axes[a] + axes[b]);
                // The checks take the maximum over the components, which can pass over a NaN
                EXPECT_TRUE(std::isfinite(evaluation.virial[a][b])) << axes[a] << axes[b];
            }
        }
        return { configuration, evaluation };
    }

    /*! \brief Returns the energies and forces of \p configurations, which are computed by one rerun
     *
     * Also returns the energy term \p derivativeTerm as dH/dlambda when it is not empty. */
    std::vector<Evaluation> rerun(ArrayRef<const Configuration> configurations,
                                  const std::string&            derivativeTerm = "")
    {
        const std::string fileName = fileManager_.getTemporaryFilePath("configurations.trr").string();
        t_fileio* file = gmx_trr_open(fileName, "w");
        for (Index i = 0; i < configurations.ssize(); i++)
        {
            const Configuration& c = configurations[i];
            gmx_trr_write_frame(file,
                                i,
                                i,
                                c.lambda,
                                as_rvec_array(c.box.data()),
                                gmx::ssize(c.x),
                                as_rvec_array(c.x.data()),
                                nullptr,
                                nullptr);
        }
        gmx_trr_close(file);

        CommandLine caller = cpuCaller();
        caller.addOption("-rerun", fileName);
        EXPECT_EQ(0, runner_.callMdrun(caller));

        std::vector<Evaluation>  evaluations;
        std::vector<std::string> terms = { "Potential" };
        if (!derivativeTerm.empty())
        {
            terms.push_back(derivativeTerm);
        }
        const auto            energyReader = openEnergyFileToReadTerms(runner_.edrFileName_, terms);
        TrajectoryFrameReader forceReader(runner_.fullPrecisionTrajectoryFileName_);
        while (energyReader->readNextFrame() && forceReader.readNextFrame())
        {
            Evaluation        evaluation;
            const EnergyFrame energies = energyReader->frame();
            evaluation.energy          = energies.at("Potential");
            if (!derivativeTerm.empty())
            {
                evaluation.dhdl = energies.at(derivativeTerm);
            }
            const auto frame = forceReader.frame();
            evaluation.forces.assign(frame.f().begin(), frame.f().end());
            evaluations.push_back(evaluation);
        }
        return evaluations;
    }

    //! Adds pairs of configurations with opposite random displacements up to \p step to \p configurations
    void addDisplaced(const Configuration& configuration, double step, std::vector<Configuration>* configurations)
    {
        for (int direction = 0; direction < sc_numDirections; direction++)
        {
            Configuration forward  = configuration;
            Configuration backward = configuration;
            for (size_t i = 0; i < configuration.x.size(); i++)
            {
                const DVec displacement(random(), random(), random());
                forward.x[i] += (displacement * step).toRVec();
                backward.x[i] -= (displacement * step).toRVec();
            }
            configurations->push_back(forward);
            configurations->push_back(backward);
        }
    }

    /*! \brief Returns the largest difference of \p forces and the energies of displaced configurations
     *
     * The configurations are those of addDisplaced(). The result is relative to the RMS force. */
    static double maxForceError(ArrayRef<const DVec>          forces,
                                ArrayRef<const Configuration> configurations,
                                ArrayRef<const Evaluation>    evaluations)
    {
        double maxError = 0;
        for (int pair = 0; pair < 2 * sc_numDirections; pair += 2)
        {
            // Use the displacement after rounding to the precision of the coordinates
            double work     = 0;
            double distance = 0;
            for (Index i = 0; i < forces.ssize(); i++)
            {
                const DVec displacement =
                        configurations[pair].x[i].toDVec() - configurations[pair + 1].x[i].toDVec();
                work += forces[i].dot(displacement);
                distance += displacement.norm2();
            }
            const double decrease = evaluations[pair + 1].energy - evaluations[pair].energy;
            maxError = std::max(maxError, std::fabs(decrease - work) / std::sqrt(distance));
        }
        return maxError / rmsForce(forces);
    }

    //! Records \p value in the test report and expects that it is at most \p tolerance
    static void check(const std::string& name, double value, double tolerance)
    {
        RecordProperty(name, formatString("%.3g (tolerance %.3g)", value, tolerance));
        EXPECT_LE(value, tolerance) << name;
    }

    //! Random numbers in [-1, 1) that are the same on all platforms
    double random() { return uniform_(rng_); }

    //! The number of random displacements to test forces with
    static constexpr int sc_numDirections = 8;

    //! The mdp options for a single evaluation that all tests use
    static constexpr const char* sc_commonMdp =
            "integrator              = md\n"
            "nsteps                  = 0\n"
            "continuation            = yes\n"
            "nstcalcenergy           = 1\n"
            "nstenergy               = 1\n"
            "nstxout                 = 1\n"
            "nstfout                 = 1\n"
            "verlet-buffer-tolerance = -1\n";

    void prepareChains(bool isTriclinic, bool isPerturbed, const std::string& mdp);

private:
    ThreeFry2x64<>                  rng_{ 86, RandomDomain::Other };
    UniformRealDistribution<double> uniform_{ -1, 1 };
};

/*! \name The system for the direct sum
 *
 * Chains of five atoms, by default without bonded potentials. Atoms that are up to three
 * bonds apart are excluded, and atoms 1-4 and 2-5 have a 1-4 interaction with its
 * own Lennard-Jones parameters. The parameters differ between the atoms, so that
 * exchanging or omitting an interaction changes the result.
 * \{
 */
constexpr int    c_atomsPerChain = 5;
constexpr int    c_chainsPerAxis = 3;
constexpr int    c_numExclusions = 3;
constexpr double c_boxLength     = 1.95;
constexpr double c_cutoff        = 0.8;
constexpr double c_fudgeQQ       = 0.5;

//! The parameters of the atoms of a chain and of its 1-4 interactions
struct ChainParameters
{
    std::array<double, c_atomsPerChain> charge;
    std::array<double, c_atomsPerChain> c6;
    std::array<double, c_atomsPerChain> c12;
    double                              pairC6;
    double                              pairC12;
};

constexpr ChainParameters c_stateA = { { 0.4, -0.3, 0.2, -0.5, 0.2 },
                                       { 1e-3, 2e-3, 1e-3, 2e-3, 1e-3 },
                                       { 4e-7, 9e-7, 4e-7, 9e-7, 4e-7 },
                                       5e-4,
                                       3e-7 };
//! The end state of the perturbed system, in which one of the atoms does not interact
constexpr ChainParameters c_stateB = { { 0.1, -0.4, 0, 0.5, -0.2 },
                                       { 2e-3, 1e-3, 0, 1e-3, 2e-3 },
                                       { 8e-7, 4e-7, 0, 5e-7, 9e-7 },
                                       1e-3,
                                       4e-7 };
//! \}

//! The electrostatics models of the direct sum
enum class Electrostatics
{
    ReactionField,
    Ewald
};

//! Settings of mdrun to compare with the direct sum
struct DirectSumSettings
{
    //! Name for the test
    const char* name;
    //! The model that the settings approximate
    Electrostatics electrostatics;
    //! The electrostatics settings for mdrun
    const char* mdp;
    /*! \brief Error of the approximation, relative to the largest contributions
     *
     * This is about twice the largest error in double precision with 100 random seeds. */
    double approximationError;
};

const std::array<DirectSumSettings, 3> c_directSumSettings = { {
        // The interpolation of the table for 1-4 interactions dominates the error
        { "ReactionField",
          Electrostatics::ReactionField,
          "coulombtype = Reaction-field\nepsilon-rf = 0\n",
          4e-8 },
        { "Pme",
          Electrostatics::Ewald,
          "coulombtype = PME\nfourierspacing = 0.05\npme-order = 4\newald-rtol = 1e-5\n",
          2e-3 },
        { "PmeFine",
          Electrostatics::Ewald,
          "coulombtype = PME\nfourierspacing = 0.05\npme-order = 8\newald-rtol = 1e-7\n",
          1e-5 },
} };

/*! \brief Evaluates the system in double precision with a sum over all pairs
 *
 * With r in nm, f = 1/(4 pi eps0) and cutoff rc, the energy is the sum of
 *
 * - C12 (r^-12 - rc^-12) - C6 (r^-6 - rc^-6) for pairs within rc that are not
 *   excluded, with geometric combination of C6 and C12;
 * - C12 r^-12 - C6 r^-6 + fudgeQQ f q_i q_j / r for 1-4 pairs;
 * - for reaction field with infinite permittivity, f q_i q_j (1/r + k r^2 - c) with
 *   k = 1/(2 rc^3) and c = 3/(2 rc) for pairs within rc, where excluded pairs
 *   lack the term 1/r, and - f c q_i^2 / 2 for each atom;
 * - for Ewald, the energy of the infinite lattice with conducting boundary, without
 *   f q_i q_j / r for excluded pairs. The splitting parameter and cutoffs are
 *   unrelated to those of mdrun and leave a relative error of about 1e-8.
 */
Evaluation directSum(const std::vector<DVec>&     x,
                     const std::array<DVec, DIM>& box,
                     Electrostatics               electrostatics,
                     const ChainParameters&       parameters)
{
    const int  numAtoms = gmx::ssize(x);
    const bool isEwald  = electrostatics == Electrostatics::Ewald;
    // Parameters of the Ewald sum, in nm^-1, nm and nm^-1
    constexpr double beta       = 3.5;
    constexpr double realCutoff = 1.2;
    constexpr double waveCutoff = 5.5;

    const double k = 0.5 / (c_cutoff * c_cutoff * c_cutoff);
    const double c = 1.5 / c_cutoff;

    Evaluation result;
    result.forces.assign(numAtoms, { 0, 0, 0 });
    // Adds factor u (x) v to the virial
    const auto addVirial = [&](const DVec& u, const DVec& v, double factor)
    {
        for (int a = 0; a < DIM; a++)
        {
            for (int b = 0; b < DIM; b++)
            {
                result.virial[a][b] += factor * u[a] * v[b];
            }
        }
    };
    const auto addPair = [&](int i, int j, const DVec& dx, double energy, double minusDerivativeOverR)
    {
        result.energy += energy;
        result.forces[i] += dx * minusDerivativeOverR;
        result.forces[j] -= dx * minusDerivativeOverR;
        addVirial(dx, dx, -0.5 * minusDerivativeOverR);
    };

    for (int i = 0; i < numAtoms; i++)
    {
        const int typeI = i % c_atomsPerChain;
        result.energy -= c_one4PiEps0 * parameters.charge[typeI] * parameters.charge[typeI]
                         * (isEwald ? beta / std::sqrt(M_PI) : 0.5 * c);
        for (int j = i + 1; j < numAtoms; j++)
        {
            const int    typeJ      = j % c_atomsPerChain;
            const int    separation = i / c_atomsPerChain == j / c_atomsPerChain ? j - i : numAtoms;
            const bool   isExcluded = separation <= c_numExclusions;
            const double qq = c_one4PiEps0 * parameters.charge[typeI] * parameters.charge[typeJ];

            DVec dx0 = x[i] - x[j];
            for (int d = DIM - 1; d >= 0; d--)
            {
                dx0 -= box[d] * std::round(dx0[d] / box[d][d]);
            }
            DVec nearest = dx0;
            for (int image = 0; image < 27; image++)
            {
                const std::array<int, DIM> shift = { image % 3 - 1, image / 3 % 3 - 1, image / 9 - 1 };
                DVec dx = dx0;
                for (int d = 0; d < DIM; d++)
                {
                    dx += box[d] * static_cast<double>(shift[d]);
                }
                const double r2 = dx.norm2();
                const double r  = std::sqrt(r2);
                if (r2 < nearest.norm2())
                {
                    nearest = dx;
                }
                if (r < c_cutoff && !isExcluded)
                {
                    const double c6     = std::sqrt(parameters.c6[typeI] * parameters.c6[typeJ]);
                    const double c12    = std::sqrt(parameters.c12[typeI] * parameters.c12[typeJ]);
                    const double rinv6  = 1 / (r2 * r2 * r2);
                    const double shift6 = std::pow(c_cutoff, -6);
                    addPair(i,
                            j,
                            dx,
                            c12 * (rinv6 * rinv6 - shift6 * shift6) - c6 * (rinv6 - shift6),
                            (12 * c12 * rinv6 * rinv6 - 6 * c6 * rinv6) / r2);
                }
                if (isEwald && r < realCutoff)
                {
                    const double energy = qq * std::erfc(beta * r) / r;
                    const double gauss = qq * 2 * beta / std::sqrt(M_PI) * std::exp(-beta * beta * r2);
                    addPair(i, j, dx, energy, (energy + gauss) / r2);
                }
                if (!isEwald && r < c_cutoff)
                {
                    const double coulomb = isExcluded ? 0 : 1 / r;
                    addPair(i, j, dx, qq * (coulomb + k * r2 - c), qq * (coulomb / r2 - 2 * k));
                }
            }

            const double r2 = nearest.norm2();
            const double r  = std::sqrt(r2);
            if (isExcluded && isEwald)
            {
                addPair(i, j, nearest, -qq / r, -qq / (r * r2));
            }
            if (separation == c_numExclusions)
            {
                const double rinv6 = 1 / (r2 * r2 * r2);
                addPair(i,
                        j,
                        nearest,
                        parameters.pairC12 * rinv6 * rinv6 - parameters.pairC6 * rinv6 + c_fudgeQQ * qq / r,
                        (12 * parameters.pairC12 * rinv6 * rinv6 - 6 * parameters.pairC6 * rinv6
                         + c_fudgeQQ * qq / r)
                                / r2);
            }
        }
    }

    if (isEwald)
    {
        const double          volume     = box[XX][XX] * box[YY][YY] * box[ZZ][ZZ];
        std::array<DVec, DIM> reciprocal = { box[YY].cross(box[ZZ]) / volume,
                                             box[ZZ].cross(box[XX]) / volume,
                                             box[XX].cross(box[YY]) / volume };
        std::array<int, DIM>  maxIndex;
        for (int d = 0; d < DIM; d++)
        {
            maxIndex[d] = static_cast<int>(waveCutoff * box[d].norm());
        }
        std::vector<double> cosine(numAtoms);
        std::vector<double> sine(numAtoms);
        for (int nx = 0; nx <= maxIndex[XX]; nx++)
        {
            for (int ny = -maxIndex[YY]; ny <= maxIndex[YY]; ny++)
            {
                for (int nz = -maxIndex[ZZ]; nz <= maxIndex[ZZ]; nz++)
                {
                    // Use only one of each pair of opposite wave vectors
                    const bool isFirstOfPair = nx > 0 || ny > 0 || (ny == 0 && nz > 0);
                    const DVec wave          = reciprocal[XX] * static_cast<double>(nx)
                                      + reciprocal[YY] * static_cast<double>(ny)
                                      + reciprocal[ZZ] * static_cast<double>(nz);
                    const double wave2 = wave.norm2();
                    if (!isFirstOfPair || wave2 > waveCutoff * waveCutoff)
                    {
                        continue;
                    }
                    double sumCosine = 0;
                    double sumSine   = 0;
                    for (int i = 0; i < numAtoms; i++)
                    {
                        const double phase = 2 * M_PI * wave.dot(x[i]);
                        cosine[i]          = std::cos(phase);
                        sine[i]            = std::sin(phase);
                        sumCosine += parameters.charge[i % c_atomsPerChain] * cosine[i];
                        sumSine += parameters.charge[i % c_atomsPerChain] * sine[i];
                    }
                    const double factor = c_one4PiEps0 / (M_PI * volume)
                                          * std::exp(-M_PI * M_PI * wave2 / (beta * beta)) / wave2;
                    const double energy = factor * (sumCosine * sumCosine + sumSine * sumSine);
                    result.energy += energy;
                    // Half the derivative with respect to a strain, which changes the volume and the waves
                    addVirial(wave, wave, energy * (1 / wave2 + M_PI * M_PI / (beta * beta)));
                    for (int d = 0; d < DIM; d++)
                    {
                        result.virial[d][d] -= 0.5 * energy;
                    }
                    for (int i = 0; i < numAtoms; i++)
                    {
                        result.forces[i] += wave
                                            * (4 * M_PI * factor * parameters.charge[i % c_atomsPerChain]
                                               * (sine[i] * sumCosine - cosine[i] * sumSine));
                    }
                }
            }
        }
    }
    return result;
}

//! Evaluates \p configuration with the direct sum
Evaluation directSum(const Configuration&   configuration,
                     Electrostatics         electrostatics,
                     const ChainParameters& parameters)
{
    return directSum({ configuration.x.begin(), configuration.x.end() },
                     { configuration.box[XX].toDVec(),
                       configuration.box[YY].toDVec(),
                       configuration.box[ZZ].toDVec() },
                     electrostatics,
                     parameters);
}

//! Returns the topology of the chains, with c_stateB as end state when \p isPerturbed
std::string chainTopology(int numChains, bool isPerturbed)
{
    std::string topology = formatString("[ defaults ]\n1 1 no 1.0 %g\n[ atomtypes ]\n", c_fudgeQQ);
    for (int i = 0; i < c_atomsPerChain; i++)
    {
        topology += formatString("A%d 12.0 0.0 A %g %g\n", i, c_stateA.c6[i], c_stateA.c12[i]);
        topology += formatString("B%d 12.0 0.0 A %g %g\n", i, c_stateB.c6[i], c_stateB.c12[i]);
    }
    topology += formatString("[ moleculetype ]\nchain %d\n[ atoms ]\n", c_numExclusions);
    for (int i = 0; i < c_atomsPerChain; i++)
    {
        topology += formatString(
                "%d A%d 1 CHN C%d %d %g 12.0", i + 1, i, i + 1, i + 1, c_stateA.charge[i]);
        topology += isPerturbed ? formatString(" B%d %g 12.0\n", i, c_stateB.charge[i]) : "\n";
    }
    // Bonds of type 5 only generate exclusions
    topology += "[ bonds ]\n1 2 5\n2 3 5\n3 4 5\n4 5 5\n[ pairs ]\n";
    for (int i = 1; i <= c_atomsPerChain - c_numExclusions; i++)
    {
        topology += formatString("%d %d 1 %g %g", i, i + c_numExclusions, c_stateA.pairC6, c_stateA.pairC12);
        topology += isPerturbed ? formatString(" %g %g\n", c_stateB.pairC6, c_stateB.pairC12) : "\n";
    }
    if (isPerturbed)
    {
        // Bonded potentials with different equilibrium values and force constants in both states
        topology +=
                "#ifdef BONDED\n"
                "[ bonds ]\n1 2 6 0.12 10000 0.13 20000\n3 4 6 0.13 20000 0.12 15000\n"
                "[ angles ]\n1 2 3 1 100 300 110 400\n2 3 4 1 110 400 105 300\n"
                "[ dihedrals ]\n1 2 3 4 1 30 5 2 60 8 2\n2 3 4 5 2 170 100 160 200\n"
                "#endif\n";
    }
    topology += formatString("[ system ]\nchains\n[ molecules ]\nchain %d\n", numChains);
    return topology;
}

//! Prepares the runner for the system of chains, with additional mdp options
void ForceConsistencyTest::prepareChains(bool isTriclinic, bool isPerturbed, const std::string& mdp)
{
    Box box = { { { c_boxLength, 0, 0 }, { 0, c_boxLength, 0 }, { 0, 0, c_boxLength } } };
    if (isTriclinic)
    {
        box[YY][XX] = 0.5;
        box[ZZ][XX] = -0.4;
        box[ZZ][YY] = 0.45;
    }

    constexpr int numChains = c_chainsPerAxis * c_chainsPerAxis * c_chainsPerAxis;
    std::string   gro       = formatString("chains\n%d\n", numChains * c_atomsPerChain);
    for (int i = 0; i < numChains * c_atomsPerChain; i++)
    {
        const int                  chain = i / c_atomsPerChain;
        const int                  atom  = i % c_atomsPerChain;
        const std::array<int, DIM> cell  = { chain % c_chainsPerAxis,
                                             chain / c_chainsPerAxis % c_chainsPerAxis,
                                             chain / (c_chainsPerAxis * c_chainsPerAxis) };
        RVec x = { 0.1F * atom, 0.08F * (atom % 2), 0.03F * (atom - atom % 2) };
        for (int d = 0; d < DIM; d++)
        {
            x += box[d] * (static_cast<real>(cell[d]) / c_chainsPerAxis);
        }
        for (int d = 0; d < DIM; d++)
        {
            x[d] += 0.02 * random();
        }
        gro += formatString("%5d%-5s%5s%5d%8.3f%8.3f%8.3f\n",
                            chain + 1,
                            "CHN",
                            formatString("C%d", atom + 1).c_str(),
                            i + 1,
                            x[XX],
                            x[YY],
                            x[ZZ]);
    }
    gro += formatString("%g %g %g 0 0 %g 0 %g %g\n",
                        box[XX][XX],
                        box[YY][YY],
                        box[ZZ][ZZ],
                        box[YY][XX],
                        box[ZZ][XX],
                        box[ZZ][YY]);

    runner_.topFileName_ = fileManager_.getTemporaryFilePath("chains.top").string();
    runner_.groFileName_ = fileManager_.getTemporaryFilePath("chains.gro").string();
    TextWriter::writeFileFromString(runner_.topFileName_, chainTopology(numChains, isPerturbed));
    TextWriter::writeFileFromString(runner_.groFileName_, gro);
    runner_.useStringAsMdpFile(
            std::string(sc_commonMdp)
            + formatString("rlist = %g\nrcoulomb = %g\nrvdw = %g\n", c_cutoff + 0.02, c_cutoff, c_cutoff)
            + mdp);
}

//! Parameters: the settings and whether the box is triclinic
class DirectSumTest :
    public ForceConsistencyTest,
    public ::testing::WithParamInterface<std::tuple<DirectSumSettings, bool>>
{
};

TEST_P(DirectSumTest, Matches)
{
    const auto& [settings, isTriclinic] = GetParam();

    prepareChains(isTriclinic, false, settings.mdp);
    const auto [configuration, evaluation] = evaluateInput();
    const int numAtoms                     = gmx::ssize(configuration.x);

    // Configurations for which mdrun follows different paths through the periodic
    // boundary conditions, the grid search and the numbering of the atoms
    std::vector<Configuration> variants(4, configuration);
    const RVec                 translation(random(), random(), random());
    for (int i = 0; i < numAtoms; i++)
    {
        variants[1].x[i] += translation;
        for (int d = 0; d < DIM; d++)
        {
            variants[2].x[i] += configuration.box[d] * static_cast<real>(std::round(1.4 * random()));
        }
        variants[3].x[i] = configuration.x[(i + 7 * c_atomsPerChain) % numAtoms];
    }
    const std::vector<std::string> variantNames = {
        "Original", "Translated", "Wrapped", "Permuted"
    };

    // Rounding errors accumulate over the interactions of an atom
    const double tolerance = settings.approximationError + 100 * c_epsilon;

    const std::vector<Evaluation> evaluations = rerun(variants);
    ASSERT_EQ(evaluations.size(), variants.size());
    for (size_t v = 0; v < variants.size(); v++)
    {
        const Evaluation  reference = directSum(variants[v], settings.electrostatics, c_stateA);
        const double      rms       = rmsForce(reference.forces);
        std::vector<DVec> difference(numAtoms);
        double            maxDifference = 0;
        for (int i = 0; i < numAtoms; i++)
        {
            difference[i] = evaluations[v].forces[i] - reference.forces[i];
            maxDifference = std::max(maxDifference, difference[i].norm());
        }
        check(variantNames[v] + "ForceRms", rmsForce(difference) / rms, tolerance);
        check(variantNames[v] + "ForceMax", maxDifference / rms, 10 * tolerance);
        check(variantNames[v] + "Energy",
              std::fabs(evaluations[v].energy - reference.energy) / std::fabs(reference.energy),
              tolerance);

        // A rerun does not report the virial, so use that of the run, for the same configuration
        if (v == 0)
        {
            double maxVirial      = 0;
            double maxVirialError = 0;
            for (int a = 0; a < DIM; a++)
            {
                for (int b = 0; b < DIM; b++)
                {
                    maxVirial      = std::max(maxVirial, std::fabs(reference.virial[a][b]));
                    maxVirialError = std::max(
                            maxVirialError, std::fabs(evaluation.virial[a][b] - reference.virial[a][b]));
                }
            }
            check("Virial", maxVirialError / maxVirial, tolerance);
        }
    }
}

INSTANTIATE_TEST_SUITE_P(Chains,
                         DirectSumTest,
                         ::testing::Combine(::testing::ValuesIn(c_directSumSettings), ::testing::Bool()),
                         [](const auto& testInfo)
                         {
                             return std::string(std::get<0>(testInfo.param).name)
                                    + (std::get<1>(testInfo.param) ? "Triclinic" : "Cubic");
                         });

/*! \brief A system for the finite differences, with the coefficients of the expected errors
 *
 * The error of a central difference with step h has a truncation part that
 * grows as h^2 and a rounding part that grows as 1/h. Pairs that cross the cutoff,
 * where the force is not continuous, add a part that grows as h. The coefficients
 * give at least 1.8 times the largest error that was measured with 100 random seeds
 * and each of the steps, in mixed and double precision.
 */
struct FiniteDifferenceSystem
{
    //! Name for the test
    const char* name;
    //! Name in the simulation database
    const char* system;
    //! The interaction settings for mdrun
    const char* mdp;
    //! Truncation error of the force relative to the RMS force, in nm^-2
    double forceTruncation;
    //! Truncation error of the virial, in kJ/mol
    double virialTruncation;
    //! Error of the virial due to the cutoff, in kJ/mol
    double virialCutoff;
    //! Magnitude of the energy contributions that cause the rounding error, in kJ/mol
    double energyScale;
};

const std::array<FiniteDifferenceSystem, 3> c_finiteDifferenceSystems = { {
        { "WaterPme",
          "spc216",
          "define = -DFLEXIBLE\ncoulombtype = PME\nfourier-nx = 20\nfourier-ny = 20\n"
          "fourier-nz = 20\nvdw-modifier = Potential-shift\n",
          4e4,
          2e5,
          500,
          2e5 },
        { "WaterReactionField",
          "spc216",
          "define = -DFLEXIBLE\ncoulombtype = Reaction-field\nepsilon-rf = 0\n"
          "vdw-modifier = Potential-switch\nrvdw-switch = 0.7\n",
          4e4,
          2e5,
          500,
          2e5 },
        { "GlycinePme",
          "glycine_no_constraints_vacuo",
          "coulombtype = PME\nfourier-nx = 72\nfourier-ny = 52\nfourier-nz = 64\n"
          "vdw-modifier = Force-switch\nrvdw-switch = 0.7\n",
          2.5e3,
          2e3,
          0,
          3e4 },
} };

class FiniteDifferenceTest :
    public ForceConsistencyTest,
    public ::testing::WithParamInterface<FiniteDifferenceSystem>
{
};

TEST_P(FiniteDifferenceTest, Matches)
{
    const FiniteDifferenceSystem& system = GetParam();
    runner_.useTopGroAndNdxFromDatabase(system.system);
    runner_.useStringAsMdpFile(std::string(sc_commonMdp)
                               + "rlist = 0.92\nrcoulomb = 0.9\nrvdw = 0.9\n" + system.mdp);
    const auto [configuration, evaluation] = evaluateInput();
    const int    numAtoms                  = gmx::ssize(configuration.x);
    const double rms                       = rmsForce(evaluation.forces);

    // Displacements in nm, and strains
    const std::vector<double> steps = GMX_DOUBLE ? std::vector<double>{ 1e-3, 1e-4, 1e-5 }
                                                 : std::vector<double>{ 1e-3, 2e-4 };

    std::vector<Configuration> configurations;
    for (const double step : steps)
    {
        addDisplaced(configuration, step, &configurations);
        for (const auto& component : c_virialComponents)
        {
            for (const double strain : { step, -step })
            {
                Configuration strained = configuration;
                applyStrain(strained.x, component, strain);
                applyStrain(strained.box, component, strain);
                configurations.push_back(strained);
            }
        }
    }

    const std::vector<Evaluation> evaluations = rerun(configurations);
    ASSERT_EQ(evaluations.size(), configurations.size());
    size_t next = 0;
    for (const double step : steps)
    {
        const std::string suffix   = formatString("Step%g", step);
        const double      maxError = maxForceError(
                evaluation.forces,
                arrayRefFromArray(configurations.data() + next, configurations.size() - next),
                arrayRefFromArray(evaluations.data() + next, evaluations.size() - next));
        next += 2 * sc_numDirections;
        check("Force" + suffix,
              maxError,
              system.forceTruncation * step * step
                      + c_epsilon * system.energyScale / (step * std::sqrt(DIM * numAtoms) * rms));

        double maxVirialError = 0;
        for (const auto& [a, b] : c_virialComponents)
        {
            const double virial = (evaluations[next].energy - evaluations[next + 1].energy) / (4 * step);
            maxVirialError = std::max({ maxVirialError,
                                        std::fabs(evaluation.virial[a][b] - virial),
                                        std::fabs(evaluation.virial[b][a] - virial) });
            next += 2;
        }
        check("Virial" + suffix,
              maxVirialError,
              system.virialTruncation * step * step + system.virialCutoff * step
                      + c_epsilon * system.energyScale / (2 * step));
    }
}

INSTANTIATE_TEST_SUITE_P(Systems,
                         FiniteDifferenceTest,
                         ::testing::ValuesIn(c_finiteDifferenceSystems),
                         [](const auto& testInfo) { return std::string(testInfo.param.name); });

/*! \brief A perturbed system, with the coefficients of the expected errors
 *
 * The error of the difference has a truncation part that grows as the square of the
 * step and a rounding part that grows as the inverse of the step.
 */
struct LambdaSettings
{
    //! Name for the test
    const char* name;
    //! Directory in the simulation database, or empty for the system of chains
    const char* system;
    //! The settings for mdrun, where only the part that belongs to \p derivativeTerm changes with lambda
    const char* mdp;
    //! The energy term with the derivative
    const char* derivativeTerm;
    //! Whether all parameters change with lambda, so that the direct sum can evaluate both end states
    bool hasDirectSum;
    //! Index in c_directSumSettings of the settings for the electrostatics
    int electrostatics;
    //! Truncation error of dH/dlambda, in kJ/mol
    double truncation;
    //! Magnitude of the energy contributions that cause the rounding error, in kJ/mol
    double energyScale;
};

const std::array<LambdaSettings, 8> c_lambdaSettings = { {
        { "ChainsReactionField", "", "fep-lambdas = 0 1\n", "dVremain/dl", true, 0, 1, 6e4 },
        { "ChainsPme", "", "fep-lambdas = 0 1\n", "dVremain/dl", true, 2, 1, 6e4 },
        { "ChainsCoulomb", "", "coul-lambdas = 0 1\nvdw-lambdas = 0 0\n", "dVcoul/dl", false, 2, 0, 6e4 },
        { "DecouplingVdw",
          "freeenergy/coulandvdwtogether",
          "couple-moltype = ASN\ncouple-lambda0 = vdw\ncouple-lambda1 = none\n"
          "vdw-lambdas = 0 1\ncoul-lambdas = 0 0\n",
          "dVvdw/dl",
          false,
          2,
          500,
          1e4 },
        { "DecouplingVdwGapsys",
          "freeenergy/coulandvdwtogether",
          "couple-moltype = ASN\ncouple-lambda0 = vdw\ncouple-lambda1 = none\n"
          "vdw-lambdas = 0 1\ncoul-lambdas = 0 0\nsc-function = gapsys\n",
          "dVvdw/dl",
          false,
          2,
          300,
          1e4 },
        { "DecouplingCoulomb",
          "freeenergy/coulandvdwtogether",
          "couple-moltype = ASN\ncouple-lambda0 = vdw-q\ncouple-lambda1 = vdw\n"
          "vdw-lambdas = 0 0\ncoul-lambdas = 0 1\n",
          "dVcoul/dl",
          false,
          2,
          0,
          1e4 },
        { "ChainsBonded", "", "define = -DBONDED\nbonded-lambdas = 0 1\n", "dVbonded/dl", false, 2, 350, 6e4 },
        { "Restraint", "freeenergy/restraints", "restraint-lambdas = 0 1\n", "dVrestraint/dl", false, 2, 0, 1e4 },
} };

class LambdaDerivativeTest : public ForceConsistencyTest, public ::testing::WithParamInterface<LambdaSettings>
{
};

TEST_P(LambdaDerivativeTest, Matches)
{
    const LambdaSettings&    settings       = GetParam();
    const DirectSumSettings& electrostatics = c_directSumSettings[settings.electrostatics];
    // A rerun takes lambda from the trajectory. It only uses the separate lambda arrays when
    // delta-lambda is set, so set it to a value that does not change lambda.
    const std::string mdp = std::string(electrostatics.mdp)
                            + "free-energy = yes\ninit-lambda = 0\ndelta-lambda = 1e-20\n"
                              "sc-alpha = 0.5\nsc-power = 1\nsc-sigma = 0.3\nnstdhdl = 1\n"
                            + settings.mdp;
    const std::string system = settings.system;
    if (system.empty())
    {
        prepareChains(true, true, mdp);
    }
    else
    {
        runner_.topFileName_ = TestFileManager::getInputFilePath(system + "/topol.top").string();
        runner_.groFileName_ = TestFileManager::getInputFilePath(system + "/conf.gro").string();
        runner_.useStringAsMdpFile(
                std::string(sc_commonMdp)
                + "define = -DFLEXIBLE\nrlist = 0.92\nrcoulomb = 0.9\nrvdw = 0.9\n" + mdp);
    }
    // Unusual lambda settings and small charges give warnings
    runner_.setMaxWarn(5);
    const Configuration configuration = std::get<0>(evaluateInput());

    // Powers of two avoid rounding of lambda
    const std::vector<double> steps = GMX_DOUBLE ? std::vector<double>{ 0x1p-5, 0x1p-8, 0x1p-11 }
                                                 : std::vector<double>{ 0x1p-5, 0x1p-7 };
    // The energy is not defined outside the end states, so use one-sided differences there
    const std::vector<double>  lambdas = { 0, 0.375, 1 };
    std::vector<Configuration> configurations;
    const auto                 addLambda = [&](double lambda)
    {
        configurations.push_back(configuration);
        configurations.back().lambda = lambda;
    };
    for (const double lambda : lambdas)
    {
        addLambda(lambda);
        for (const double step : steps)
        {
            addLambda(lambda == 0 ? step : lambda - step);
            addLambda(lambda == 0 ? 2 * step : (lambda == 1 ? lambda - 2 * step : lambda + step));
        }
    }
    const size_t  firstDisplaced = configurations.size();
    const double  displacement   = GMX_DOUBLE ? 1e-5 : 2e-4;
    Configuration intermediate   = configuration;
    intermediate.lambda          = lambdas[1];
    addDisplaced(intermediate, displacement, &configurations);

    const std::vector<Evaluation> evaluations = rerun(configurations, settings.derivativeTerm);
    ASSERT_EQ(evaluations.size(), configurations.size());

    size_t next          = 0;
    double maxDerivative = 0;
    for (const double lambda : lambdas)
    {
        const Evaluation& center = evaluations[next++];
        if (settings.hasDirectSum && (lambda == 0 || lambda == 1))
        {
            const Evaluation reference = directSum(
                    configuration, electrostatics.electrostatics, lambda == 0 ? c_stateA : c_stateB);
            std::vector<DVec> difference(reference.forces);
            for (size_t i = 0; i < difference.size(); i++)
            {
                difference[i] -= center.forces[i];
            }
            const double tolerance = electrostatics.approximationError + 100 * c_epsilon;
            check(formatString("EndState%gEnergy", lambda),
                  std::fabs(center.energy - reference.energy) / std::fabs(reference.energy),
                  tolerance);
            check(formatString("EndState%gForceRms", lambda),
                  rmsForce(difference) / rmsForce(reference.forces),
                  tolerance);
        }
        maxDerivative = std::max(maxDerivative, std::fabs(center.dhdl));
        RecordProperty(formatString("DerivativeLambda%g", lambda), formatString("%g", center.dhdl));
        for (const double step : steps)
        {
            const double first  = evaluations[next++].energy;
            const double second = evaluations[next++].energy;
            double       derivative;
            if (lambda == 0 || lambda == 1)
            {
                derivative =
                        (4 * first - second - 3 * center.energy) / (2 * step) * (lambda == 0 ? 1 : -1);
            }
            else
            {
                derivative = (second - first) / (2 * step);
            }
            check(formatString("Lambda%gStep%.3g", lambda, step),
                  std::fabs(derivative - center.dhdl),
                  settings.truncation * step * step + c_epsilon * settings.energyScale / step);
        }
        // With Ewald electrostatics, soft-core and changing charges, the energy of a pair is not
        // continuous at the cutoff, because the kernel uses the distance for the cutoff check
        // and the longer soft-core distance for the energy. The jump is of order 1e-3 kJ/mol here.
        const bool isContinuous =
                !(settings.hasDirectSum && electrostatics.electrostatics == Electrostatics::Ewald);
        if (lambda == lambdas[1] && isContinuous)
        {
            check("Force",
                  maxForceError(
                          center.forces,
                          arrayRefFromArray(configurations.data() + firstDisplaced, 2 * sc_numDirections),
                          arrayRefFromArray(evaluations.data() + firstDisplaced, 2 * sc_numDirections)),
                  GMX_DOUBLE ? 2e-4 : 2e-2);
        }
    }
    // Derivatives of zero would mean that the system does not test anything
    EXPECT_GT(maxDerivative, 1);
}

INSTANTIATE_TEST_SUITE_P(Systems,
                         LambdaDerivativeTest,
                         ::testing::ValuesIn(c_lambdaSettings),
                         [](const auto& testInfo) { return std::string(testInfo.param.name); });

} // namespace
} // namespace test
} // namespace gmx
