/*
 * This file is part of the GROMACS molecular simulation package.
 *
 * Copyright 1991- The GROMACS Authors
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
// Modified for Bromax since 2026-12-27, see the Git history for the date of each change.
#ifndef GMX_FFT_CALCGRID_H
#define GMX_FFT_CALCGRID_H

#include <cstdio>

#include <vector>

#include "gromacs/utility/real.h"
#include "gromacs/utility/vectypes.h"

real calcFftGrid(FILE* fp, const matrix box, real gridSpacing, int minGridPointsPerDim, int* nx, int* ny, int* nz);
/* Sets the number of grid points for each zero n* to the first reasonable
 * number which gives a spacing equal to or smaller than gridSpacing
 * and is >= minGridPointsPerDim.
 * To absorb rounding, the spacing may exceed gridSpacing by a relative amount
 * of 0.001 divided by the number of points.
 * Returns the maximum grid spacing.
 */

bool fftGridFollowsSpacing(const matrix box, real gridSpacing, int minGridPointsPerDim, const gmx::IVec& grid);
/* Returns whether grid is what calcFftGrid chooses in all dimensions.
 *
 * When false, the user has set the size of at least one dimension, or the grid
 * was chosen for a different box. A run input file does not record which sizes
 * the user has set, so a size set to the automatic choice is not recognized.
 */

std::vector<gmx::IVec> nextFinerFftGrids(const gmx::IVec& grid);
/* Returns the grids that are one step finer than grid.
 *
 * There is one candidate for each distinct number of points in grid. In it, all
 * dimensions with that number get the next larger size that calcFftGrid can
 * choose, and the other dimensions stay as they are. A cubic grid thus gives
 * one candidate. No candidate is coarser than grid in any dimension.
 */

#endif
