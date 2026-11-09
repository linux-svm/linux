# Fixed source comparison index

These comparison points keep upstream generation changes separate from donor
feature changes. File/commit counts describe diff size, not adopted feature
count. Current adoption decisions and source/test checkpoints are in the
[feature adoption matrix](FEATURE-ADOPTION-MATRIX.md) and
[integration history](INTEGRATION-HISTORY.md).

| Series | Selected ref at fixed tip | Fixed comparison | Recorded diff size / purpose |
| --- | --- | --- | --- |
| Integrated Linux | historical integration point | [Linus base `c339f401` → `96f178bc`](https://github.com/thehajime/linux-private/compare/c339f4010dea8b0d754f84ace70cd1b089878ef8...96f178bc731c0c6799e6031c07663229a5f3dae5) | 193 commits, 240 files; fixed historical source point |
| Pre-task Linux | task-start snapshot | [Start `4e41b5ab` → `96f178bc`](https://github.com/thehajime/linux-private/compare/4e41b5ab461a520d68c8bb75a8dd57624c701a83...96f178bc731c0c6799e6031c07663229a5f3dae5) | 153 commits, 156 files; task-era changes and CI |
| SWMMU fixed donor | `thehajime/linux-private:swmmu-nommu-exp` at `b3abfa58` | Branch tip `b3abfa58b4304a0cdb24e133020568c9d9ebeb73` | T15 fixed common-MM/UML software-MM donor |
| SWMMU excluded former-donor tail | `feature-swmmu-nommu` at `2555127d` | [`swmmu-nommu-exp` (`b3abfa58`) → `feature-swmmu-nommu` (`2555127d`)](https://github.com/thehajime/linux-private/compare/swmmu-nommu-exp...feature-swmmu-nommu) | 9 excluded commits, 3 files: 8 documentation commits and 1 performance-oriented `mm/nommu.c` change |
| SWMMU broad generation context | `feature-swmmu-nommu` at `2555127d` | [Earlier base `4ad423aa` → `2555127d`](https://github.com/thehajime/linux-private/compare/4ad423aa2108485f8bc5dde51fdf9c1ed979ee4b...2555127db3f852222e205d5c2544731c8503a7d6) | 315 commits, 128 files; broad common-MM/UML and legacy-selftest comparison, not the planned merge range |
| SVM default donor | `envzhu/svm-private-linux:fumiagent/svm/2026-10-v6.1` at `fafdf1cc` | [6.1 base `830b3c68` → `fafdf1cc`](https://github.com/envzhu/svm-private-linux/compare/830b3c68c1fb1e9176028d02ef86f3cf76aa2476...fafdf1cccf3ccf09ceb363a3aca1ca0fae93fa51) | 237 commits, 85 files; initial SVM comparison |
| SVM carry donor | `envzhu/svm-private-linux:fumiagent/svm/2026-10-v7.3` at `cc652baa` | [7.3 base `a90ee430` → `cc652baa`](https://github.com/envzhu/svm-private-linux/compare/a90ee4305c4a5df72c11b31dacfdc76e00fcf78a...cc652baa0323b8b84401945d2b4411cea4a74c3a) | 26 commits, 95 files; ARM and carried SVM comparison |
| Legacy SWMMU CI | branch ref not established; fixed comparison tip `ed1f61b0` | [Base `2f88f568` → `ed1f61b0`](https://github.com/thehajime/linux-private/compare/2f88f5689de1a039764d00f466209acf0c010eaf...ed1f61b00a706ada1fcf9f9f12c5a886598ebc33) | 556 commits, 115 files; workflow/job inventory is in `CI-JOB-INVENTORY.md` |

T15 selects `swmmu-nommu-exp` at `b3abfa58` as the fixed donor. The later
`feature-swmmu-nommu` tip `2555127d` remains historical comparison input; its
9-commit, 3-file tail is not adopted. The allocation-failure KUnit case in
`mm/tests/nommu_swmmu_kunit.c`
lines 35–41 is present in the planned-base source and remains deferred as T03.
The separate legacy CI comparison still ends at `ed1f61b0`; its branch ref is
not established by this inventory.

Compare each donor with its own base. Direct default-to-carry or donor-to-7.4
comparisons include unrelated kernel-generation changes and must not be read as
feature adoption percentages.

## Authorized history rewrite scope

- Kernel docs: remove the full
  `collaboration-notes/svm-integration-7.4/Codex-Logs` path from
  `envzhu/svm-private-linux:svm-integration-7.4` history.
- Obsidian: remove tracked paths under `nommu-swmmu/Codex-Logs` dated
  2026-10-29 or later from `thehajime/obsidian:main` history. Preserve earlier
  dated logs. The run summaries are in `INTEGRATION-HISTORY.md`.
- The 2026-11-02 handoff files are deleted from the current trees. The
  authorized history rewrite is limited to the Codex-Logs paths above.
- Do not create or retain local recovery bundles or remote backup refs. Rewrite
  only these two branches; do not change tags, other branches or the parent
  `linux-private` repository.
- Before rewriting, record exact remote branch tips and filtered path lists.
  After rewriting, use fresh clones to confirm target paths are unreachable
  from the rewritten refs and retained source/report trees match outside the
  removed paths. GitHub garbage-collection timing is external to this task.
