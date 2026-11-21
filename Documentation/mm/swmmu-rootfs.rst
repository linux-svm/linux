
.. note::

   This page records the legacy UML SWMMU donor interface and its tested
   userspace workflow.  The SVM/SWMMU integration keeps it as donor reference;
   commands, package pins, images, and limitations are not evidence for the
   current integrated SVM profiles.  See
   ``tools/testing/selftests/nommu/README.svm`` and the integration reports
   in the svm-private/svm-nommulinux superproject under
   ``collaboration-notes/svm-integration-7.4`` for current gates.

===========================
Build a UML SWMMU rootfs
===========================

For the normal download/export/boot path, use ``swmmu-quick-start.rst``.
This page is the advanced rootfs companion to ``swmmu-quick-start.rst``.
It uses prebuilt SWMMU packages and a host-side APK tool; Docker and package compilation are
not required. Run the shell commands below in Bash on the host. They create a
new, dedicated directory, not an existing installation.

Inputs
======

Install ``curl``, ``tar``, and a trusted host APK tool (``apk`` on Alpine, or
``apk.static`` on another distribution). Obtain the official Alpine signing
keys separately, for example from a trusted Alpine installation's
``/etc/apk/keys``. Do not execute the SWMMU guest's APK tool on the host.

Select a release compatible with your kernel from
https://github.com/thehajime/aports/releases. The following is the package
release used by the accepted October 2026 CI, not an automatically updated
latest-release selector::

   RELEASE=ci-nommu-5e87e3a32c086ab1f7b03ed1772dc95c42e04970-a3816eafb3eeb8e1e673d9f43cde169bd684c5a1
   WORK="$PWD/swmmu-userspace"
   ROOTFS="$WORK/rootfs"
   APK=/absolute/path/to/apk.static
   ALPINE_KEYS=/absolute/path/to/trusted/alpine/keys
   mkdir "$WORK"
   mkdir "$ROOTFS" "$WORK/artifacts" "$WORK/keys"
   curl -fL "https://github.com/thehajime/aports/releases/download/$RELEASE/nommu-apks.tar.gz" \
       -o "$WORK/nommu-apks.tar.gz"
   printf '%s  %s\n' \
       56e832236a6a12a769189e676f6b3f9d50efa340442c7ce66e6f7294a0d181cf \
       "$WORK/nommu-apks.tar.gz" | sha256sum -c -
   tar -xzf "$WORK/nommu-apks.tar.gz" -C "$WORK/artifacts"
   cat "$WORK/artifacts/manifest.txt"

The digest above pins this release; update it when selecting a different
release. Review its signing keys before trusting them. The manifest identifies the aports
commit, package kernel commit, and Alpine base. A different kernel SHA needs
an explicit compatibility review; the SHA alone does not establish an ABI
mismatch or compatibility. The October CI used the release above with kernel
``ad26b8b28d7307811241cfbf1a69b9d7184da611`` after such a review.

Install packages
================

Use the ``nommu-swmmu`` packages, not ``nommu-plain``. For the release above,
the repository base is Alpine edge::

   cp "$ALPINE_KEYS/"*.rsa.pub "$WORK/keys/"
   cp "$WORK/artifacts/keys/"*.rsa.pub "$WORK/keys/"
   printf '%s\n' \
       https://dl-cdn.alpinelinux.org/alpine/edge/main \
       https://dl-cdn.alpinelinux.org/alpine/edge/community \
       > "$WORK/repositories"
   PKGS="$WORK/artifacts/nommu-swmmu/packages"
   sudo "$APK" --root "$ROOTFS" --arch x86_64 --initdb \
       --keys-dir "$WORK/keys" --repositories-file "$WORK/repositories" \
       add --no-cache --no-scripts --force-non-repository \
       alpine-baselayout alpine-keys \
       "$PKGS"/musl-nommu-*.apk "$PKGS"/busybox-nommu-*.apk
   sudo chown -R "$(id -u):$(id -g)" "$ROOTFS"
   mkdir -p "$ROOTFS/etc/apk/keys"
   cp "$WORK/keys/"*.rsa.pub "$ROOTFS/etc/apk/keys/"
   cp "$WORK/repositories" "$ROOTFS/etc/apk/repositories"

The edge repositories move. For reproducible rebuilds, keep the downloaded
APKs, repository indexes/snapshot, manifest, keys, and hashes. Do not resolve
an incompatible dependency by substituting stock musl or BusyBox.

Package scripts were disabled deliberately. Create applet links with the
archive's uninstrumented host helper, while keeping their target inside the
guest filesystem::

   HOST_BUSYBOX="$WORK/artifacts/nommu-swmmu/tools/busybox-host"
   chmod +x "$HOST_BUSYBOX"
   "$HOST_BUSYBOX" --list-full > "$WORK/busybox-applets"
   while IFS= read -r applet; do
       mkdir -p "$ROOTFS/$(dirname "$applet")"
       if [ ! -e "$ROOTFS/$applet" ] && [ ! -L "$ROOTFS/$applet" ]; then
           ln -s /bin/busybox "$ROOTFS/$applet"
       fi
   done < "$WORK/busybox-applets"

Console and init
================

Create the initial device nodes, then a small BusyBox init configuration::

   mkdir -p "$ROOTFS"/{dev,proc,sys,tmp,run,etc/init.d}
   sudo mknod -m 600 "$ROOTFS/dev/console" c 5 1
   sudo mknod -m 666 "$ROOTFS/dev/null" c 1 3
   sudo chown "$(id -u):$(id -g)" "$ROOTFS/dev/console" "$ROOTFS/dev/null"
   cat > "$ROOTFS/etc/inittab" <<'EOF'
   ::sysinit:/etc/init.d/rcS
   tty0::askfirst:-/bin/sh
   ::ctrlaltdel:/sbin/reboot
   ::shutdown:/bin/umount -a -r
   EOF
   cat > "$ROOTFS/etc/init.d/rcS" <<'EOF'
   #!/bin/sh
   set -e
   export PATH=/sbin:/usr/sbin:/bin:/usr/bin
   /bin/busybox mount -t proc proc /proc
   /bin/busybox mount -t sysfs sysfs /sys
   /bin/busybox mount -t devtmpfs devtmpfs /dev
   /bin/busybox mkdir -p /dev/pts /dev/shm
   /bin/busybox mount -t devpts devpts /dev/pts
   /bin/busybox mount -t tmpfs -o mode=1777 tmpfs /tmp
   /bin/busybox mount -t tmpfs tmpfs /run
   /bin/busybox mount -t tmpfs -o mode=1777,nosuid,nodev tmpfs /dev/shm
   EOF
   chmod +x "$ROOTFS/etc/init.d/rcS"

Return to ``swmmu-quick-start.rst`` and pass this absolute ``ROOTFS`` directory
as ``rootflags`` with ``init=/sbin/init``. Press Enter for the console shell.
This is a local development console without a login prompt. Use
``poweroff -f`` inside the guest to finish.

For Python, add the release's ``python3-nommu``, ``libcrypto3``, and ``libssl3``
APKs using the same host APK command; resolve their other dependencies from
the matching repository. Install additional SWMMU programs from the same
profile. Module installation and networking are separate optional steps.
