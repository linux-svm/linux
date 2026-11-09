# SVM / SWMMU integration reports

Use these documents as the current entry points:

| Document | Role |
| --- | --- |
| [Status dashboard](STATUS-DASHBOARD.md) | Current gate state, progress and next stage |
| [Feature adoption matrix](FEATURE-ADOPTION-MATRIX.md) | Intended component map, donor mapping, evidence and TODO links |
| [Remaining work](REMAINING-WORK.md) | The only authoritative T01–T57 status list; initial scope, R01–R07 gates, effort and dependencies |
| [Integration history](INTEGRATION-HISTORY.md) | Concise source, test, result and decision checkpoints |
| [Parent submodule plan](PARENT-SUBMODULE-PLAN.md) | Agreed repository paths and conditions for final gitlinks |
| [Source diff index](INTEGRATION-SOURCE-DIFF-INDEX-2026-11-02.md) | Fixed donor comparison points and history rewrite checks |
| [Local shell runbook](LOCAL-RUNTIME-SHELL.md) | Start an interactive shell in local UML and ARM SVM guests |

Other topic documents retain technical material such as CI migration, legacy
test mapping, ARM runtime boundaries, Buildroot/APK integration and measured
timing. They may cite a T-number as evidence or a dependency, but must link to
`REMAINING-WORK.md` instead of maintaining another status list. The dashboard
summarizes current execution, and the adoption matrix shows the planned and
implemented component relationships.

The current review branch is `svm-integration-7.4`. Integration remains
incomplete. Do not push the parent `linux-private` repository. GitHub Actions
storage/artifact changes are outside this task.

The prior CI-development branch's status, tests and TODOs have been reconciled
into these entry points. Its source snapshot is retained under the archive tag
recorded in `CURRENT-INTEGRATION.md`; do not use it as a second progress view.
