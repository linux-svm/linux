# SPDX-License-Identifier: GPL-2.0-only
obj-y += pagetable.o reloc.o allocator.o
obj-$(CONFIG_SVM_USER_MAPPINGS) += mapping.o protection.o registry.o pin.o cow_stats.o share.o relro.o
obj-$(CONFIG_SVM_PAGETABLE_KUNIT_TEST) += pagetable_test.o
obj-$(CONFIG_SVM_RELOC_KUNIT_TEST) += reloc_test.o
obj-$(CONFIG_SVM_ALLOCATOR_KUNIT_TEST) += allocator_test.o
