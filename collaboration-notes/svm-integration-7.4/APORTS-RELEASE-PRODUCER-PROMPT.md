# T21 prompt: publish the public SVM/SWMMU APK repository

Delivery status (2026-11-07): stage 1 executed. Public branch
`thehajime/aports:svm-integration-7.4` at `a3d1ce241a4c` starts from
`nommu-uml-master-swmmu` (`62fb67ec8b15`) and carries the source-matched SVM
musl/BusyBox profile. Broader package builds, signed APKINDEX/Release and guest
validation remain to be executed; the two-package private snapshot is evidence,
not the publication target.

Paste the following into the aports producer task:

> In public `thehajime/aports`, create/update an `svm-integration-7.4` branch
> from the existing `nommu-uml-master-swmmu` work. Preserve Alpine behavior when
> `SWMMU` is unset. Port the integration ABI deliberately and publish signed
> x86_64 APK repositories for `nommu-plain` and `nommu-swmmu`.
>
> The existing public producer proves the intended package scope is broader
> than musl and BusyBox. Recover and validate at least: musl-nommu,
> busybox-nommu, libcrypto3, libssl3, openssl-dev, zlib-nommu,
> apk-tools-nommu, coreutils-nommu, nginx-nommu, python3-nommu,
> ncurses-nommu, pcre-nommu, libcap-nommu, zsh-nommu and emacs-nommu. Keep the
> existing host/target separation, guest compiler profile and signed package
> tests. Record an explicit disposition for every package if the current SVM
> ABI cannot build or run it.
>
> Preserve and classify the branch TODOs: GMP-enabled coreutils, GCC generated
> stack-probe instrumentation, NOMMU/SAS SMP reconciliation, and terminal
> application follow-ups. Do not remove the current coreutils workarounds until
> matching compiler and guest tests pass.
>
> Publish `APKINDEX.tar.gz`, APKs, public signing key, SHA-256 sums and a
> machine-readable provenance/compatibility manifest under an immutable Release
> and as an HTTPS-readable APK repository. The manifest must bind aports,
> Linux/UAPI, GCC/plugin, musl/loader, package recipes, build scripts and key
> fingerprint. Verify a clean `apk add` consumer and both seccomp/zpoline guest
> modes. Add negative tests for wrong ABI/input, tampered APK/index/signature,
> missing package and incomplete upload. Do not change Actions storage policy.
>
> Return the branch/commit, Release and repository URLs, package inventory,
> checksums, signing fingerprint, build/runtime results and unresolved TODOs.

After this branch and repository pass, the parent integration repository should
use submodule path `aports` with URL `https://github.com/thehajime/aports` and
pin the verified `svm-integration-7.4` commit. Linux CI should download the
Release/APK repository and install with `apk add`; it should not rebuild aports
in the normal consumer run.
