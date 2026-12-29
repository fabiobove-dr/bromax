#!/usr/bin/env python3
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

"""Keeps a notice of change in every file that Bromax modified.

Section 2(b) of the LGPL 2.1 asks that modified files carry prominent notices
of the change and its date. A file needs one when it exists in the GROMACS
baseline and differs from it. The baseline is the first commit named in
docs/dev-manual/bromax-upstream.md and must be in the local history.

usage:
    change_notices.py check     list the files without a notice, fail if any
    change_notices.py update    add the missing notices
    change_notices.py selftest
"""

import datetime
from pathlib import Path
import re
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
NOTICE = (
    "Modified for Bromax since {}, see the Git history for the date of each change."
)
FOUND = re.compile(NOTICE.format(r"\d{4}-\d\d-\d\d").replace(".", r"\."))
C_SUFFIXES = {".c", ".cpp", ".h", ".hpp", ".cu", ".cuh", ".cl", ".clh"}
HASH_SUFFIXES = {
    ".cff",
    ".cmake",
    ".cmakein",
    ".py",
    ".sh",
    ".txt",
    ".yml",
    ".dockerfile",
}
HASH_NAMES = {".flake8", ".gitignore"}
HEADER_END = "the research papers on the package. Check out https://www.gromacs.org."


def git(*args):
    return subprocess.run(
        ["git", *args], cwd=ROOT, capture_output=True, text=True, check=True
    ).stdout.splitlines()


def add_notice(name, text, date):
    """Returns the text with a notice, or None for an unknown type of file"""
    path, lines, notice = Path(name), text.split("\n"), NOTICE.format(date)
    if path.suffix in C_SUFFIXES:
        # After the license header
        at = lines.index(" */") + 1 if text.startswith("/*") else 0
        new = [f"// {notice}"]
    elif path.suffix in HASH_SUFFIXES or path.name in HASH_NAMES:
        header = [i for i, line in enumerate(lines[:60]) if line.endswith(HEADER_END)]
        at = header[0] + 1 if header else int(text.startswith("#!"))
        new = ["#", f"# {notice}"] if header else [f"# {notice}"]
    elif path.suffix == ".rst":
        at, new = 0, [f".. {notice}", ""]
    elif path.suffix == ".md":
        # After the title
        at = lines.index("") + 1
        new = [f"<!-- {notice} -->", ""]
    elif path.name == "README":
        at = lines.index("") + 1
        new = [notice, ""]
    else:
        return None
    return "\n".join(lines[:at] + new + lines[at:])


def missing():
    provenance = (ROOT / "docs/dev-manual/bromax-upstream.md").read_text()
    baseline = re.search(r"\b[0-9a-f]{40}\b", provenance)[0]
    # Includes changes that are not committed yet
    changed = git("diff", "--name-only", "--diff-filter=MR", "-M", baseline)
    for name in changed:
        text = (ROOT / name).read_text(errors="surrogateescape")
        if not FOUND.search(text):
            yield name, text, baseline


def update():
    unknown = []
    for name, text, baseline in missing():
        dates = git("log", "--reverse", "--format=%as", f"{baseline}..HEAD", "--", name)
        date = dates[0] if dates else datetime.date.today().isoformat()
        new = add_notice(name, text, date)
        if new is None:
            unknown.append(name)
        else:
            (ROOT / name).write_text(new, errors="surrogateescape")
            print(f"{name}: {date}")
    if unknown:
        sys.exit(f"add a notice by hand: {', '.join(unknown)}")


def check():
    names = [name for name, _, _ in missing()]
    if names:
        sys.exit(
            "Files changed from GROMACS without a notice, run"
            " admin/change_notices.py update:\n" + "\n".join(names)
        )


def selftest():
    notice = NOTICE.format("2026-12-29")
    cases = {
        "a.cpp": ("/*\n * L\n */\nint i;\n", f"/*\n * L\n */\n// {notice}\nint i;\n"),
        "b.py": (
            f"#!python\n# {HEADER_END}\nx\n",
            f"#!python\n# {HEADER_END}\n#\n# {notice}\nx\n",
        ),
        "c.sh": ("#!sh\nx\n", f"#!sh\n# {notice}\nx\n"),
        "d.rst": ("T\n=\n", f".. {notice}\n\nT\n=\n"),
        "e.md": ("# T\n\nx\n", f"# T\n\n<!-- {notice} -->\n\nx\n"),
    }
    for name, (text, expected) in cases.items():
        assert not FOUND.search(text)
        assert add_notice(name, text, "2026-12-29") == expected, name
        assert FOUND.search(expected)
    assert add_notice("f.pdb", "x", "2026-12-29") is None
    print("ok")


if __name__ == "__main__":
    commands = {"check": check, "update": update, "selftest": selftest}
    if len(sys.argv) != 2 or sys.argv[1] not in commands:
        sys.exit(__doc__)
    commands[sys.argv[1]]()
