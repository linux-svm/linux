# Source publication index

Published kernel source commits, tree IDs, focused test results and publication
status are consolidated in [integration history](INTEGRATION-HISTORY.md), under
“Published kernel source checkpoints.” Do not infer full R01–R07 acceptance
from a focused source publication.

Current delivery destination: `envzhu/svm-private-linux:svm-integration-7.4`.
The parent `linux-private` repository is not a push target. Current gate state
is in [status dashboard](STATUS-DASHBOARD.md).

The last non-report implementation commit is `98f7db5c361af` (tree
`e02ed5dca5106c9443346d0642c6eef43856032c`). M06 closes at report checkpoint
`3b92e350ac68`; the non-report diff between them is empty. All six integration
commits after sequential base `6129b096c691` lack a developer `Signed-off-by`
line. The assistant cannot create a developer's DCO certification. On
2026-11-06 the developer accepted this and the recorded commit-message findings
as known limitations of the private integration and selected no history
rewrite. M07 review and H06/M13 parent publication are complete.

H06/M13 is now published at parent commit `5c9cb09de16c` on
`envzhu/svm-private-svm-nommulinux:svm-integration-7.4`. A fresh clone using
the published `.gitmodules` URLs checked out all six tested gitlinks cleanly.
