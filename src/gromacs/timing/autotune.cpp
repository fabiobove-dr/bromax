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
 * Implements the shared selection routine for timing-based autotuning.
 */
#include "gmxpre.h"

#include "gromacs/timing/autotune.h"

#include <cmath>

#include <algorithm>
#include <chrono>
#include <exception>
#include <limits>

#include "gromacs/utility/gmxassert.h"
#include "gromacs/utility/stringutil.h"

namespace gmx
{

namespace
{

double monotonicSeconds()
{
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

double median(std::vector<double> values)
{
    const auto middle = values.begin() + values.size() / 2;
    std::nth_element(values.begin(), middle, values.end());
    if (values.size() % 2 == 1)
    {
        return *middle;
    }
    return 0.5 * (*middle + *std::max_element(values.begin(), middle));
}

/*! \brief Returns a lower limit for the median of the distribution of \p values
 *
 * The probability that the limit is above the median is at most \p errorProbability.
 * Fewer than k of n values are below the median with the probability that
 * fewer than k of n coin tosses are heads, so the k-th smallest value is a limit.
 */
double medianLowerLimit(std::vector<double> values, const double errorProbability)
{
    const int n           = gmx::ssize(values);
    double    probability = std::pow(0.5, n); // of exactly k heads
    double    cumulative  = probability;
    int       k           = 0;
    while (k < n && cumulative <= errorProbability)
    {
        probability *= static_cast<double>(n - k) / (k + 1);
        cumulative += probability;
        k++;
    }
    if (k == 0)
    {
        return -std::numeric_limits<double>::infinity();
    }
    std::nth_element(values.begin(), values.begin() + k - 1, values.end());
    return values[k - 1];
}

bool settingsAreValid(const AutotuneSettings& settings)
{
    return settings.numSamples > 0 && settings.numWarmupRuns >= 0
           && std::isfinite(settings.minRelativeGain) && settings.minRelativeGain >= 0
           && std::isfinite(settings.timeBudgetSeconds) && settings.timeBudgetSeconds > 0;
}

const char* reason(const AutotuneOutcome outcome)
{
    switch (outcome)
    {
        case AutotuneOutcome::SelectedByTiming: return "selected by timing";
        case AutotuneOutcome::ReproducibleRun:
            return "kept the default, timing-based selection is off in reproducible runs";
        case AutotuneOutcome::SingleCandidate: return "kept the default, the only candidate";
        case AutotuneOutcome::FallbackFastest: return "kept the default, which was fastest";
        case AutotuneOutcome::GainBelowMargin:
            return "kept the default, the gain was below the required margin";
        case AutotuneOutcome::GainUncertain:
            return "kept the default, the gain was not certain enough";
        case AutotuneOutcome::BudgetExceeded:
            return "kept the default, the calibration time budget ran out";
        case AutotuneOutcome::CandidateFailed: return "kept the default, a candidate failed";
        case AutotuneOutcome::InvalidTiming:
            return "kept the default, the clock gave invalid times";
        case AutotuneOutcome::InvalidSettings:
            return "kept the default, the calibration settings are invalid";
    }
    return "";
}

} // namespace

AutotuneResult autotune(ArrayRef<const AutotuneCandidate> candidates,
                        const int                         fallback,
                        const bool                        runIsReproducible,
                        const AutotuneSettings&           settings,
                        const std::function<double()>&    secondsNow)
{
    const int numCandidates = gmx::ssize(candidates);
    GMX_RELEASE_ASSERT(fallback >= 0 && fallback < numCandidates,
                       "The fallback must be one of the candidates");

    const std::function<double()> now   = secondsNow ? secondsNow : monotonicSeconds;
    const double                  start = now();

    AutotuneResult result = { fallback, AutotuneOutcome::SelectedByTiming, {}, 0.0, 0.0, 0.0, "" };

    std::string gain;

    if (runIsReproducible)
    {
        result.outcome = AutotuneOutcome::ReproducibleRun;
    }
    else if (numCandidates == 1)
    {
        result.outcome = AutotuneOutcome::SingleCandidate;
    }
    else if (!settingsAreValid(settings))
    {
        result.outcome = AutotuneOutcome::InvalidSettings;
    }
    else
    {
        // Time of the two executions in each sample of each candidate
        std::vector<std::vector<double>> samples(numCandidates,
                                                 std::vector<double>(settings.numSamples, 0.0));
        // One warm-up run or half a sample of every candidate is a round
        const int numRounds          = settings.numWarmupRuns + 2 * settings.numSamples;
        int       numCompletedRounds = 0;
        try
        {
            while (numCompletedRounds < numRounds && result.outcome == AutotuneOutcome::SelectedByTiming)
            {
                const int  timedRound = numCompletedRounds - settings.numWarmupRuns;
                const int  sample     = std::max(timedRound, 0) / 2;
                const bool reverse    = timedRound > 0 && timedRound % 2 == 1;
                for (int i = 0; i < numCandidates; i++)
                {
                    const int c = (sample + (reverse ? numCandidates - 1 - i : i)) % numCandidates;
                    const double before = now();
                    candidates[c].run();
                    const double after = now();
                    if (!std::isfinite(after - before) || after < before)
                    {
                        result.outcome = AutotuneOutcome::InvalidTiming;
                        break;
                    }
                    if (timedRound >= 0)
                    {
                        samples[c][sample] += after - before;
                    }
                    // The budget can run out after the last execution; the timings are complete then
                    if (i == numCandidates - 1)
                    {
                        numCompletedRounds++;
                    }
                    if (after - start > settings.timeBudgetSeconds)
                    {
                        result.outcome = AutotuneOutcome::BudgetExceeded;
                        break;
                    }
                }
            }
        }
        catch (const std::exception&)
        {
            result.outcome = AutotuneOutcome::CandidateFailed;
        }

        if (numCompletedRounds == numRounds)
        {
            for (const auto& s : samples)
            {
                result.medianSeconds.push_back(0.5 * median(s));
            }
            if (std::any_of(samples.begin(),
                            samples.end(),
                            [](const auto& s) { return *std::min_element(s.begin(), s.end()) <= 0; }))
            {
                result.outcome = AutotuneOutcome::InvalidTiming;
            }
        }
        if (result.outcome == AutotuneOutcome::SelectedByTiming)
        {
            int                 best = -1;
            std::vector<double> bestGains;
            for (int c = 0; c < numCandidates; c++)
            {
                if (c == fallback)
                {
                    continue;
                }
                std::vector<double> gains;
                gains.reserve(settings.numSamples);
                for (int sample = 0; sample < settings.numSamples; sample++)
                {
                    gains.push_back(1.0 - samples[c][sample] / samples[fallback][sample]);
                }
                const double medianGain = median(gains);
                if (best < 0 || medianGain > result.medianGain)
                {
                    best              = c;
                    result.medianGain = medianGain;
                    bestGains         = gains;
                }
            }
            result.gainLowerLimit = medianLowerLimit(bestGains, 0.05 / (numCandidates - 1));

            if (result.medianGain <= 0)
            {
                result.outcome = AutotuneOutcome::FallbackFastest;
            }
            else if (result.medianGain < settings.minRelativeGain)
            {
                result.outcome = AutotuneOutcome::GainBelowMargin;
            }
            else if (result.gainLowerLimit < settings.minRelativeGain)
            {
                result.outcome = AutotuneOutcome::GainUncertain;
            }
            else
            {
                result.selected = best;
            }
            gain = formatString("; %s saves %.1f%% (at least %.1f%% with 95%% confidence)",
                                candidates[best].name.c_str(),
                                100 * result.medianGain,
                                100 * result.gainLowerLimit);
        }
    }

    result.elapsedSeconds = now() - start;

    std::string timings;
    for (int c = 0; c < numCandidates; c++)
    {
        timings += candidates[c].name;
        if (!result.medianSeconds.empty())
        {
            timings += formatString(" %.3g s", result.medianSeconds[c]);
        }
        timings += c + 1 < numCandidates ? ", " : "";
    }
    result.report = formatString("candidates: %s%s; using %s (%s); calibration took %.3g s",
                                 timings.c_str(),
                                 gain.c_str(),
                                 candidates[result.selected].name.c_str(),
                                 reason(result.outcome),
                                 result.elapsedSeconds);
    return result;
}

} // namespace gmx
