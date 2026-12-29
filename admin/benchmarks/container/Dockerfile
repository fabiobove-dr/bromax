# syntax=docker/dockerfile:1
#
# This file is part of the GROMACS molecular simulation package.
#
# Copyright 2026- The GROMACS Authors
# and the project initiators Erik Lindahl, Berk Hess and David van der Spoel.
# Consult the AUTHORS/COPYING files and https://www.gromacs.org for details.
#
# GROMACS is free software; you can redistribute it and/or
# modify it under the terms of the GNU Lesser General Public License
# as published by the Free Software Foundation; either version 2.1
# of the License, or (at your option) any later version.
#
# GROMACS is distributed in the hope that it will be useful,
# but WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
# Lesser General Public License for more details.
#
# You should have received a copy of the GNU Lesser General Public
# License along with GROMACS; if not, see
# https://www.gnu.org/licenses, or write to the Free Software Foundation,
# Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA.
#
# If you want to redistribute modifications to GROMACS, please
# consider that scientific software is very special. Version
# control is crucial - bugs must be traceable. We will be happy to
# consider code for inclusion in the official distribution, but
# derived work must not be called official GROMACS. Details are found
# in the README & COPYING files - if they are missing, get the
# official version at https://www.gromacs.org.
#
# To help us fund GROMACS development, we humbly ask that you cite
# the research papers on the package. Check out https://www.gromacs.org.

# CPU-only Bromax benchmark toolchain. Build once, retain the image ID/digest,
# and use only that immutable image for measurements; tags are not benchmarks.
FROM ubuntu:24.04

ARG DEBIAN_FRONTEND=noninteractive
RUN apt-get update \
    && apt-get install --yes --no-install-recommends \
       ca-certificates cmake gcc-13 g++-13 git libfftw3-dev \
       ninja-build python3 util-linux \
    && rm -rf /var/lib/apt/lists/*

ENV CC=gcc-13 CXX=g++-13 LC_ALL=C.UTF-8 TZ=Etc/UTC
COPY admin/benchmarks/container/entrypoint.sh /usr/local/bin/bromax-benchmark
RUN chmod 0555 /usr/local/bin/bromax-benchmark
WORKDIR /work
ENTRYPOINT ["/usr/local/bin/bromax-benchmark"]
