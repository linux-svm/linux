.. SPDX-License-Identifier: GPL-2.0-only

SVM LTP release and runtime
===========================

The full syscall-suite lane consumes the pinned public release produced by
``thehajime/ltp``. It does not checkout or patch LTP source in the kernel
repository and does not compile the suite in the runtime workflow. The
release is pinned by tag, source commit, manifest digest, archive digest,
syscall selection digest and the UAPI digest for the integrated kernel.

The GitHub workflow downloads the x86_64 archive and its manifest/checksum,
then runs the release importer. For a local import, first prepare matching
SVM userspace evidence and Linux UAPI headers, then run from the kernel
repository root::

  python3 tools/testing/selftests/nommu/svm_ltp_release_payload.py \
    --archive /path/to/ltp-svm-x86_64.tar.gz \
    --manifest /path/to/release-manifest.json \
    --checksum /path/to/ltp-svm-x86_64.tar.gz.sha256 \
    --userspace /path/to/userspace-evidence \
    --uapi /path/to/headers_install/include \
    --output /path/to/new-ltp-payload

The importer validates release provenance, archive checksum, every extracted
file and link, and the complete syscall selection before creating a normalized
payload. It does not gate import on SVM ELF notes or TCB-size markers. Existing
local patch files and the source-build helper are not part of this path.
The payload verifier used by the image/runtime stages accepts only this
external-release schema.

This import gate validates the release artifact; it does not claim full LTP
runtime coverage. The separate Kirk runtime gate records selected, skipped,
failed, broken and warning counts and must pass independently. The focused
three-test legacy lane is also separate and retains its own source inputs.
