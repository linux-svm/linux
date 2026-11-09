# GitHub Actions Storage notification audit — corrected 2026-11-03 16:03 JST

Account: `thehajime`. User-provided notices: **90%** on 2026-11-02
23:31 JST and **100%** on 2026-11-03 03:13:35 JST, product “Actions
Storage” and a stated 0.5 GB monthly included allowance. GitHub's
[metered billing cycle](https://docs.github.com/en/billing/concepts/billing-cycles)
starts at **00:00 UTC on the first of each month**, so the relevant November
period began **2026-11-01 09:00 JST**. The 2026-10-29 cleanup of
10,510 artifacts / 316,526,459,163 B was in `thehajime/linux-private`, which
changed from public to private that day. Its October accrual does not carry
into the November metered period; deletion had already happened before this
period began.

The two GitHub notices for `thehajime` explicitly say the included usage
resets **December 1, 2026**. Their received times are 2026-11-02 23:31:41
and 2026-11-03 03:13:35 JST, respectively. These are billing-alert times,
not timestamps of artifact creation.

The [November private-run audit](INTEGRATION-HISTORY.md)
found **27** Actions runs across the owned private repositories on November
1 UTC: 18 in `linux-private` and 9 in `aports-svm-private`. The last run
finished November 2 08:32:36 JST, roughly 15 hours before the 90% notice.
The exact workflow YAML for each run's head SHA spans 14 Linux and 4 aports
revisions; none directly calls `actions/upload-artifact`,
`actions/download-artifact`, or the `/actions/artifacts` API. Three Linux
revisions use Actions cache, which has a separate allowance. These checks
weaken the hypothesis that November private CI generated artifact storage,
but indirect package publication or earlier deleted short-lived objects
cannot be excluded without the account Usage ledger.

The read-only audit across 74 owned repositories found no Actions run started
or continuing between the two notice times and no artifact uploaded in that
window. A further API inventory of all **27 owned private repositories**
found **zero currently retained artifacts**. One `linux-private` cache of
110,489,167 B was created 2026-11-01 20:48:53 UTC; caches have a separate
per-repository quota and billing SKU. Current artifact inventory cannot reveal
already accrued November storage after an artifact was deleted or expired.
The current token lacks `user`/`read:packages` access: billing Usage and
Packages cannot be inspected, so the exact account-level SKU, repository and
day are **unverified**. Ordinary CI job logs and job summaries do not count
toward artifact storage; a log deliberately uploaded with
`actions/upload-artifact` does. Artifact usage is metered by GB-hours and the
reported usage may lag **6–12 hours**, so the 3 h 42 min 35 sec notice gap
does not identify a same-time CI operation or storage rate. A 90% to 100% rise can occur while no workflow runs because already retained billable data continues to accrue hourly; alert delay also prevents attributing the gap to a specific operation.
[GitHub Actions billing](https://docs.github.com/en/billing/concepts/product-billing/github-actions),
[SKU names](https://docs.github.com/en/billing/reference/product-and-sku-names).

`thehajime/linux` and `thehajime/ltp` are currently **public**. Their old
artifacts were inventoried before the user-authorized deletion, but they are
not sound inputs for estimating the personal paid `actions_storage` usage.
GitHub documents standard Actions on public repositories as free; the
[GitHub Community accepted answer](https://github.com/orgs/community/discussions/26438)
explicitly says public repository artifacts do not count toward storage
limits. A current official page with that exact artifact-specific sentence
was not found, so the account's Usage ledger remains the deciding evidence.
The earlier calculation that used their combined ~0.412 GiB to infer ~9.7 GiB
from the 90→100% interval is withdrawn: it assumed these public artifacts
were billable and that notices tracked exact real-time accrual.

At about 10:04 JST, the **historical public artifact inventory** was:

| Repository | Artifacts | Bytes |
| --- | ---: | ---: |
| `thehajime/linux` | 267 | 440,522,987 |
| `thehajime/ltp` | 7 | 1,409,597 |
| Total | 274 | 441,932,584 |

The Linux artifacts came from 13 August 5–20 workflow runs, with expiry
dates November 3–18 UTC. These figures describe retained public artifacts at
the inventory time; they are **not November billable usage**.

To identify the charge, open **Settings → Billing and licensing → Usage**,
select November 1–3 and Product **Actions**, then inspect SKU
`actions_storage` grouped by repository and day or export the CSV. Compare
`actions_cache_storage` and `packages_storage`; check the billing owner shown
there. [Usage guide](https://docs.github.com/en/billing/tutorials/gather-insights),
[SKU reference](https://docs.github.com/en/billing/reference/product-and-sku-names).

The old [`thehajime/linux` default-branch `ci.yml`](https://github.com/thehajime/linux/blob/zpoline-nommu-v6.10/.github/workflows/ci.yml#L597-L611) content blob
`7feeab5d80c79919eadb79d3a2bfc1651620ba70` uploads LTP HTML
individually at lines 597–602, then uploads `output/ltp/*` again as
`test-result-ltp-*` at lines 607–611. It sets no `retention-days`, matching
approximately 90-day observed expirations. A downloaded sample
`test-result-ltp-native` artifact from run `31137292915` contains two
28,344,125-byte `debug.log` copies with the same SHA-256, three copies of a
5,062,883-byte `results.json`, and an HTML report also uploaded separately.
The ZIP's billed compressed size is 3,447,956 bytes; raw duplicate byte
counts are not a measured compressed-byte savings. Ordinary job logs and job
summaries do not count toward artifact allowance, but log files explicitly
uploaded as artifacts do. [GitHub billing examples](https://docs.github.com/en/billing/concepts/product-billing/github-actions),
[workflow artifacts](https://docs.github.com/en/actions/concepts/workflows-and-actions/workflow-artifacts).

For **future** old-CI runs, the smallest source change is to add
`retention-days: 14` to the raw `test-result-ltp-*` upload while retaining
individual HTML reports at their existing period. That preserves same-run
`bench-result` downloads, which happen immediately, and gives time to archive
failure details and issue #4 evidence in private notes. A later change can
exclude duplicate `kirk.root` directories and the separately uploaded HTML
from the raw bundle, after validating consumers of those paths. GitHub's
artifact-specific retention affects only newly created artifacts; it will
not lower already accrued usage or alter the 274 existing artifacts.
[Custom artifact retention](https://docs.github.com/en/actions/tutorials/store-and-share-data),
[repository retention behavior](https://docs.github.com/en/repositories/managing-your-repositorys-settings-and-features/enabling-features-for-your-repository/managing-github-actions-settings-for-a-repository).

A concrete, **local and unpushed** one-line candidate now exists: old public
`thehajime/linux` branch `zpoline-nommu-v6.10` source
`dfebc378bc04da60d0bb9ec86989b56f7f1e3909` plus AI-attributed commit
`6591739061abcdf92e7e7cf67e9b6ae2fa4fa2f2` in
`/tmp/svm-actions-storage-stage`. [Review patch](INTEGRATION-HISTORY.md)
is the one-file diff with SHA-256
`2355cb757c732ea31c08b5060a97e23c8156e1ec81aaa4bdde4f6fc9319987c7`.
PyYAML confirms the parsed workflow changes only by this one key; the HTML
upload and same-run artifact download are structurally identical, and
`git show --check` passes. Public submission requires human review/DCO under
the kernel AI-coding instructions. This candidate has no `Signed-off-by`.

The subsequent user-authorized [verified half-deletion](INTEGRATION-HISTORY.md) removed the oldest
seven complete public workflow runs: **128/267 artifacts**,
**204,099,250/440,522,987 B**. A fresh API enumeration found the expected
**139 artifacts / 236,423,737 B**, with zero deleted IDs remaining.
Adding unchanged `thehajime/ltp` (7 / 1,409,597 B) gives the two active
repositories **146 artifacts / 237,833,334 B** immediately after deletion. The selected artifacts were due to expire November 3–4 UTC. This was a
public repository cleanup, and no improvement in the personal billable
`actions_storage` figure is established; already accrued usage is unchanged. Their
ZIP payloads were not archived, but the exact metadata, IDs and API results
are preserved in the linked record. No billing setting, Packages/cache item
or workflow source was changed. R06 final evidence and the November
`actions_storage` Usage breakdown remain open. The public workflow `retention-days: 14` candidate may reduce future
retained artifacts, but it is not a demonstrated fix for this notification.
