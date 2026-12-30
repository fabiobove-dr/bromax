# Attribution and redistribution

Bromax is a modified version of GROMACS under the same license, LGPL 2.1 or
later. This page lists what the project does to respect it, and what is open.
It is a reading of the license by the project and not legal advice.

## Rules for changes

- `COPYING`, `AUTHORS`, copyright lines and the licenses under `src/external`
  stay as they are upstream.
- A file that exists in the GROMACS baseline and is changed gets a line with
  the date of the first change (LGPL 2.1, section 2b). Later dates are in the
  Git history. `admin/change_notices.py update` adds missing lines, and the
  quality job of the CI fails without them. The baseline is the one named in
  [bromax-upstream.md](bromax-upstream.md).
- New files get the inherited license header with "The GROMACS Authors".
- Do not write that GROMACS or its authors endorse Bromax, and do not use the
  GROMACS logo to present it.

## Identity

- Programs and log files report the version with the suffix `bromax`. There is no
  Bromax version number yet (#94).
- `gmx --version` and the log files also show the Bromax commit and, as
  `Branched from`, the GROMACS commit it is based on. A build from the source
  archive of GitHub or of `git archive` shows the commit with the note
  `source archive`, because later changes to its files cannot be detected. A
  plain copy of the files without Git has no commit.
- `CITATION.cff` describes Bromax, with GROMACS and its papers as references.
  `CITATION-GROMACS.cff` is the unchanged file of GROMACS 2026.3. Bromax has no
  DOI. Do not invent one, and do not use the one of GROMACS for Bromax.

## Before anything is distributed

The source is public in the repository, with its history. No release, binary or
container image has been published. Before the first one:

| Check | License section | State |
| --- | --- | --- |
| License text, copyright lines and warranty disclaimer are in the source | 1 | done |
| Modified files say so, with a date | 2b | done, checked in CI |
| The whole work stays under the LGPL | 2c | done |
| A binary or image comes with the complete source of its commit and the build scripts, or with an offer for them | 4, 6 | open, #94 |
| A binary includes `COPYING`, `AUTHORS` and the licenses of the libraries built into it | 1, 6 and the licenses under `src/external` | open: only `COPYING` is installed |
| Libraries added by the build, such as FFTW (GPL) or the CUDA libraries, allow the distribution | their own licenses | open, depends on the build |
| A source archive without Git history still shows the changes | 2b | first dates are in the files; decide whether to add the log |
