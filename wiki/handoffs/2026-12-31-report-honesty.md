---
type: handoff
date: 2026-12-31
status: DONE
tags: [handoff]
---

# Handoff — Report honesty (2026-12-31)

## Done

- The decided design of report honesty is recorded on [[src/PudnLab]].
- The code does this now. Laboratory reports now name the tree as clean, changed, or unknown.
- The digest of the program stays the digest of that program. When the adapter names a file the program runs, the report records that file as script. If there is no such file, script is none.
- A replay notes when the script is another one than in the first run.
- A made-up repository that git cannot read is reported as unknown.
- The plain laboratory run passed 1208 self-test checks with 0 failed, and 62 calibration conditions with 0 not as defined.

## Decided

- A laboratory report records whether the source tree was changed. The environment of a report names the tree as clean, changed, or unknown.
- The laboratory finds the repository above the adapters folder, the same way it finds the commit. It asks git for the status of that repository.
- Clean means git printed nothing. Changed means git printed a difference, including untracked files that git does not ignore. Unknown means git could not be asked, or the folder is not a repository. A made-up repository that git cannot read is unknown.
- The digest of the program an adapter starts stays the digest of that program. When the adapter also names a file that the program runs, the report records the digest of that file as script. If the adapter names no such file, script is none.
- A change in the script alone then changes the report. A replay notes when the script is another one than in the first run.

## Open

- `real-hour` passed. That run belongs to [[handoffs/2026-12-31-hour-of-real-programs]]. This is one computer, not a physical network.
- GitHub Laboratory on dev is still the earlier failure on commit ae7844b. The local macOS children-count check passed. GitHub stays red until a push.

## Exact next action

Do not push unless asked. Remaining laboratory gaps stay open.

## Links

[[src/PudnLab]] · [[grammar/c]] · [[CHANGELOG]] · [[00-INDEX]] · [[handoffs/2026-12-31-hour-of-real-programs]]

## Referenced by

- [[00-INDEX]]
- [[src/PudnLab]]
- [[CHANGELOG]]
