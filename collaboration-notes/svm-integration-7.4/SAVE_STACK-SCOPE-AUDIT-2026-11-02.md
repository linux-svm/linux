# SAVE_STACK scope audit

SAVE_STACK is an experimental registration lane whose active publication and
inheritance protocol was unfinished in the donor. Current kernel refusal of
private-mm registry cloning when such a row is live is intentional. It must not
be replaced with ordinary PA_SLOT rewriting or numeric pointer discovery.

Evidence inspected:

- Donor `/tmp/svm-arm-buildroot-stage/linux/include/uapi/linux/svm_prctl.h`,
  donor HEAD `cc652baa0323b8b84401945d2b4411cea4a74c3a`,
  lines 225–245: module slot/generation cookies are stable through module
  lifetime; module retirement removes PA_SLOT rows, while SAVE_STACK rows are
  independently unregistered. It calls SAVE_STACK the **future** eight-byte
  `{cookie,value}` lane carrying `owner_tp`.
- Donor `mm/svm/svm-fork.c`, `svm_typed_rewrite_child_slots()` comment near
  line 495: “SAVE_STACK publication and active-depth semantics remain a later
  open item”; the implementation rewrites only PR_SVM_REG_PA_SLOT.
- Donor `svm_got_s2_address_is_typed()` and
  `svm_got_rewrite_child_slots()` exclude the complete SAVE_STACK interval
  from legacy S2 numeric scanning. Exclusion is not inheritance repair.
- Donor `mm/svm/svm-registry.c`, `svm_registry_register_typed()` around line
  1116: SAVE_STACK requires stride8/value_offset4, nonzero owner_tp, zero
  module cookie/base. It validates registration geometry, not live depth,
  payload schema, owner-task identity or context lifetime.
- Current `/tmp/svm-linux-stage/mm/svm/registry.c`,
  `svm_registry_add_typed()` and `svm_registry_clone()`: owner_tp is explicitly
  an opaque caller thread tag, not a kernel dereference. SAVE_STACK clone
  fails EOPNOTSUPP. Mapping/owner-VA invalidation removes geometric records.

Real runtime searches:

- `/home/tazaki/work/linux-private/repos/svm-private-uclibc-ng`,
  `51424967bf90a40839988333c9abc8a2c70bb244`: searched libc/misc/svm,
  libc/sysdeps/linux/arm, ldso/ldso/svm-relro.c and NPTL fork/create paths for
  SAVE_STACK/save_stack/owner_tp/PR_SVM and cookie producers. Loader/static
  startup issue module, PA_SLOT and explicit fork-entry declarations. No
  SAVE_STACK publication, live-depth producer or lifecycle consumer was found.
- `/home/tazaki/work/linux-private/repos/svm-private-gcc`,
  `f95d8fa83212a47092943cd421a01de6fb3cb1c1`: searched
  libgcc/config/arm, libgcc/generic-morestack.c/.h and generic-morestack-thread.c
  for SAVE_STACK/owner_tp/PR_SVM/cookie. No SAVE_STACK producer/consumer was
  found. Real __splitstack_getcontext/setcontext use a ten-word mixed-layout
  context, not eight-byte cookie/value pairs. Era2 morestack.S saves a GOT
  word in its frame record; that is not SAVE_STACK registration.
- The actual caller found is synthetic:
  repos/svm-private-svm-nommulinux/apps/package/svm-tests/src/
  got_slot_cookie_test.c, register_save_stack() near line612, pair fill near
  line1380 and call near line1392. It packs slot | (generation <<16), repeats
  module_b_pa as value, tags with __builtin_thread_pointer(), and checks that
  legacy scanning skips/preserves those pairs. This is no runtime depth or
  restoration contract.

Consequences:

- There is no defined way to identify live records, rebind owner_tp for the
  calling fork thread, handle other-thread or transferable contexts, or prove
  payload/module-cookie lifetime. The request cookie is deliberately zero;
  each synthetic payload carries its own packed module cookie. Inferring
  semantics from either row shape or owner_tp numeric value would invent ABI.
- Keep existing registration semantics and conditional refusal when an
  experimental SAVE_STACK row is live. This is a conditional unsupported
  feature, not an unfinished donor capability that must be recreated to claim
  compatibility for real runtime paths.
- An explicit producer/consumer protocol, active depth, owner identity,
  transfer policy, retirement rules, cookie-generation checks and typed
  context schemas are an **optional future feature**. No new ABI is proposed
  as mandatory integration work here.
- Real split-stack token transport, current/initial segment caches and actual
  libc fork-child callbacks are independent concrete follow-up work. Their
  repair does not imply SAVE_STACK support or enable private-mm fork/readiness.
