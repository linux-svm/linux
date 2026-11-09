# Local interactive runtime shells

These are developer probes, not the CI acceptance gate. Keep the kernel and
userspace artifacts from the same recorded source/toolchain tuple where the
runbook provides one. Run from a terminal so the guest serial console is
interactive.

## UML

The UML carry rootfs already contains BusyBox and `/bin/sh` (the link points to
BusyBox). Use the kernel, rootfs, and pinned image recorded in
[`KERNEL-REVIEW-COMPARES.md`](KERNEL-REVIEW-COMPARES.md):

```sh
docker run --rm --init -it --pull=never --network none --cpus 2 \
  --memory 3g --memory-swap 3g --ulimit core=0 --cap-add SYS_RAWIO \
  --entrypoint /linux \
  -v "$e/benchmark-handoff/linux:/linux:ro" \
  -v "$e/rootfs/system-root:/rootfs" \
  "$image" mem=1G svm.region_cow=on kunit.enable=0 root=/dev/root \
  rootfstype=hostfs rootflags=/rootfs rw init=/bin/sh console=tty zpoline=0
```

At the prompt, `exit` returns control and powers down the UML process. The
rootfs builder creates `/bin/sh -> busybox`; it is not necessary to add a
separate shell package.

## ARM MPU SVM

The ARM NOMMU selftest runner builds the integrated ARM kernel, embeds the
hash-checked carry rootfs, and runs QEMU on the MPS3 AN547 MPU model. To stop
after the tests and enter BusyBox instead of halting, pass
`--interactive-shell`:

```sh
export CCACHE_DIR=/home/tazaki/.ccache/svm/arm-sdk
export CCACHE_COMPILERCHECK=content
python3 tools/testing/selftests/nommu/svm_arm_ci.py \
  --source "$src" --sdk "$sdk" --fixtures "$fixtures" \
  --build-dir "$build" --output "$output" \
  --profile nommu-selftests --rootfs "$rootfs_cpio" \
  --rootfs-manifest "$rootfs_manifest" --interactive-shell
```

The runner inherits the terminal for QEMU's serial console and also saves the
serial transcript in `$output/serial.log`. The init process runs both upstream
NOMMU tests first. It prints `T18_ARM_SHELL_READY` before starting `/bin/sh -i`;
after `exit`, it prints `T18_ARM_SHELL_EXITED` and halts normally. Use `poweroff
-f` from the shell to end the guest immediately. Without the flag, CI behavior
is unchanged and the guest halts automatically after the tests.

The carry rootfs is SVM-note-tagged and supplies BusyBox plus the uClibc
runtime. It is a userspace harness, not proof of compatibility with every ARM
application. The runner verifies the archive digest and records source and
binary hashes with its output.
