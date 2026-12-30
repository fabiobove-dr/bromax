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

"""Checks the commits that a build reports, from Git and from a source archive."""

import io
from pathlib import Path
import re
import shutil
import subprocess
import tarfile
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
# The version part of the root CMakeLists.txt, without compilers
PROJECT = """
cmake_minimum_required(VERSION 3.28)
project(Gromacs VERSION 1.0 LANGUAGES NONE)
list(APPEND CMAKE_MODULE_PATH ${PROJECT_SOURCE_DIR}/cmake)
include(gmxBuildTreeInfo)
include(gmxVersionInfo)
"""
PROVENANCE = "docs/dev-manual/bromax-upstream.md"
FILES = ["admin/.isreposource", ".gitattributes", PROVENANCE]


def run(*command, cwd):
    return subprocess.run(
        command, cwd=cwd, check=True, capture_output=True, text=True
    ).stdout.strip()


class VersionInfoTests(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.repo = Path(folder.name) / "repo"
        self.archive = Path(folder.name) / "archive"
        shutil.copytree(ROOT / "cmake", self.repo / "cmake")
        for name in FILES:
            target = self.repo / name
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy(ROOT / name, target)
        (self.repo / "CMakeLists.txt").write_text(PROJECT)
        git = ["git", "-c", "user.name=t", "-c", "user.email=t@example.org"]
        run("git", "init", "-q", cwd=self.repo)
        run("git", "add", "-A", cwd=self.repo)
        run(*git, "commit", "-qm", "test", cwd=self.repo)
        self.commit = run("git", "rev-parse", "HEAD", cwd=self.repo)
        self.baseline = re.search(r"[0-9a-f]{40}", (ROOT / PROVENANCE).read_text())[0]

    def extract(self):
        data = subprocess.run(
            ["git", "archive", "HEAD"], cwd=self.repo, check=True, capture_output=True
        ).stdout
        with tarfile.open(fileobj=io.BytesIO(data)) as archive:
            archive.extractall(self.archive, filter="data")

    def version(self, source, target):
        build = source.parent / "build"
        run("cmake", "-S", source, "-B", build, cwd=source.parent)
        run("cmake", "--build", build, "--target", target, cwd=source.parent)
        text = (build / "VersionInfo.cmake").read_text()
        return dict(re.findall(r'set\((\w+) +"(.*)"\)', text))

    def test_git_checkout(self):
        info = self.version(self.repo, "git-version-info")
        self.assertEqual(info["GMX_VERSION_FULL_HASH"], self.commit)
        self.assertEqual(info["GMX_VERSION_CENTRAL_BASE_HASH"], self.baseline)
        self.assertRegex(
            info["GMX_VERSION_STRING_FULL"],
            rf"^1\.0-bromax-dev-\d{{8}}-{self.commit[:7]}\w*$",
        )

    def test_changed_checkout(self):
        (self.repo / PROVENANCE).write_text("no commit here")
        info = self.version(self.repo, "git-version-info")
        self.assertEqual(info["GMX_VERSION_FULL_HASH"], self.commit + " (dirty)")
        self.assertEqual(info["GMX_VERSION_CENTRAL_BASE_HASH"], "unknown")

    def test_source_archive(self):
        self.extract()
        info = self.version(self.archive, "release-version-info")
        self.assertEqual(
            info["GMX_VERSION_FULL_HASH"], self.commit + " (source archive)"
        )
        self.assertEqual(info["GMX_VERSION_CENTRAL_BASE_HASH"], self.baseline)

    def test_copy_without_git(self):
        # Neither a repository nor an archive: the commit is not known
        shutil.rmtree(self.repo / ".git")
        info = self.version(self.repo, "release-version-info")
        self.assertEqual(info["GMX_VERSION_FULL_HASH"], "")


if __name__ == "__main__":
    unittest.main()
