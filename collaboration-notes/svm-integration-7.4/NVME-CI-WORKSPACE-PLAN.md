# T23: local NVMe layout for SVM CI

## Observed state and preparation

The initial check on 2026-11-06 found namespace mismatch and read-only ext4.
After the user reformatted and remounted the device, host `findmnt` and an
independent Docker bind both report `/dev/nvme0n1` as writable Btrfs with SSD,
asynchronous discard and free-space-tree support. Capacity is 1.9 TiB with
approximately 1% used.

Subvolumes now exist at `svm/{git,work,build,ccache,evidence}`. Work, build and
evidence contain separate runner-1 through runner-20 child subvolumes. The
top-level data subvolumes use the Btrfs `zstd` compression property. Work,
build and evidence are owned by the Actions runner UID; ccache retains group
1010 and mode 2770.

Runner 8 was the first idle canary. After it passed, every runner was stopped
only after its current job completed, bound to the corresponding NVMe work
subvolume and restarted. Runners 1–20 all see Btrfs, UID 1001 can
create/remove a probe file, and every listener is live. The hidden NFS
directories were not deleted and are restored by unmounting.

After run 42167682762 became terminal, the shared cache was copied with
`rsync -aHAX --numeric-ids`. Both trees contain 272,969 regular files and the
same 6,029,813,116 logical bytes. The sorted relative-path/size manifests and
deterministic content-hash sample match. Directory xattrs differ only because
the destination inherits the Btrfs compression property. The verified copy is
bound at `/home/tazaki/.ccache/svm`; every runner sees Btrfs and the cache keeps
UID/GID 1010, mode 2770 and its 10 GiB limit. Existing statistics report
87,774 cacheable calls and 35,316 hits.

The device UUID and all 21 bind mounts are recorded in `/etc/fstab`. Generated
systemd mount units are active and order `/nvme` before the workspace/cache
binds and those binds before `docker.service`. This prevents a reboot from
silently starting runners on the underlying NFS paths. A reboot has not been
performed as part of this preparation.

Docker uses `overlay2` under `/var/lib/docker` on local ext4 `/dev/sda3`.
Therefore the explicit `/tmp/svm-*` KUnit build directories inside runner
containers are already local rather than NFS. Do not move those paths merely
to satisfy T23; first compare local ext4 and NVMe with the same config. The
immediate NFS removals are Actions checkout/evidence workspaces and the shared
7.0 GiB on-disk ccache.

## Target layout

Use the writable Btrfs filesystem with SSD, compression, free-space-tree and
asynchronous discard enabled. `noatime` remains an optional mount-level tuning
for the next maintenance window; it is not required for the canary. The
separate subvolumes are:

| Subvolume | Use | Policy |
| --- | --- | --- |
| `svm/git` | one bare object mirror and immutable source templates | CoW and compression; fetch once, create worktrees from the local mirror |
| `svm/work/runner-N` | Actions checkout and git worktrees | CoW; short-lived per-run directories or snapshots |
| `svm/build/runner-N` | kernel, LTP and userspace output directories | separate from source; benchmark CoW versus `chattr +C` before choosing because large rewrite-heavy builds may fragment under CoW |
| `svm/ccache` | existing `/home/tazaki/.ccache/svm`, capped at 10 GiB | preserve the public path with a bind mount; copy and verify the current cache before switching |
| `svm/evidence` | run summaries, manifests and logs | compressed CoW; retain only the documented local evidence interval |

Keep each container's current visible path
`/opt/github-runner[/runner-N]/work`. On the host, bind-mount the corresponding
NVMe subvolume onto those paths before starting the runner containers. This
preserves workflow assumptions and the API-free handoff discovery added in
`a3a1298b11dc8`. Keep runner state separate from workspaces so a workspace
rollback does not duplicate registration credentials.

Use a local bare mirror plus `git worktree` for source sharing. Worktrees
already share Git objects, so do not create a full clone per job. Use Btrfs
read-only snapshots only for stable source/input templates; use out-of-tree
build directories for generated objects. Do not snapshot live Docker state or
active build directories.

## Migration gate

1. **Complete:** make the Btrfs mount visible in the Docker/runner host
   namespace and verify it from a disposable container.
2. **Complete:** create the layout and bind runner 8 as the reversible canary;
   verify writes and its listener.
3. **Complete:** stop scheduling new work and wait for run 42167682762 to
   finish. Its 12 all-config KUnit shards passed.
4. **Complete:** copy and verify the idle 7.0 GiB ccache, then bind it at
   `/home/tazaki/.ccache/svm` so workflow paths remain unchanged.
5. **Complete:** bind runner work paths 1–20 one at a time after their jobs
   finish; every listener and Btrfs write probe passes. Hidden NFS directories
   remain intact for rollback.
6. **Complete:** persist the UUID mount and 21 binds in `/etc/fstab`; verify the
   generated systemd units are active and ordered before Docker.
7. **Complete:** [kernel-core run 42181088720](https://github.com/thehajime/linux-private/actions/runs/42181088720)
   tested exact source `db757c72280140426199ea56c6e72d22d3cbe373` on runner
   4's NVMe workspace in 3m32s. KUnit reported 1,063 pass / 63 skip / zero
   fail, guest gates 47/47, native syscalls 2/2 and VMA tests 34/34. The UML
   cache remained capped at 10 GiB and reported 6,389 cumulative hits. Local
   evidence is under `svm-evidence/42181088720-1` in that workspace.
8. **Complete:** corrected exact-source full run
   [42185903001](https://github.com/thehajime/linux-private/actions/runs/42185903001)
   passed handoff discovery, all implemented required gates, full LTP
   1,477/1,477 labels in both modes and all benchmark families.
9. Keep the hidden NFS workspace available as a rollback point through the
   next maintenance/reboot check. Roll back by stopping the runner and restoring the original
   bind mount; do not rewrite Git history or change Actions storage settings.

The full T13 run has now validated the live migration. The external
LTP/APK/GHCR producer items still require new compatible assets and remain
separate follow-up work.

## Observed timing and performance claim

The migration removed NFS from Actions checkout/evidence workspaces and the
shared compiler cache. It did not move Docker overlay or `/tmp/svm-*` build
directories, which were already on local ext4. The observed GitHub run windows
are:

| Run | Storage / scope | Result | Wall time |
| --- | --- | --- | ---: |
| 41301758240 | NFS-era; all-config full run, 12 KUnit shards | PASS | 1h03m06s |
| 42141486014 | NFS-era; all-config run with checkout/header failures | FAIL | 1h45m25s |
| 42167682762 | transition run; all-config shards passed, handoff failed | FAIL | 1h46m16s |
| 42181088720 | NVMe; kernel-core canary only | PASS | 3m37s |
| 42181953399 | NVMe; aggregate run, LTP/benchmark incomplete | FAIL | 25m00s |
| 42185903001 | NVMe; aggregate full implemented gate | PASS | 37m28s |

The successful NVMe full run is 25m38s (40.6%) shorter than the older
successful NFS-era run. This is an observed end-to-end difference, not an NVMe
speedup measurement: the old run used 12 all-config KUnit shards, while the new
run used six aggregate profiles; source, cache warmth, LTP batching and runner
load also differ. No same-source/same-scope NFS versus NVMe A/B was run, so a
causal percentage is not claimed. The demonstrated benefits are removal of NFS
checkout stalls/clock-skew exposure, Btrfs-local workspace writes, persistent
10 GiB ccache access and a successful 37m28s full gate. A controlled A/B or
per-step checkout/build/cache timing is still required to quantify NVMe alone.
