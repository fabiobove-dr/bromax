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
#include <limits>
#include <random>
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
    //! Adds a candidate whose next duration is given by \p duration, a function of the clock
    void addFunction(const std::string& name, std::function<double()> duration)
    {
        const int index = static_cast<int>(numRuns_.size());
        numRuns_.push_back(0);
        candidates_.push_back({ name,
                                [this, index, duration = std::move(duration)]()
                                {
                                    numRuns_[index]++;
                                    clock_ += duration();
                                } });
    }
    AutotuneResult tune(const bool runIsReproducible = false)
    {
        return autotune(candidates_, 0, runIsReproducible, settings_, [this]() { return clock_; });
    }

    std::vector<AutotuneCandidate> candidates_;
    std::vector<int>               numRuns_;
    AutotuneSettings               settings_ = { 1, 8, 0.05, 1000.0 };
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
    EXPECT_DOUBLE_EQ(result.medianGain, 0.25);
    EXPECT_DOUBLE_EQ(result.gainLowerLimit, 0.25);
    // One warm-up and eight samples of two runs of each candidate
    EXPECT_EQ(numRuns_, std::vector<int>({ 17, 17, 17 }));
    EXPECT_DOUBLE_EQ(result.elapsedSeconds, 17 * (2.0 + 1.5 + 3.0));
    EXPECT_NE(result.report.find("faster saves 25.0% (at least 25.0% with 95% confidence)"),
              std::string::npos);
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
    add("default", { 50.0, 1.0, 1.0, 40.0, 1.0 });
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
    add("default", { 4.0, 4.0, 1.0, 1.0, 3.0, 3.0, 2.0, 2.0 });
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
    // Stops at the first execution that ends beyond the budget: D F | D F F D | F D
    EXPECT_EQ(numRuns_, std::vector<int>({ 4, 4 }));
    EXPECT_DOUBLE_EQ(result.elapsedSeconds, 12.0);
}

TEST_F(AutotuneTest, BudgetThatRunsOutAtTheEndStillReportsTimings)
{
    settings_.timeBudgetSeconds = 17 * 3.0 - 0.5;
    add("default", { 2.0 });
    add("faster", { 1.0 });
    const AutotuneResult result = tune();
    EXPECT_EQ(result.selected, 0);
    EXPECT_EQ(result.outcome, AutotuneOutcome::BudgetExceeded);
    EXPECT_EQ(result.medianSeconds, std::vector<double>({ 2.0, 1.0 }));
}

TEST_F(AutotuneTest, SpeedChangesDuringTheCalibrationDoNotDecide)
{
    // The machine gets 1% faster, then slower, with each execution
    for (const double change : { -0.01, 0.01 })
    {
        candidates_.clear();
        numRuns_.clear();
        int        execution = 0;
        const auto duration  = [&]() { return 1.0 + change * execution++; };
        for (const char* name : { "default", "equal", "equal too" })
        {
            addFunction(name, duration);
        }
        const AutotuneResult result = tune();
        EXPECT_EQ(result.selected, 0);
        EXPECT_NEAR(result.medianGain, 0, 1e-12);
    }
}

TEST_F(AutotuneTest, PlaceInTheOrderDoesNotDecide)
{
    // Every second execution takes 20% less, whichever candidate it is
    int        execution = 0;
    const auto duration  = [&]() { return execution++ % 2 == 0 ? 1.0 : 0.8; };
    addFunction("default", duration);
    addFunction("equal", duration);
    const AutotuneResult result = tune();
    EXPECT_EQ(result.selected, 0);
    EXPECT_NEAR(result.medianGain, 0, 1e-12);
}

TEST_F(AutotuneTest, NoiseDoesNotSelectAndClearGainsAreFound)
{
    // Uniform noise of up to 30%, from a generator with the same output everywhere
    std::mt19937 generator(1234);
    const auto   noise           = [&]() { return 1.0 + 0.3 * generator() / 4294967296.0; };
    const auto   countSelections = [&](const std::vector<double>& times)
    {
        int numSelections = 0;
        for (int trial = 0; trial < 1000; trial++)
        {
            candidates_.clear();
            numRuns_.clear();
            for (const double time : times)
            {
                addFunction("candidate", [&noise, time]() { return time * noise(); });
            }
            numSelections += (tune().selected != 0) ? 1 : 0;
        }
        return numSelections;
    };
    EXPECT_LE(countSelections({ 1.0, 1.0 }), 5);
    EXPECT_LE(countSelections({ 1.0, 1.0, 1.0, 1.0 }), 5);
    // The gain is just the margin: wrong in at most 5% of the trials, plus three standard errors
    EXPECT_LE(countSelections({ 1.0, 0.95 }), 70);
    EXPECT_GE(countSelections({ 1.0, 0.7 }), 990);
}

TEST_F(AutotuneTest, UncertainGainKeepsFallback)
{
    // Six of eight samples show a gain of 50%, which chance gives too often
    add("default", { 2.0 });
    add("varying", { 1.0, 3.0, 3.0, 3.0, 3.0, 1.0 });
    const AutotuneResult result = tune();
    EXPECT_EQ(result.selected, 0);
    EXPECT_EQ(result.outcome, AutotuneOutcome::GainUncertain);
    EXPECT_DOUBLE_EQ(result.medianGain, 0.5);
    EXPECT_DOUBLE_EQ(result.gainLowerLimit, -0.5);
}

TEST_F(AutotuneTest, TooFewSamplesKeepFallback)
{
    settings_.numSamples = 4;
    add("default", { 2.0 });
    add("faster", { 1.0 });
    EXPECT_EQ(tune().outcome, AutotuneOutcome::GainUncertain);
    settings_.numSamples = 5;
    EXPECT_EQ(tune().outcome, AutotuneOutcome::SelectedByTiming);
}

TEST_F(AutotuneTest, InvalidClockKeepsFallback)
{
    const double nan      = std::numeric_limits<double>::quiet_NaN();
    const double infinity = std::numeric_limits<double>::infinity();
    for (const double duration : { -1.0, 0.0, nan, infinity })
    {
        for (const bool fallbackIsAffected : { false, true })
        {
            candidates_.clear();
            numRuns_.clear();
            clock_ = 0;
            add("default", { fallbackIsAffected ? duration : 2.0 });
            add("other", { fallbackIsAffected ? 2.0 : duration });
            const AutotuneResult result = tune();
            EXPECT_EQ(result.selected, 0) << duration;
            EXPECT_EQ(result.outcome, AutotuneOutcome::InvalidTiming) << duration;
        }
    }
}

TEST_F(AutotuneTest, InvalidSettingsKeepFallback)
{
    const double nan = std::numeric_limits<double>::quiet_NaN();
    add("default", { 2.0 });
    add("faster", { 1.0 });
    for (const AutotuneSettings& settings : { AutotuneSettings{ -1, 8, 0.05, 1.0 },
                                              AutotuneSettings{ 1, 0, 0.05, 1.0 },
                                              AutotuneSettings{ 1, 8, -0.05, 1.0 },
                                              AutotuneSettings{ 1, 8, nan, 1.0 },
                                              AutotuneSettings{ 1, 8, 0.05, 0.0 },
                                              AutotuneSettings{ 1, 8, 0.05, nan } })
    {
        settings_                   = settings;
        const AutotuneResult result = tune();
        EXPECT_EQ(result.selected, 0);
        EXPECT_EQ(result.outcome, AutotuneOutcome::InvalidSettings);
        EXPECT_EQ(numRuns_, std::vector<int>({ 0, 0 }));
    }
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
