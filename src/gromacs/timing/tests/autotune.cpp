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
 * Tests the shared autotuning selection with synthetic candidates and a fake clock.
 */
#include "gmxpre.h"

#include "gromacs/timing/autotune.h"

#include <algorithm>
#include <stdexcept>
#include <string>
#include <vector>

#include <gtest/gtest.h>

namespace gmx
{
namespace test
{
namespace
{

/*! \brief Candidates whose executions advance a fake clock by scripted durations
 *
 * The clock moves only when a candidate runs, so the tests do not depend on
 * the speed or the load of the machine.
 */
class AutotuneTest : public ::testing::Test
{
public:
    //! Adds a candidate that takes \p durations in turn, repeating the last one
    void add(const std::string& name, std::vector<double> durations)
    {
        const int index = static_cast<int>(numRuns_.size());
        numRuns_.push_back(0);
        candidates_.push_back(
                { name,
                  [this, index, durations = std::move(durations)]()
                  {
                      const int run = numRuns_[index]++;
                      clock_ += durations[std::min(run, static_cast<int>(durations.size()) - 1)];
                  } });
    }
    AutotuneResult tune(const bool runIsReproducible = false)
    {
        return autotune(candidates_, 0, runIsReproducible, settings_, [this]() { return clock_; });
    }

    std::vector<AutotuneCandidate> candidates_;
    std::vector<int>               numRuns_;
    AutotuneSettings               settings_ = { 1, 5, 0.05, 1000.0 };
    double                         clock_    = 0;
};

TEST_F(AutotuneTest, ReproducibleRunTimesNothing)
{
    add("default", { 2.0 });
    add("faster", { 1.0 });
    const AutotuneResult result = tune(true);
    EXPECT_EQ(result.selected, 0);
    EXPECT_EQ(result.outcome, AutotuneOutcome::ReproducibleRun);
    EXPECT_EQ(numRuns_, std::vector<int>({ 0, 0 }));
    EXPECT_TRUE(result.medianSeconds.empty());
    EXPECT_EQ(result.elapsedSeconds, 0);
}

TEST_F(AutotuneTest, SingleCandidateIsNotTimed)
{
    add("default", { 2.0 });
    const AutotuneResult result = tune();
    EXPECT_EQ(result.selected, 0);
    EXPECT_EQ(result.outcome, AutotuneOutcome::SingleCandidate);
    EXPECT_EQ(numRuns_[0], 0);
}

TEST_F(AutotuneTest, SelectsCandidateBeyondMargin)
{
    add("default", { 2.0 });
    add("faster", { 1.5 });
    add("slower", { 3.0 });
    const AutotuneResult result = tune();
    EXPECT_EQ(result.selected, 1);
    EXPECT_EQ(result.outcome, AutotuneOutcome::SelectedByTiming);
    EXPECT_EQ(result.medianSeconds, std::vector<double>({ 2.0, 1.5, 3.0 }));
    // One warm-up and five samples of each candidate
    EXPECT_EQ(numRuns_, std::vector<int>({ 6, 6, 6 }));
    EXPECT_DOUBLE_EQ(result.elapsedSeconds, 6 * (2.0 + 1.5 + 3.0));
    EXPECT_NE(result.report.find("using faster (selected by timing)"), std::string::npos);
}

TEST_F(AutotuneTest, KeepsFallbackWhenGainIsBelowMargin)
{
    add("default", { 2.0 });
    add("slightly faster", { 1.95 });
    const AutotuneResult result = tune();
    EXPECT_EQ(result.selected, 0);
    EXPECT_EQ(result.outcome, AutotuneOutcome::GainBelowMargin);
}

TEST_F(AutotuneTest, KeepsFallbackWhenItIsFastest)
{
    add("default", { 1.0 });
    add("slower", { 2.0 });
    const AutotuneResult result = tune();
    EXPECT_EQ(result.selected, 0);
    EXPECT_EQ(result.outcome, AutotuneOutcome::FallbackFastest);
}

TEST_F(AutotuneTest, WarmupAndOutliersDoNotDecide)
{
    // The default is slow only in its warm-up run and in one sample
    add("default", { 50.0, 1.0, 1.0, 40.0, 1.0, 1.0 });
    add("other", { 2.0 });
    const AutotuneResult result = tune();
    EXPECT_EQ(result.selected, 0);
    EXPECT_EQ(result.outcome, AutotuneOutcome::FallbackFastest);
    EXPECT_EQ(result.medianSeconds, std::vector<double>({ 1.0, 2.0 }));
}

TEST_F(AutotuneTest, MedianOfEvenSampleCount)
{
    settings_.numWarmupRuns = 0;
    settings_.numSamples    = 4;
    add("default", { 4.0, 1.0, 3.0, 2.0 });
    add("other", { 9.0 });
    EXPECT_EQ(tune().medianSeconds, std::vector<double>({ 2.5, 9.0 }));
}

TEST_F(AutotuneTest, BudgetStopsCalibrationAndKeepsFallback)
{
    settings_.timeBudgetSeconds = 10.0;
    add("default", { 2.0 });
    add("faster", { 1.0 });
    const AutotuneResult result = tune();
    EXPECT_EQ(result.selected, 0);
    EXPECT_EQ(result.outcome, AutotuneOutcome::BudgetExceeded);
    EXPECT_TRUE(result.medianSeconds.empty());
    // Stops at the first execution that ends beyond the budget
    EXPECT_EQ(numRuns_, std::vector<int>({ 4, 3 }));
    EXPECT_DOUBLE_EQ(result.elapsedSeconds, 11.0);
}

TEST_F(AutotuneTest, FailingCandidateKeepsFallback)
{
    add("default", { 2.0 });
    candidates_.push_back({ "failing", []() { throw std::runtime_error("unsupported"); } });
    const AutotuneResult result = tune();
    EXPECT_EQ(result.selected, 0);
    EXPECT_EQ(result.outcome, AutotuneOutcome::CandidateFailed);
    EXPECT_NE(result.report.find("using default (kept the default, a candidate failed)"), std::string::npos);
}

} // namespace
} // namespace test
} // namespace gmx
