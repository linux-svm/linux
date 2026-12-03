ifdef CONFIG_MMU
# SPDX-License-Identifier: GPL-2.0
#
# SVM on CONFIG_MMU (direction A).  The generic mm owns VMAs, page tables,
# fork and page CoW; mm/svm/nommu.c (the modified copy of mm/nommu.c) is gone.
#
# Built: what compiles against the generic mm today.
# Architecture-independent core: the page fault and uaccess by software walk,
# stack blocks and identity (VA == PA) mappings of read-only segments.
obj-y := svm-fault.o svm-uaccess.o svm-stack.o svm-identity.o
obj-$(CONFIG_SVM_HARDWARE_PROTECTION) += svm-hwprot.o

obj-y += svm-core.o svm-lazy-pa.o svm_pin.o svm-stats.o

# Deleted: the user-side stack-VA anchor (svm-anchor.c) -- user code no
# longer converts stack PAs to VAs.
#
# Deleted, replaced by the generic mm: region CoW (svm-cow*.c), the fork copy
# (svm-fork.c), the altstack PA runs and the signal-delivery window
# (svm-sigframe.c), demand reservation (svm-demand.c), the PA -> VA tree
# (svm-revmap.c), the L1/L2 arena (svm-pagetable.c), the RELRO/share/GOT
# registry (svm-registry.c), /proc/svm (svm-proc.c), the moved-range tuple
# tables (svm-moved.c) and the VMA-fed MPU region tree (svm-mpu-regions.c;
# the MPU now caches the page tables: arch/arm/mm/pmsa-v8-user.c).  They are
# on the branch yoshifumi/svm/tmp/2026-11-13_restructure-b.
else
# SPDX-License-Identifier: GPL-2.0-only
obj-y += pagetable.o reloc.o allocator.o
obj-$(CONFIG_SVM) += mapping.o protection.o registry.o pin.o cow_stats.o share.o relro.o
obj-$(CONFIG_SVM_PAGETABLE_KUNIT_TEST) += pagetable_test.o
obj-$(CONFIG_SVM_RELOC_KUNIT_TEST) += reloc_test.o
obj-$(CONFIG_SVM_ALLOCATOR_KUNIT_TEST) += allocator_test.o
endif
