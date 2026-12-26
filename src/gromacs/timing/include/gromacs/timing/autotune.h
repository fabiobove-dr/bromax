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
    //! Timed executions of each candidate
    int numSamples = 5;
    //! Fraction of the fallback's median time a candidate has to save to replace it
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
    //! The fallback had the lowest median time
    FallbackFastest,
    //! The fastest candidate did not beat the fallback by the required margin
    GainBelowMargin,
    //! The time budget ran out before sampling completed
    BudgetExceeded,
    //! A candidate threw an exception
    CandidateFailed
};

//! Result of one calibration
struct AutotuneResult
{
    //! Index of the candidate to use
    int selected;
    //! Reason for the selection
    AutotuneOutcome outcome;
    //! Median time per candidate, empty when sampling did not complete
    std::vector<double> medianSeconds;
    //! Time spent in the calibration, by the clock passed to autotune()
    double elapsedSeconds;
    //! One line for the log: candidates, medians, selection and reason
    std::string report;
};

/*! \brief Selects among equivalent candidates by timing them
 *
 * Returns \p fallback unless a candidate's median time is lower than the
 * fallback's by at least AutotuneSettings::minRelativeGain. The fallback is
 * also returned, without or with partial timing, when \p runIsReproducible
 * is set, when there is one candidate, when the time budget runs out and
 * when a candidate throws. The selection therefore never makes a run fail.
 *
 * Candidates are sampled in turn, so that drift during the calibration
 * affects all of them. The budget is checked after every execution, so
 * the calibration overruns it by at most one execution.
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
