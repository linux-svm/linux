# Parent submodule plan

This document records the selected repository paths, roles and published
gitlinks. Source and runtime gates passed before H06/M13 publication.

## Agreed layout

| Parent path | Repository / role | Pin timing |
| --- | --- | --- |
| `linux` | The single Linux kernel repository; ARM and UML use the same integrated repository. Do not add `linux-uml`. | After R01–R07 and final same-source checks. |
| `aports` | The Alpine package repository/overlay required for the userspace build and runtime. Use this path name, not `aports-svm`. | After R05 source-matched package and installed-runtime checks. |
| `uClibc`, `Buildroot`, `GCC`, `binutils`, `musl`, `LTP` | Existing or required user-space/toolchain inputs, subject to the R01 dependency inventory and R05 test plan. | Pin the exact tested source revisions at closeout. |
| `kirk` | Optional LTP consumer dependency. | Add only if the final LTP reconstruction requires it. |

The layout and path names are settled. H06/M13 publishes parent commit
`5c9cb09de16c` and verifies its six integration gitlinks in a fresh clone. The
parent `linux-private` repository is not a push target.

## Tested source-pin candidates — 2026-11-06

These published pins reproduce the completed M06 initial-scope evidence. The developer
accepted M07's commit-message/DCO findings as known private-integration
limitations and selected no history rewrite. H06/M13 publication and
fresh-clone verification pass.

| Input | Tested pin | Remote/ref or immutable source | Evidence consumer |
| --- | --- | --- | --- |
| Linux implementation | `98f7db5c361af8b28ac7b4a5a55fee11cfce8537` (tree `e02ed5dca5106c9443346d0642c6eef43856032c`) | `envzhu/svm-private-linux:svm-integration-7.4`; later commits through M06 close `3b92e350ac68` are report-only | H02/H03 ARM runtime, M05 UML package/runtime, M06 matrix/LTP/applications |
| Buildroot | `4ff33150f07acc08b2af4aed49af8f76b0588577` | `envzhu/svm-private-buildroot:svm-integration-7.4` | H03 fixed package and standard rootfs |
| GCC | `8eeecb776dae0822489c411b0fa3360a3a4a8246` | `envzhu/svm-private-gcc:svm-integration-7.4` | H03 final GCC/plugin and fixtures |
| binutils | `40b870df56afbf40a90584c9d02b2bbf21949ff9` | `envzhu/svm-private-binutils:fumiagent/svm/2026-09-W1` | H03 package/toolchain |
| uClibc-ng | `f3c4a8cf62c427a10f18564b6bcfbf78b7313098` | `envzhu/svm-private-uclibc-ng:svm-integration-7.4` | H03 package/rootfs primary runtime |
| aports recipe | `50d18161d7f9578492f2d9b35b7a6c8acba71265` | ancestor of `thehajime/aports-svm-private:main` `3392df3489eb5a48ad9ff40e7862c4306a46c721` | M05 APK/userspace/rootfs and M06 applications |
| musl | 1.2.6-r12 recipe and SVM patches at aports `50d18161d7f9` | packaged source; no separate gitlink | M05 loader `1d81f4c64e87`, installed runtime |
| focused LTP | `1bb350a1cd55501173e33f1836a674494f2cb48b` plus private input `10f58bcd5e13b2c9848fa0119222b4c987a11470` | `thehajime/ltp` and pinned private input | M06 focused 3/3, 102 assertions |
| netperf / lmbench | `afc51ff9764741da4ed6702651fba9d9c23f8557` / `2c954d38449228393ddfef163a2b07505f6f167f` | upstream/pinned private forks | M06 30/30 and 26/26 application gates |
| iperf3 / nginx / OpenSSL | iperf3 3.21 SHA-256 `656e4405ebd6`; nginx 1.30.4 and OpenSSL 3.5.9 pinned SHA-512 values in history | immutable release archives | M06 4/4 and 32/32 application gates |

Kirk and the expanded full-LTP image are not initial-scope gitlinks: full LTP
is T13. A separate musl gitlink is also unnecessary because the exact tested
source and patches are carried by the pinned aports recipe.

## Dependency and acceptance rules

- R01 records each repository's purpose, exact source SHA, dependency edges,
  and the tests that consume it.
- R04 establishes the required compiler/libc ABI before package integration.
- R05 builds and runs the source-matched Buildroot and aports/musl or uClibc
  paths. A package build alone does not establish installed-runtime success.
- Final gitlinks point to exact tested SHAs, not branch tips or provisional
  producer workflow revisions.
- Verify recursive clone and submodule update in a fresh authorized clone
  after all pins are selected.

## Previously observed parent state

The intended parent target
`envzhu/svm-private-svm-nommulinux:svm-integration-7.4` is published at
`5c9cb09de16c61cce9888b0d69a340bd367dc713`. Its integration gitlinks are
Linux `03956d04980d`, aports `50d18161d7f9`, Buildroot `4ff33150f07a`, GCC
`8eeecb776dae`, binutils `40b870df56af`, and uClibc-ng `f3c4a8cf62c4`.
Relative private-module URLs were corrected to the `svm-private-*`
repositories, and aports uses its `thehajime/aports-svm-private` SSH URL. A
fresh clone resolved all six URLs and checked out clean matching HEADs.

At parent commit `46379aecbca8133b283a5aa5e19871d65a8d57bf`, the tree had 13
gitlinks, including `linux=cc652baa0323b8b84401945d2b4411cea4a74c3a`, and no
`linux-uml`, `aports`, `ltp` or `kirk` entry. This was a read-only inventory;
it did not verify clone permissions or final reproducibility. Historical
producer revisions and detailed test evidence are summarized in
[integration history](INTEGRATION-HISTORY.md).
