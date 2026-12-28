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
/*! \libinternal \file
 * \brief
 * Declares the shared selection routine for timing-based autotuning.
 *
 * An algorithm that owns several equivalent execution variants hands them
 * to gmx::autotune(), which times them within a budget and returns either
 * the measured winner or the algorithm's existing heuristic choice.
 * The algorithm keeps ownership of legality: it passes only candidates
 * that compute the requested model, and it runs them on state that the
 * production run does not use.
 *
 * \inlibraryapi
 */
#ifndef GMX_TIMING_AUTOTUNE_H
#define GMX_TIMING_AUTOTUNE_H

#include <functional>
#include <string>
#include <vector>

#include "gromacs/utility/arrayref.h"

namespace gmx
{

//! One execution variant that autotune() can time
struct AutotuneCandidate
{
    //! Name used in the report
    std::string name;
    /*! \brief Executes the variant once
     *
     * Must not change state that the production run uses.
     */
    std::function<void()> run;
};

//! Limits of one calibration
struct AutotuneSettings
{
    //! Untimed executions of each candidate before sampling
    int numWarmupRuns = 1;
    //! Samples of each candidate; each takes two executions. Fewer than 5 can not give a selection
    int numSamples = 8;
    //! Fraction of the fallback's time a candidate has to save to replace it
    double minRelativeGain = 0.05;
    //! Calibration stops and the fallback is kept when it has taken longer than this
    double timeBudgetSeconds = 1.0;
};

//! Why autotune() returned its selection
enum class AutotuneOutcome
{
    //! A candidate beat the fallback by the required margin
    SelectedByTiming,
    //! The run asked for reproducibility; nothing was timed
    ReproducibleRun,
    //! There was nothing to choose between; nothing was timed
    SingleCandidate,
    //! No candidate had a median gain over the fallback
    FallbackFastest,
    //! The median gain of the best candidate was below the required margin
    GainBelowMargin,
    //! The median gain reached the margin, but the samples vary too much to rely on it
    GainUncertain,
    //! The time budget ran out before sampling completed
    BudgetExceeded,
    //! A candidate threw an exception
    CandidateFailed,
    //! The clock gave a duration that is negative, not finite or zero for a whole sample
    InvalidTiming,
    //! The settings can not be used; nothing was timed
    InvalidSettings
};

//! Result of one calibration
struct AutotuneResult
{
    //! Index of the candidate to use
    int selected;
    //! Reason for the selection
    AutotuneOutcome outcome;
    //! Median time of one execution per candidate, empty when sampling did not complete
    std::vector<double> medianSeconds;
    //! Median over the samples of the fraction of time that the best other candidate saves
    double medianGain;
    //! Lower limit of that median with 95% confidence, minus infinity with too few samples
    double gainLowerLimit;
    //! Time spent in the calibration, by the clock passed to autotune()
    double elapsedSeconds;
    //! One line for the log: candidates, medians, gain with its limit, selection and reason
    std::string report;
};

/*! \brief Selects among equivalent candidates by timing them
 *
 * Each sample executes all candidates once in one order and once in the reverse
 * order, and compares the summed times of a candidate and the fallback. A linear
 * drift of the machine speed then has no effect, and neither has an effect
 * that alternates between executions. The first candidate changes with each sample.
 *
 * Returns \p fallback unless the candidate with the largest median gain saves at
 * least AutotuneSettings::minRelativeGain with 95% confidence. The limit is that
 * of the sign test, which assumes independent samples but no distribution. With
 * several candidates it is stricter, for the number of comparisons. A disturbance that
 * lasts for most of the samples and hits one candidate only can not be detected.
 *
 * The fallback is also returned, without or with partial timing, when
 * \p runIsReproducible is set, when there is one candidate, when the time budget
 * runs out, when a candidate throws, and when the settings or the clock are not
 * usable. The selection therefore never makes a run fail.
 *
 * The budget is checked after every execution, so the calibration overruns it
 * by at most one execution. Work that a candidate does in its first execution
 * counts for the budget and for AutotuneResult::elapsedSeconds.
 *
 * \param[in] candidates         The variants; all must be legal for the run
 * \param[in] fallback           Index of the choice of the existing heuristic
 * \param[in] runIsReproducible  Whether the run requested reproducibility (mdrun -reprod)
 * \param[in] settings           Limits of the calibration
 * \param[in] secondsNow         Clock; defaults to a monotonic wall clock
 */
AutotuneResult autotune(ArrayRef<const AutotuneCandidate> candidates,
                        int                               fallback,
                        bool                              runIsReproducible,
                        const AutotuneSettings&           settings,
                        const std::function<double()>&    secondsNow = {});

} // namespace gmx

#endif
