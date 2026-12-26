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

#include <algorithm>
#include <chrono>
#include <exception>
#include <iterator>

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
        case AutotuneOutcome::BudgetExceeded:
            return "kept the default, the calibration time budget ran out";
        case AutotuneOutcome::CandidateFailed: return "kept the default, a candidate failed";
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
    GMX_RELEASE_ASSERT(settings.numSamples > 0 && settings.numWarmupRuns >= 0,
                       "Need at least one sample and no negative warm-up count");

    const std::function<double()> now   = secondsNow ? secondsNow : monotonicSeconds;
    const double                  start = now();

    AutotuneResult result = { fallback, AutotuneOutcome::SelectedByTiming, {}, 0.0, "" };

    if (runIsReproducible)
    {
        result.outcome = AutotuneOutcome::ReproducibleRun;
    }
    else if (numCandidates == 1)
    {
        result.outcome = AutotuneOutcome::SingleCandidate;
    }
    else
    {
        std::vector<std::vector<double>> samples(numCandidates);
        try
        {
            const int numRounds = settings.numWarmupRuns + settings.numSamples;
            for (int round = 0; round < numRounds && result.outcome == AutotuneOutcome::SelectedByTiming;
                 round++)
            {
                for (int c = 0; c < numCandidates; c++)
                {
                    const double before = now();
                    candidates[c].run();
                    const double after = now();
                    if (round >= settings.numWarmupRuns)
                    {
                        samples[c].push_back(after - before);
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

        // The budget can run out after the last sample; the timings are complete then
        if (std::all_of(samples.begin(),
                        samples.end(),
                        [&](const auto& s) { return gmx::ssize(s) == settings.numSamples; }))
        {
            for (const auto& s : samples)
            {
                result.medianSeconds.push_back(median(s));
            }
        }
        if (result.outcome == AutotuneOutcome::SelectedByTiming)
        {
            const auto& medians = result.medianSeconds;
            const int   fastest = static_cast<int>(std::distance(
                    medians.begin(), std::min_element(medians.begin(), medians.end())));
            if (medians[fastest] >= medians[fallback])
            {
                result.outcome = AutotuneOutcome::FallbackFastest;
            }
            else if (medians[fallback] - medians[fastest] < settings.minRelativeGain * medians[fallback])
            {
                result.outcome = AutotuneOutcome::GainBelowMargin;
            }
            else
            {
                result.selected = fastest;
            }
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
    result.report = formatString("candidates: %s; using %s (%s); calibration took %.3g s",
                                 timings.c_str(),
                                 candidates[result.selected].name.c_str(),
                                 reason(result.outcome),
                                 result.elapsedSeconds);
    return result;
}

} // namespace gmx
