// SPDX-License-Identifier: GPL-2.0-only
/* Uninstrumented, single-thread test runtime following SVM's libc table walk. */

#define _GNU_SOURCE
#include <stddef.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <asm/unistd.h>
#include <asm/prctl.h>
#include <sys/mman.h>
#include <linux/sched.h>
#include <linux/svm_page_table.h>
#include <linux/svm_prctl.h>
#include "nommu_svm_user.h"

#define SVM_TEST_VA_BASE 0x1000000000UL
#define SVM_TEST_ALIAS_BASE (SVM_TEST_VA_BASE + SVM_PT_SPAN)
#define SVM_TEST_LIVE_CHILDREN 8
#define SVM_TEST_SHARE_RACE_ITERS 16
#define KSFT_SKIP 4

static struct {
	unsigned long reserved[5];
	unsigned long *root;
} fixture_tcb;
#define svm_root fixture_tcb.root

_Static_assert(sizeof(fixture_tcb) == 48, "fixture TCB note layout");

#ifndef SVM_TEST_COMMON_MM
#define SVM_TEST_COMMON_MM 0
#endif

static long raw_syscall(unsigned long nr, unsigned long a1, unsigned long a2,
			unsigned long a3, unsigned long a4, unsigned long a5,
			unsigned long a6)
{
	register unsigned long r10 __asm__("r10") = a4;
	register unsigned long r8 __asm__("r8") = a5;
	register unsigned long r9 __asm__("r9") = a6;

	__asm__ volatile("syscall" : "+a"(nr)
			 : "D"(a1), "S"(a2), "d"(a3), "r"(r10), "r"(r8),
			   "r"(r9) : "rcx", "r11", "memory");
	return nr;
}

#define PRINT(message) raw_syscall(__NR_write, 1, (unsigned long)(message), \
				 sizeof(message) - 1, 0, 0, 0)

#include "nommu_tap_time.h"

/* Match the SVM helper signature consumed by the GCC plugin. */
void *sv_virt2phys(const void *address, size_t size)
{
	unsigned long va = (unsigned long)address;
	unsigned long entry, *leaf;

	(void)size;
	if (va < SVM_TEST_VA_BASE || va - SVM_TEST_VA_BASE >= SVM_PT_SPAN ||
	    !svm_root)
		return (void *)address;
	entry = __atomic_load_n(&svm_root[(va >> SVM_PT_L1_SHIFT) &
					 SVM_PT_INDEX_MASK], __ATOMIC_ACQUIRE);
	if (!(entry & SVM_PT_VALID))
		return (void *)address;
	leaf = (unsigned long *)(entry & SVM_PT_ADDR_MASK);
	entry = __atomic_load_n(&leaf[(va >> SVM_PT_L2_SHIFT) &
				     SVM_PT_INDEX_MASK], __ATOMIC_RELAXED);
	if (!(entry & SVM_PT_VALID))
		return (void *)address;
	return (void *)((entry & SVM_PT_ADDR_MASK) | (va & ~SVM_PT_ADDR_MASK));
}

static int svm_test_shrink_mapping(int unmap_tail)
{
	unsigned long length = unmap_tail ? 12288 : 8192;
	unsigned long keep = length - 4096;
	long address, ret;
	int ok;

	address = raw_syscall(__NR_mmap, 0, length, PROT_READ | PROT_WRITE,
			      MAP_PRIVATE | MAP_ANONYMOUS, -1UL, 0);
	if (address < 0)
		return 0;
	svm_test_store((void *)address, 0x1234abcd);
	svm_test_store((void *)(address + keep - 4), 0x5678ef01);
	svm_test_store((void *)(address + keep), 0xdeadbeef);
	if (unmap_tail)
		ret = raw_syscall(__NR_munmap, address + keep, 4096, 0, 0, 0, 0);
	else
		ret = raw_syscall(__NR_mremap, address, length, keep, 0, 0, 0);
	if (ret != (unmap_tail ? 0 : address)) {
		raw_syscall(__NR_munmap, address, length, 0, 0, 0, 0);
		return 0;
	}
	ok = svm_test_load((void *)address) == 0x1234abcd &&
	     svm_test_load((void *)(address + keep - 4)) == 0x5678ef01 &&
	     sv_virt2phys((void *)(address + keep), 4) ==
					(void *)(address + keep);
	ret = raw_syscall(__NR_munmap, address, keep, 0, 0, 0, 0);
	return ok && !ret;
}

static int svm_test_partial_unmap(int interior)
{
	long address, hole, ret;
	int ok;

	address = raw_syscall(__NR_mmap, 0, 12288, PROT_READ | PROT_WRITE,
			      MAP_PRIVATE | MAP_ANONYMOUS, -1UL, 0);
	if (address < 0)
		return 0;
	svm_test_store((void *)address, 0x1234abcd);
	svm_test_store((void *)(address + 4096), 0x5678ef01);
	svm_test_store((void *)(address + 8192), 0x9abcdef0);
	hole = address + (interior ? 4096 : 0);
	ret = raw_syscall(__NR_munmap, hole, 4096, 0, 0, 0, 0);
	if (ret) {
		raw_syscall(__NR_munmap, address, 12288, 0, 0, 0, 0);
		return 0;
	}
	ok = sv_virt2phys((void *)hole, 4) == (void *)hole &&
	     svm_test_load((void *)(address + 8192)) == 0x9abcdef0;
	if (interior) {
		ok &= svm_test_load((void *)address) == 0x1234abcd;
		ret = raw_syscall(__NR_munmap, address, 4096, 0, 0, 0, 0);
		ok &= !ret;
		ret = raw_syscall(__NR_munmap, address + 8192, 4096, 0, 0, 0, 0);
	} else {
		ok &= svm_test_load((void *)(address + 4096)) == 0x5678ef01;
		ret = raw_syscall(__NR_munmap, address + 4096, 8192, 0, 0, 0, 0);
	}
	return ok && !ret;
}

static int svm_test_fixed_replace(void)
{
	unsigned long hint = SVM_TEST_VA_BASE + (12UL << 20);
	unsigned long flags = MAP_PRIVATE | MAP_ANONYMOUS;
	long address, replacement, ret;
	int ok;

	address = raw_syscall(__NR_mmap, hint, 12288, PROT_READ | PROT_WRITE,
			      flags | MAP_FIXED_NOREPLACE, -1UL, 0);
	if (address != (long)hint)
		return 0;
	svm_test_store((void *)address, 0x1234abcd);
	svm_test_store((void *)(address + 4096), 0xdeadbeef);
	svm_test_store((void *)(address + 8192), 0x5678ef01);
	replacement = raw_syscall(__NR_mmap, address + 4096, 4096,
				  PROT_READ | PROT_WRITE, flags | MAP_FIXED, -1UL, 0);
	if (replacement != address + 4096) {
		raw_syscall(__NR_munmap, address, 12288, 0, 0, 0, 0);
		return 0;
	}
	ok = svm_test_load((void *)address) == 0x1234abcd &&
	     !svm_test_load((void *)replacement) &&
	     svm_test_load((void *)(address + 8192)) == 0x5678ef01;
	svm_test_store((void *)replacement, 0xaabbccdd);
	ret = raw_syscall(__NR_mmap, replacement + 1, 4096,
			  PROT_READ | PROT_WRITE, flags | MAP_FIXED, -1UL, 0);
	ok &= ret == -EINVAL && svm_test_load((void *)replacement) == 0xaabbccdd;
	ret = raw_syscall(__NR_mmap, replacement, 4096, PROT_READ | PROT_WRITE,
			  flags | MAP_FIXED_NOREPLACE, -1UL, 0);
	ok &= ret == -EEXIST && svm_test_load((void *)replacement) == 0xaabbccdd;
	ret = raw_syscall(__NR_munmap, address, 12288, 0, 0, 0, 0);
	return ok && !ret;
}

static int svm_test_file_split(int replace)
{
	static const char path[] = "/svm-file-split";
	unsigned int page[1024], original = 0;
	long fd, address = -1, alias = -1, ret;
	unsigned int i, j;
	int readonly = replace == 2;
	int grown = 0, ok = 0;

	fd = raw_syscall(__NR_openat, -100UL, (unsigned long)path,
			 O_CREAT | O_TRUNC | O_RDWR, 0600, 0, 0);
	if (fd < 0)
		return 0;
	for (i = 0; i < 5; i++) {
		for (j = 0; j < 1024; j++)
			page[j] = 0x1000 + i;
		if (raw_syscall(__NR_write, fd, (unsigned long)page,
				4096, 0, 0, 0) != 4096)
			goto out;
	}
	address = raw_syscall(__NR_mmap, 0, 12288,
			      PROT_READ | (readonly ? 0 : PROT_WRITE),
			      MAP_PRIVATE, fd, 4096);
	if (address < 0)
		goto out;
	if (svm_test_load((void *)address) != 0x1001 ||
	    svm_test_load((void *)(address + 4096)) != 0x1002 ||
	    svm_test_load((void *)(address + 8192)) != 0x1003)
		goto out;
	if (readonly) {
		alias = raw_syscall(__NR_mmap, 0, 12288, PROT_READ,
				    MAP_PRIVATE, fd, 4096);
		if (alias < 0 || alias == address ||
		    svm_test_load((void *)alias) != 0x1001 ||
		    svm_test_load((void *)(alias + 8192)) != 0x1003)
			goto out;
	} else {
		svm_test_store((void *)address, 0xface1234);
		ret = raw_syscall(__NR_mremap, address, 12288, 8192, 0, 0, 0);
		if (ret != address || sv_virt2phys((void *)(address + 8192), 4) !=
						(void *)(address + 8192))
			goto out;
		ret = raw_syscall(__NR_mremap, address, 8192, 12288, 0, 0, 0);
		if (ret != address || svm_test_load((void *)(address + 8192)) != 0x1003)
			goto out;
	}
	/* The split VMAs must retain backing and file references after close. */
	raw_syscall(__NR_close, fd, 0, 0, 0, 0, 0);
	fd = -1;
	if (replace == 1) {
		ret = raw_syscall(__NR_mmap, address + 4096, 4096,
				  PROT_READ | PROT_WRITE,
				  MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1UL, 0);
		if (ret != address + 4096 || svm_test_load((void *)ret))
			goto out;
	} else {
		ret = raw_syscall(__NR_munmap, address + 4096, 4096, 0, 0, 0, 0);
		if (ret || sv_virt2phys((void *)(address + 4096), 4) !=
						(void *)(address + 4096))
			goto out;
	}
	if (svm_test_load((void *)address) != (readonly ? 0x1001U : 0xface1234U) ||
	    svm_test_load((void *)(address + 8192)) != 0x1003)
		goto out;
	if (!readonly) {
		/* Grow the split suffix using its file offset after close. */
		ret = raw_syscall(__NR_mremap, address + 8192, 4096, 8192, 0, 0, 0);
		grown = ret >= 0;
		if (ret != address + 8192 ||
		    svm_test_load((void *)ret) != 0x1003 ||
		    svm_test_load((void *)(ret + 4096)) != 0x1004 ||
		    svm_test_load((void *)address) != 0xface1234)
			goto out;
	}
	fd = raw_syscall(__NR_openat, -100UL, (unsigned long)path, O_RDONLY, 0, 0, 0);
	if (fd < 0)
		goto out;
	ret = raw_syscall(__NR_pread64, fd, (unsigned long)&original, 4, 4096, 0, 0);
	ok = ret == 4 && original == 0x1001;
out:
	if (address >= 0)
		ok &= !raw_syscall(__NR_munmap, address,
				  grown ? 16384 : 12288, 0, 0, 0, 0);
	if (alias >= 0) {
		if (ok)
			ok = svm_test_load((void *)alias) == 0x1001 &&
			     svm_test_load((void *)(alias + 4096)) == 0x1002 &&
			     svm_test_load((void *)(alias + 8192)) == 0x1003;
		ok &= !raw_syscall(__NR_munmap, alias, 12288, 0, 0, 0, 0);
	}
	if (fd >= 0)
		raw_syscall(__NR_close, fd, 0, 0, 0, 0, 0);
	raw_syscall(__NR_unlink, (unsigned long)path, 0, 0, 0, 0, 0);
	return ok;
}

static int svm_test_grow_backing(void)
{
	unsigned long hint = SVM_TEST_VA_BASE + (24UL << 20);
	unsigned long flags = MAP_PRIVATE | MAP_ANONYMOUS;
	long address, neighbor = -1, ret;
	unsigned long length = 8192;
	int ok = 0;

	address = raw_syscall(__NR_mmap, hint, length, PROT_READ | PROT_WRITE,
			      flags | MAP_FIXED_NOREPLACE, -1UL, 0);
	if (address != (long)hint)
		return 0;
	svm_test_store((void *)address, 0x1234abcd);
	svm_test_store((void *)(address + 8188), 0x5678ef01);
	ret = raw_syscall(__NR_mremap, address, length, 20480, 0, 0, 0);
	if (ret != address)
		goto out;
	length = 20480;
	if (svm_test_load((void *)address) != 0x1234abcd ||
	    svm_test_load((void *)(address + 8188)) != 0x5678ef01 ||
	    svm_test_load((void *)(address + 8192)) ||
	    svm_test_load((void *)(address + 20476)))
		goto out;
	neighbor = raw_syscall(__NR_mmap, address + length, 4096,
			       PROT_READ | PROT_WRITE,
			       flags | MAP_FIXED_NOREPLACE, -1UL, 0);
	if (neighbor != address + (long)length)
		goto out;
	svm_test_store((void *)neighbor, 0x9abcdef0);
	ret = raw_syscall(__NR_mremap, address, length, length + 4096, 0, 0, 0);
	if (ret != -ENOMEM || svm_test_load((void *)neighbor) != 0x9abcdef0)
		goto out;
	ret = raw_syscall(__NR_mremap, address, length, SVM_PT_SPAN + 4096, 0, 0, 0);
	ok = ret == -ENOMEM && svm_test_load((void *)address) == 0x1234abcd &&
	     svm_test_load((void *)(address + 8188)) == 0x5678ef01;
out:
	if (neighbor >= 0)
		raw_syscall(__NR_munmap, neighbor, 4096, 0, 0, 0, 0);
	ok &= !raw_syscall(__NR_munmap, address, length, 0, 0, 0, 0);
	return ok;
}

static int svm_test_file_move(void)
{
	static const char path[] = "/svm-file-move";
	unsigned long hint = SVM_TEST_VA_BASE + (48UL << 20);
	unsigned long flags = MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE;
	unsigned int page[1024], original;
	long fd, address = -1, target = -1, source, ret;
	unsigned int i, j;
	int moved = 0, grown = 0, ok = 0;

	fd = raw_syscall(__NR_openat, -100UL, (unsigned long)path,
			 O_CREAT | O_TRUNC | O_RDWR, 0600, 0, 0);
	if (fd < 0)
		return 0;
	for (i = 0; i < 6; i++) {
		for (j = 0; j < 1024; j++)
			page[j] = 0x1000 + i;
		if (raw_syscall(__NR_write, fd, (unsigned long)page, 4096, 0, 0, 0) != 4096)
			goto out;
	}
	address = raw_syscall(__NR_mmap, 0, 12288, PROT_READ | PROT_WRITE,
			      MAP_PRIVATE, fd, 4096);
	if (address < 0)
		goto out;
	/* Move a split suffix with a nonzero file/backing offset, after close. */
	ret = raw_syscall(__NR_munmap, address, 4096, 0, 0, 0, 0);
	if (ret)
		goto out;
	source = address + 4096;
	svm_test_store((void *)source, 0xface1234);
	raw_syscall(__NR_close, fd, 0, 0, 0, 0, 0);
	fd = -1;
	target = raw_syscall(__NR_mmap, hint, 12288, PROT_READ | PROT_WRITE,
			     flags, -1UL, 0);
	if (target != (long)hint)
		goto out;
	svm_test_store((void *)target, 0x12345678);
	svm_test_store((void *)(target + 4096), 0x5678abcd);
	svm_test_store((void *)(target + 8192), 0x9abcdef0);
	/* An overlapping fixed move must leave both mappings untouched. */
	ret = raw_syscall(__NR_mremap, source, 8192, 12288,
			  MREMAP_MAYMOVE | MREMAP_FIXED, source + 4096, 0);
	if (ret != -EINVAL || svm_test_load((void *)source) != 0xface1234 ||
	    svm_test_load((void *)target) != 0x12345678 ||
	    svm_test_load((void *)(target + 4096)) != 0x5678abcd ||
	    svm_test_load((void *)(target + 8192)) != 0x9abcdef0)
		goto out;
	ret = raw_syscall(__NR_mremap, source, 8192, 12288,
			  MREMAP_MAYMOVE | MREMAP_FIXED, target, 0);
	if (ret != target)
		goto out;
	moved = 1;
	if (sv_virt2phys((void *)source, 4) != (void *)source ||
	    svm_test_load((void *)target) != 0xface1234 ||
	    svm_test_load((void *)(target + 4096)) != 0x1003 ||
	    svm_test_load((void *)(target + 8192)) != 0x1004)
		goto out;
	ret = raw_syscall(__NR_mremap, target, 12288, 16384, 0, 0, 0);
	if (ret != target)
		goto out;
	grown = 1;
	if (svm_test_load((void *)target) != 0xface1234 ||
	    svm_test_load((void *)(target + 4096)) != 0x1003 ||
	    svm_test_load((void *)(target + 8192)) != 0x1004 ||
	    svm_test_load((void *)(target + 12288)) != 0x1005)
		goto out;
	fd = raw_syscall(__NR_openat, -100UL, (unsigned long)path, O_RDONLY, 0, 0, 0);
	if (fd < 0)
		goto out;
	ret = raw_syscall(__NR_pread64, fd, (unsigned long)&original, 4, 8192, 0, 0);
	ok = ret == 4 && original == 0x1002;
out:
	if (address >= 0 && !moved)
		ok &= !raw_syscall(__NR_munmap, address, 12288, 0, 0, 0, 0);
	if (target >= 0)
		ok &= !raw_syscall(__NR_munmap, target, grown ? 16384 : 12288,
				  0, 0, 0, 0);
	if (fd >= 0)
		raw_syscall(__NR_close, fd, 0, 0, 0, 0, 0);
	raw_syscall(__NR_unlink, (unsigned long)path, 0, 0, 0, 0, 0);
	return ok;
}

static int svm_test_executable_alias(void)
{
	long address, rx_address = -1, pid, ret;
	long (*function)(void);
	long (*rx_function)(void);
	int ok;

	address = raw_syscall(__NR_mmap, 0, 4096, PROT_READ | PROT_WRITE | PROT_EXEC,
			      MAP_PRIVATE | MAP_ANONYMOUS, -1UL, 0);
	if (address < 0)
		return 0;
	/* mov $getpid,%eax; syscall; ret */
	svm_test_store((void *)address, 0x000027b8);
	svm_test_store((void *)(address + 4), 0xc3050f00);
	function = sv_virt2phys((void *)address, 8);
	pid = raw_syscall(__NR_getpid, 0, 0, 0, 0, 0, 0);
	ok = (unsigned long)function == address + SVM_PT_SPAN;
	if (ok)
		ok = function() == pid && function() == pid;
	/* Preserve the syscall/call opcode to cover zpoline's invalid-number path. */
	svm_test_store((void *)(address + 1), ~0U);
	if (ok)
		ok = function() == -ENOSYS;
	rx_address = raw_syscall(__NR_mmap, 0, 4096, PROT_READ | PROT_WRITE,
				 MAP_PRIVATE | MAP_ANONYMOUS, -1UL, 0);
	if (rx_address < 0)
		ok = 0;
	if (ok) {
		/* endbr64; mov $42, %eax; ret */
		svm_test_store((void *)rx_address, 0xfa1e0ff3);
		svm_test_store((void *)(rx_address + 4), 0x00002ab8);
		svm_test_store((void *)(rx_address + 8), 0x0000c300);
		ret = raw_syscall(__NR_mprotect, rx_address, 4096,
				  PROT_READ | PROT_EXEC, 0, 0, 0);
		ok = !ret;
	}
	if (ok) {
		rx_function = sv_virt2phys((void *)rx_address, 12);
		ok = (unsigned long)rx_function == rx_address + SVM_PT_SPAN &&
			rx_function() == 42;
	}
	if (rx_address >= 0)
		ok &= !raw_syscall(__NR_munmap, rx_address, 4096, 0, 0, 0, 0);
	ret = raw_syscall(__NR_munmap, address, 4096, 0, 0, 0, 0);
	return ok && !ret;
}

static int svm_test_protection(void)
{
	long address, ret;
	int pipefd[2];
	unsigned int value = 0x12345678;
	int ok = 0;

	address = raw_syscall(__NR_mmap, 0, 12288, PROT_READ | PROT_WRITE,
			      MAP_PRIVATE | MAP_ANONYMOUS, -1UL, 0);
	if (address < 0)
		return 0;
	svm_test_store((void *)(address + 4096), value);
	ret = raw_syscall(__NR_pipe2, (unsigned long)pipefd, 0, 0, 0, 0, 0);
	if (ret)
		goto out;
	ret = raw_syscall(__NR_mprotect, address + 4096, 4096, PROT_READ, 0, 0, 0);
	if (ret)
		goto out_pipe;
	ret = raw_syscall(__NR_write, pipefd[1], (unsigned long)&value, 4, 0, 0, 0);
	if (ret != 4)
		goto out_pipe;
	ret = raw_syscall(__NR_read, pipefd[0], address + 4096, 4, 0, 0, 0);
	if (ret != -EFAULT || svm_test_load((void *)(address + 4096)) != value)
		goto out_pipe;
	ret = raw_syscall(__NR_mprotect, address + 4096, 4096, PROT_NONE, 0, 0, 0);
	if (ret)
		goto out_pipe;
	ret = raw_syscall(__NR_write, 1, address + 4096, 4, 0, 0, 0);
	if (ret != -EFAULT)
		goto out_pipe;
	ret = raw_syscall(__NR_mprotect, address + 4096, 4096, PROT_READ | PROT_WRITE, 0, 0, 0);
	if (ret || svm_test_load((void *)(address + 4096)) != value)
		goto out_pipe;
	svm_test_store((void *)address, value);
	svm_test_store((void *)(address + 8192), value);
	ret = raw_syscall(__NR_mprotect, address + 1, 4096, PROT_READ, 0, 0, 0);
	if (ret != -EINVAL)
		goto out_pipe;
	ret = raw_syscall(__NR_mprotect, address, 4096, 0x80, 0, 0, 0);
	if (ret != -EINVAL)
		goto out_pipe;
	ret = raw_syscall(__NR_mprotect, address, ~0UL, PROT_READ, 0, 0, 0);
	ok = ret == -ENOMEM;
out_pipe:
	raw_syscall(__NR_close, pipefd[0], 0, 0, 0, 0, 0);
	raw_syscall(__NR_close, pipefd[1], 0, 0, 0, 0, 0);
out:
	ret = raw_syscall(__NR_munmap, address, 12288, 0, 0, 0, 0);
	return ok && !ret;
}

static int svm_test_protection_fault(void)
{
	long address, pid, ret;
	int status = 0;
	int ok;

	address = raw_syscall(__NR_mmap, 0, 4096, PROT_READ | PROT_WRITE,
			      MAP_PRIVATE | MAP_ANONYMOUS, -1UL, 0);
	if (address < 0)
		return 0;
	svm_test_store((void *)address, 0x12345678);
	ret = raw_syscall(__NR_mprotect, address, 4096, PROT_READ, 0, 0, 0);
	if (ret)
		goto out;
	pid = raw_syscall(__NR_fork, 0, 0, 0, 0, 0, 0);
	if (!pid) {
		svm_test_store((void *)address, 0xdeadbeef);
		raw_syscall(__NR_exit, 1, 0, 0, 0, 0, 0);
		for (;;)
			;
	}
	if (pid < 0)
		goto out;
	ret = raw_syscall(__NR_wait4, pid, (unsigned long)&status, 0, 0, 0, 0);
	ok = ret == pid && (status & 0x7f) == 11 &&
	     svm_test_load((void *)address) == 0x12345678;
	ret = raw_syscall(__NR_mprotect, address, 4096, PROT_NONE, 0, 0, 0);
	if (ret)
		goto out;
	pid = raw_syscall(__NR_fork, 0, 0, 0, 0, 0, 0);
	if (!pid) {
		unsigned int value = svm_test_load((void *)address);

		raw_syscall(__NR_exit, value == 0x12345678, 0, 0, 0, 0, 0);
		for (;;)
			;
	}
	if (pid < 0)
		goto out;
	ret = raw_syscall(__NR_wait4, pid, (unsigned long)&status, 0, 0, 0, 0);
	ok &= ret == pid && (status & 0x7f) == 11;
	ret = raw_syscall(__NR_mprotect, address, 4096,
			  PROT_READ | PROT_WRITE, 0, 0, 0);
	ok &= !ret;
	ok &= svm_test_load((void *)address) == 0x12345678;
	ret = raw_syscall(__NR_munmap, address, 4096, 0, 0, 0, 0);
	return ok && !ret;
out:
	raw_syscall(__NR_munmap, address, 4096, 0, 0, 0, 0);
	return 0;
}

static int svm_test_private_protection(void)
{
	static const char path[] = "/svm-file-protect";
	unsigned int page[1024], original = 0;
	long fd, first = -1, second = -1, third = -1, ret;
	unsigned int i;
	int ok = 0;

	fd = raw_syscall(__NR_openat, -100UL, (unsigned long)path,
			 O_CREAT | O_TRUNC | O_RDWR, 0600, 0, 0);
	if (fd < 0)
		return 0;
	for (i = 0; i < 1024; i++)
		page[i] = 0x12345678;
	if (raw_syscall(__NR_write, fd, (unsigned long)page, 4096, 0, 0, 0) != 4096)
		goto out;
	first = raw_syscall(__NR_mmap, 0, 4096, PROT_READ, MAP_PRIVATE, fd, 0);
	second = raw_syscall(__NR_mmap, 0, 4096, PROT_READ, MAP_PRIVATE, fd, 0);
	if (first < 0 || second < 0)
		goto out;
	raw_syscall(__NR_close, fd, 0, 0, 0, 0, 0);
	fd = -1;
	ret = raw_syscall(__NR_mprotect, first, 4096, PROT_READ | PROT_WRITE, 0, 0, 0);
	if (ret || svm_test_load((void *)first) != 0x12345678)
		goto out;
	svm_test_store((void *)first, 0xaabbccdd);
	if (svm_test_load((void *)second) != 0x12345678)
		goto out;
	fd = raw_syscall(__NR_openat, -100UL, (unsigned long)path, O_RDONLY, 0, 0, 0);
	if (fd < 0)
		goto out;
	ret = raw_syscall(__NR_pread64, fd, (unsigned long)&original, 4, 0, 0, 0);
	if (ret != 4 || original != 0x12345678)
		goto out;
	third = raw_syscall(__NR_mmap, 0, 4096, PROT_READ, MAP_PRIVATE, fd, 0);
	ok = third >= 0 && svm_test_load((void *)third) == 0x12345678;
out:
	if (first >= 0)
		ok &= !raw_syscall(__NR_munmap, first, 4096, 0, 0, 0, 0);
	if (second >= 0)
		ok &= !raw_syscall(__NR_munmap, second, 4096, 0, 0, 0, 0);
	if (third >= 0)
		ok &= !raw_syscall(__NR_munmap, third, 4096, 0, 0, 0, 0);
	if (fd >= 0)
		raw_syscall(__NR_close, fd, 0, 0, 0, 0, 0);
	raw_syscall(__NR_unlink, (unsigned long)path, 0, 0, 0, 0, 0);
	return ok;
}

static int svm_test_move_mapping(void)
{
	unsigned long hint = SVM_TEST_VA_BASE + (32UL << 20);
	unsigned long flags = MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE;
	long address, neighbor = -1, moved = -1, reused = -1;
	int ok = 0;

	address = raw_syscall(__NR_mmap, hint, 8192, PROT_READ | PROT_WRITE,
			      flags, -1UL, 0);
	if (address != (long)hint)
		return 0;
	neighbor = raw_syscall(__NR_mmap, address + 8192, 4096,
			       PROT_READ | PROT_WRITE, flags, -1UL, 0);
	if (neighbor != address + 8192)
		goto out;
	svm_test_store((void *)address, 0x1234abcd);
	svm_test_store((void *)(address + 8188), 0x5678ef01);
	svm_test_store((void *)neighbor, 0x9abcdef0);
	moved = raw_syscall(__NR_mremap, address, 8192, 20480, MREMAP_MAYMOVE, 0, 0);
	if (moved < 0 || moved == address ||
	    svm_test_load((void *)moved) != 0x1234abcd ||
	    svm_test_load((void *)(moved + 8188)) != 0x5678ef01 ||
	    svm_test_load((void *)(moved + 8192)) ||
	    svm_test_load((void *)(moved + 20476)) ||
	    svm_test_load((void *)neighbor) != 0x9abcdef0 ||
	    sv_virt2phys((void *)address, 4) != (void *)address)
		goto out;
	reused = raw_syscall(__NR_mmap, address, 8192, PROT_READ | PROT_WRITE,
			     flags, -1UL, 0);
	ok = reused == address && !svm_test_load((void *)reused);
out:
	if (moved >= 0)
		raw_syscall(__NR_munmap, moved, 20480, 0, 0, 0, 0);
	else
		raw_syscall(__NR_munmap, address, 8192, 0, 0, 0, 0);
	if (neighbor >= 0)
		raw_syscall(__NR_munmap, neighbor, 4096, 0, 0, 0, 0);
	if (reused >= 0)
		raw_syscall(__NR_munmap, reused, 8192, 0, 0, 0, 0);
	return ok;
}

static int svm_test_fixed_move(void)
{
	unsigned long hint = SVM_TEST_VA_BASE + (40UL << 20);
	unsigned long flags = MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE;
	long source, target = -1, ret;
	int moved = 0, ok = 0;

	source = raw_syscall(__NR_mmap, hint, 4096, PROT_READ | PROT_WRITE,
			     flags, -1UL, 0);
	if (source != (long)hint)
		return 0;
	target = raw_syscall(__NR_mmap, hint + 16384, 16384,
			     PROT_READ | PROT_WRITE, flags, -1UL, 0);
	if (target != (long)(hint + 16384))
		goto out;
	svm_test_store((void *)source, 0x1234abcd);
	svm_test_store((void *)target, 0xface1234);
	svm_test_store((void *)(target + 12288), 0xbeef5678);
	ret = raw_syscall(__NR_mremap, source, 4096, 8192, MREMAP_FIXED,
			  target + 4096, 0);
	if (ret != -EINVAL)
		goto out;
	ret = raw_syscall(__NR_mremap, source, 4096, 8192,
			  MREMAP_MAYMOVE | MREMAP_FIXED, source, 0);
	if (ret != -EINVAL || svm_test_load((void *)source) != 0x1234abcd)
		goto out;
	ret = raw_syscall(__NR_mremap, source, 4096, 8192,
			  MREMAP_MAYMOVE | MREMAP_FIXED, target + 4096, 0);
	if (ret != target + 4096)
		goto out;
	moved = 1;
	ok = svm_test_load((void *)ret) == 0x1234abcd &&
	     !svm_test_load((void *)(ret + 4096)) &&
	     svm_test_load((void *)target) == 0xface1234 &&
	     svm_test_load((void *)(target + 12288)) == 0xbeef5678 &&
	     sv_virt2phys((void *)source, 4) == (void *)source;
	/* A fixed move may shrink into the adjacent occupied prefix. */
	if (ok) {
		ret = raw_syscall(__NR_mremap, target + 4096, 8192, 4096,
				  MREMAP_MAYMOVE | MREMAP_FIXED, target, 0);
		ok = ret == target && svm_test_load((void *)target) == 0x1234abcd &&
		     svm_test_load((void *)(target + 12288)) == 0xbeef5678 &&
		     sv_virt2phys((void *)(target + 4096), 4) == (void *)(target + 4096) &&
		     sv_virt2phys((void *)(target + 8192), 4) == (void *)(target + 8192);
	}
out:
	if (!moved)
		raw_syscall(__NR_munmap, source, 4096, 0, 0, 0, 0);
	if (target >= 0)
		raw_syscall(__NR_munmap, target, 16384, 0, 0, 0, 0);
	return ok;
}

static int svm_test_multi_unmap(void)
{
	unsigned long hint = SVM_TEST_VA_BASE + (8UL << 20);
	unsigned long flags = MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE;
	long first, second, ret;
	int ok;

	first = raw_syscall(__NR_mmap, hint, 12288, PROT_READ | PROT_WRITE,
			    flags, -1UL, 0);
	if (first != (long)hint)
		return 0;
	second = raw_syscall(__NR_mmap, hint + 16384, 12288, PROT_READ | PROT_WRITE,
			     flags, -1UL, 0);
	if (second != (long)(hint + 16384)) {
		raw_syscall(__NR_munmap, first, 12288, 0, 0, 0, 0);
		return 0;
	}
	svm_test_store((void *)first, 0x1234abcd);
	svm_test_store((void *)(second + 8192), 0x5678ef01);
	/* Split both boundaries, traversing the hole between the two VMAs. */
	ret = raw_syscall(__NR_munmap, hint + 4096, 20480, 0, 0, 0, 0);
	ok = !ret && svm_test_load((void *)first) == 0x1234abcd &&
	     svm_test_load((void *)(second + 8192)) == 0x5678ef01 &&
	     sv_virt2phys((void *)(first + 4096), 4) == (void *)(first + 4096) &&
	     sv_virt2phys((void *)second, 4) == (void *)second;
	if (!ret)
		ok &= !raw_syscall(__NR_munmap, hint + 4096, 20480, 0, 0, 0, 0);
	ret = raw_syscall(__NR_munmap, hint, 28672, 0, 0, 0, 0);
	return ok && !ret && sv_virt2phys((void *)first, 4) == (void *)first &&
		sv_virt2phys((void *)(second + 8192), 4) == (void *)(second + 8192);
}

static int svm_test_va_placement(void)
{
	unsigned long hint = SVM_TEST_VA_BASE + (4UL << 20);
	unsigned long flags = MAP_PRIVATE | MAP_ANONYMOUS;
	long address, occupied, ret;
	int ok;

	address = raw_syscall(__NR_mmap, hint + 123, 4096, PROT_READ | PROT_WRITE,
			      flags, -1UL, 0);
	if (address < 0)
		return 0;
	ok = address == (long)hint;
	svm_test_store((void *)address, 0x1234abcd);
	ret = raw_syscall(__NR_mmap, address, 4096, PROT_READ | PROT_WRITE,
			  flags | MAP_FIXED_NOREPLACE, -1UL, 0);
	ok &= ret == -EEXIST && svm_test_load((void *)address) == 0x1234abcd;
	if (ret >= 0)
		raw_syscall(__NR_munmap, ret, 4096, 0, 0, 0, 0);
	occupied = raw_syscall(__NR_mmap, address, 4096,
			       PROT_READ | PROT_WRITE, flags, -1UL, 0);
	ok &= occupied >= 0 && occupied != address &&
		svm_test_load((void *)address) == 0x1234abcd;
	if (occupied >= 0)
		ok &= !raw_syscall(__NR_munmap, occupied, 4096, 0, 0, 0, 0);
	ok &= !raw_syscall(__NR_munmap, address, 4096, 0, 0, 0, 0);
	address = raw_syscall(__NR_mmap, hint, 4096, PROT_READ | PROT_WRITE,
			      flags | MAP_FIXED | MAP_FIXED_NOREPLACE, -1UL, 0);
	if (address < 0)
		return 0;
	ok &= address == (long)hint;
	ret = raw_syscall(__NR_mmap, hint + 1, 4096, PROT_READ | PROT_WRITE,
			  flags | MAP_FIXED_NOREPLACE, -1UL, 0);
	ok &= ret == -EINVAL;
	ret = raw_syscall(__NR_mmap, SVM_TEST_VA_BASE + SVM_PT_SPAN, 4096,
			  PROT_READ | PROT_WRITE, flags | MAP_FIXED_NOREPLACE, -1UL, 0);
	ok &= ret == -ENOMEM;
	return ok && !raw_syscall(__NR_munmap, address, 4096, 0, 0, 0, 0);
}

static unsigned int fork_global;

static int svm_test_fork(unsigned int *native)
{
	unsigned int local = 0x12345678, child_value = 0, status = 0;
	unsigned int *memory;
	int request[2], reply[2];
	long pid;
	int ok;

	memory = (void *)raw_syscall(__NR_mmap, 0, 4096,
				    PROT_READ | PROT_WRITE,
				    MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	if ((long)memory < 0)
		return 0;
	if (raw_syscall(__NR_pipe2, (unsigned long)request, 0, 0, 0, 0, 0) ||
	    raw_syscall(__NR_pipe2, (unsigned long)reply, 0, 0, 0, 0, 0))
		return 0;
	svm_test_store(memory, 0x11223344);
	native[0] = 0x13572468;
	svm_test_store(native + 1024, 0x24681357);
	svm_test_store(&fork_global, 0x55667788);
	fixture_tcb.reserved[0] = 0xabcdef;
	pid = raw_syscall(__NR_fork, 0, 0, 0, 0, 0, 0);
	if (!pid) {
		ok = svm_test_load(memory) == 0x11223344 &&
			svm_test_load(native) == 0x13572468 &&
			native[0] == 0x13572468 &&
			svm_test_load(native + 1024) == 0x24681357 &&
			native[1024] == 0x24681357 &&
			svm_test_load(&fork_global) == 0x55667788 &&
			svm_test_load(&local) == 0x12345678 &&
			fixture_tcb.reserved[0] == 0xabcdef;
		svm_test_store(memory, 0x99887766);
		native[0] = 0xabcdef01;
		svm_test_store(native + 1024, 0xabcdef02);
		svm_test_store(&fork_global, 0x76543210);
		svm_test_store(&local, 0x10101010);
		fixture_tcb.reserved[0] = 0x987654;
		child_value = ok;
		if (raw_syscall(__NR_write, reply[1], (unsigned long)&child_value,
				4, 0, 0, 0) != 4 ||
		    raw_syscall(__NR_read, request[0], (unsigned long)&child_value,
				4, 0, 0, 0) != 4)
			ok = 0;
		ok &= svm_test_load(memory) == 0x99887766 &&
			svm_test_load(native) == 0xabcdef01 &&
			native[0] == 0xabcdef01 &&
			svm_test_load(native + 1024) == 0xabcdef02 &&
			native[1024] == 0xabcdef02 &&
			svm_test_load(&fork_global) == 0x76543210 &&
			svm_test_load(&local) == 0x10101010 &&
			fixture_tcb.reserved[0] == 0x987654;
		raw_syscall(__NR_exit, !ok, 0, 0, 0, 0, 0);
		__builtin_unreachable();
	}
	ok = pid > 0;
	if (ok) {
		ok = raw_syscall(__NR_read, reply[0], (unsigned long)&child_value,
				 4, 0, 0, 0) == 4 && child_value == 1 &&
			svm_test_load(memory) == 0x11223344 &&
			svm_test_load(native) == 0x13572468 &&
			native[0] == 0x13572468 &&
			svm_test_load(native + 1024) == 0x24681357 &&
			native[1024] == 0x24681357 &&
			svm_test_load(&fork_global) == 0x55667788 &&
			svm_test_load(&local) == 0x12345678 &&
			fixture_tcb.reserved[0] == 0xabcdef;
		svm_test_store(memory, 0x11111111);
		native[0] = 0x12340001;
		svm_test_store(native + 1024, 0x12340002);
		svm_test_store(&fork_global, 0x22222222);
		svm_test_store(&local, 0x33333333);
		fixture_tcb.reserved[0] = 0x44444444;
		ok &= raw_syscall(__NR_write, request[1], (unsigned long)&child_value,
				  4, 0, 0, 0) == 4;
		ok &= raw_syscall(__NR_wait4, pid, (unsigned long)&status,
				  0, 0, 0, 0) == pid && !status;
		ok &= svm_test_load(memory) == 0x11111111 &&
			svm_test_load(native) == 0x12340001 &&
			native[0] == 0x12340001 &&
			svm_test_load(native + 1024) == 0x12340002 &&
			native[1024] == 0x12340002 &&
			svm_test_load(&fork_global) == 0x22222222 &&
			svm_test_load(&local) == 0x33333333 &&
			fixture_tcb.reserved[0] == 0x44444444;
	}
	if (ok) {
		pid = raw_syscall(__NR_fork, 0, 0, 0, 0, 0, 0);
		if (!pid) {
			ok = native[0] == 0x12340001 &&
				svm_test_load(native + 1024) == 0x12340002 &&
				svm_test_load(memory) == 0x11111111;
			native[0] = 0xdead0001;
			svm_test_store(native + 1024, 0xdead0002);
			svm_test_store(memory, 0xdead0003);
			ok &= svm_test_load(native) == 0xdead0001 &&
				native[1024] == 0xdead0002 &&
				svm_test_load(memory) == 0xdead0003;
			raw_syscall(__NR_exit, !ok, 0, 0, 0, 0, 0);
			__builtin_unreachable();
		}
		ok = pid > 0 &&
			raw_syscall(__NR_wait4, pid, (unsigned long)&status,
				    0, 0, 0, 0) == pid && !status &&
			native[0] == 0x12340001 &&
			svm_test_load(native + 1024) == 0x12340002 &&
			svm_test_load(memory) == 0x11111111;
	}
	raw_syscall(__NR_close, request[0], 0, 0, 0, 0, 0);
	raw_syscall(__NR_close, request[1], 0, 0, 0, 0, 0);
	raw_syscall(__NR_close, reply[0], 0, 0, 0, 0, 0);
	raw_syscall(__NR_close, reply[1], 0, 0, 0, 0, 0);
	raw_syscall(__NR_munmap, (unsigned long)memory, 4096, 0, 0, 0, 0);
	return ok;
}

static int svm_test_shared_fork(void)
{
	unsigned int child_value = 0, status = 0;
	unsigned int *memory;
	int request[2], reply[2];
	long pid;
	int ok;

	memory = (void *)raw_syscall(__NR_mmap, 0, 12288,
				    PROT_READ | PROT_WRITE,
				    MAP_SHARED | MAP_ANONYMOUS, -1, 0);
	if ((long)memory < 0)
		return 0;
	if (raw_syscall(__NR_pipe2, (unsigned long)request, 0, 0, 0, 0, 0) ||
	    raw_syscall(__NR_pipe2, (unsigned long)reply, 0, 0, 0, 0, 0))
		return 0;
	svm_test_store(memory, 0x11223344);
	svm_test_store(memory + 1024, 0x55667788);
	svm_test_store(memory + 2048, 0x12345678);
	pid = raw_syscall(__NR_fork, 0, 0, 0, 0, 0, 0);
	if (!pid) {
		ok = svm_test_load(memory) == 0x11223344 &&
			svm_test_load(memory + 1024) == 0x55667788 &&
			svm_test_load(memory + 2048) == 0x12345678;
		svm_test_store(memory, 0x99887766);
		ok &= !raw_syscall(__NR_munmap, (unsigned long)(memory + 1024),
				   4096, 0, 0, 0, 0);
		svm_test_store(memory + 2048, 0x10101010);
		child_value = ok;
		if (raw_syscall(__NR_write, reply[1], (unsigned long)&child_value,
				4, 0, 0, 0) != 4 ||
		    raw_syscall(__NR_read, request[0], (unsigned long)&child_value,
				4, 0, 0, 0) != 4)
			ok = 0;
		ok &= svm_test_load(memory) == 0x11111111 &&
			svm_test_load(memory + 2048) == 0x33333333;
		raw_syscall(__NR_exit, !ok, 0, 0, 0, 0, 0);
		__builtin_unreachable();
	}
	ok = pid > 0;
	if (ok) {
		ok = raw_syscall(__NR_read, reply[0], (unsigned long)&child_value,
				 4, 0, 0, 0) == 4 && child_value == 1 &&
			svm_test_load(memory) == 0x99887766 &&
			svm_test_load(memory + 1024) == 0x55667788 &&
			svm_test_load(memory + 2048) == 0x10101010;
		svm_test_store(memory, 0x11111111);
		svm_test_store(memory + 1024, 0x22222222);
		svm_test_store(memory + 2048, 0x33333333);
		ok &= raw_syscall(__NR_write, request[1], (unsigned long)&child_value,
				  4, 0, 0, 0) == 4;
		ok &= raw_syscall(__NR_wait4, pid, (unsigned long)&status,
				  0, 0, 0, 0) == pid && !status;
		ok &= svm_test_load(memory) == 0x11111111 &&
			svm_test_load(memory + 1024) == 0x22222222 &&
			svm_test_load(memory + 2048) == 0x33333333;
	}
	raw_syscall(__NR_close, request[0], 0, 0, 0, 0, 0);
	raw_syscall(__NR_close, request[1], 0, 0, 0, 0, 0);
	raw_syscall(__NR_close, reply[0], 0, 0, 0, 0, 0);
	raw_syscall(__NR_close, reply[1], 0, 0, 0, 0, 0);
	raw_syscall(__NR_munmap, (unsigned long)memory, 12288, 0, 0, 0, 0);
	return ok;
}

static int svm_test_wait_child(long pid, unsigned int *status)
{
	return pid > 0 &&
	       raw_syscall(__NR_wait4, pid, (unsigned long)status,
			   0, 0, 0, 0) == pid && !*status;
}

/* Exercise the UML SHARE05 syscall through real user fork and clear. */
static int svm_test_share_helper(void)
{
	unsigned int *memory;
	unsigned long physical;
	unsigned int status = 0;
	long pid;
	int ok = 0;

	memory = (void *)raw_syscall(__NR_mmap, 0, 4096,
				    PROT_READ | PROT_WRITE,
				    MAP_PRIVATE | MAP_ANONYMOUS, -1UL, 0);
	if ((long)memory < 0)
		return 0;
	physical = (unsigned long)sv_virt2phys(memory, sizeof(*memory));
	if (physical == (unsigned long)memory)
		goto out;
	svm_test_store(memory, 0x11223344);
	if (raw_syscall(__NR_prctl, PR_SVM_SHARE_REGION,
			physical, physical + 4096, 0, 0, 0))
		goto out;
	if (raw_syscall(__NR_prctl, PR_SVM_SHARE_REGION,
			physical, physical + 4096, 0, 0, 0) != -EEXIST)
		goto clear;
	pid = raw_syscall(__NR_fork, 0, 0, 0, 0, 0, 0);
	if (!pid) {
		svm_test_store(memory, 0x55667788);
		raw_syscall(__NR_exit, 0, 0, 0, 0, 0, 0);
		__builtin_unreachable();
	}
	if (!svm_test_wait_child(pid, &status) ||
	    svm_test_load(memory) != 0x55667788)
		goto clear;
	if (raw_syscall(__NR_prctl, PR_SVM_SHARE_REGION, 0, 0, 0, 0, 0))
		goto out;
	pid = raw_syscall(__NR_fork, 0, 0, 0, 0, 0, 0);
	if (!pid) {
		svm_test_store(memory, 0xaabbccdd);
		raw_syscall(__NR_exit, 0, 0, 0, 0, 0, 0);
		__builtin_unreachable();
	}
	status = 0;
	ok = svm_test_wait_child(pid, &status) &&
	     svm_test_load(memory) == 0x55667788;
	goto out;
clear:
	raw_syscall(__NR_prctl, PR_SVM_SHARE_REGION, 0, 0, 0, 0, 0);
out:
	raw_syscall(__NR_munmap, (unsigned long)memory, 4096, 0, 0, 0, 0);
	return ok;
}

/* A partial unmap must revoke the registration before the next fork. */
static int svm_test_share_partial_unmap(void)
{
	unsigned int *memory, *tail;
	unsigned long physical;
	unsigned int status = 0;
	long pid;
	int ok = 0;

	memory = (void *)raw_syscall(__NR_mmap, 0, 12288,
				    PROT_READ | PROT_WRITE,
				    MAP_PRIVATE | MAP_ANONYMOUS, -1UL, 0);
	if ((long)memory < 0)
		return 0;
	tail = memory + 2048;
	physical = (unsigned long)sv_virt2phys(memory, sizeof(*memory));
	if (physical == (unsigned long)memory)
		goto out;
	svm_test_store(memory, 0x11223344);
	svm_test_store(tail, 0x55667788);
	if (raw_syscall(__NR_prctl, PR_SVM_SHARE_REGION,
			physical, physical + 12288, 0, 0, 0))
		goto out;
	if (raw_syscall(__NR_munmap, (unsigned long)(memory + 1024),
			4096, 0, 0, 0, 0))
		goto clear;
	pid = raw_syscall(__NR_fork, 0, 0, 0, 0, 0, 0);
	if (!pid) {
		svm_test_store(memory, 0xaabbccdd);
		svm_test_store(tail, 0x99887766);
		raw_syscall(__NR_exit, 0, 0, 0, 0, 0, 0);
		__builtin_unreachable();
	}
	ok = svm_test_wait_child(pid, &status) &&
	     svm_test_load(memory) == 0x11223344 &&
	     svm_test_load(tail) == 0x55667788 &&
	     sv_virt2phys(memory + 1024, sizeof(*memory)) == memory + 1024;
clear:
	raw_syscall(__NR_prctl, PR_SVM_SHARE_REGION, 0, 0, 0, 0, 0);
out:
	raw_syscall(__NR_munmap, (unsigned long)memory, 12288, 0, 0, 0, 0);
	return ok;
}

/* A rejected fixed move must preserve both VMAs and the share request. */
static int svm_test_share_move_failure(void)
{
	unsigned long hint = SVM_TEST_VA_BASE + (160UL << 20);
	unsigned int *source, *target;
	unsigned long physical;
	unsigned int status = 0;
	long pid, ret;
	int ok = 0;

	source = (void *)raw_syscall(__NR_mmap, 0, 4096,
				    PROT_READ | PROT_WRITE,
				    MAP_PRIVATE | MAP_ANONYMOUS, -1UL, 0);
	if ((long)source < 0)
		return 0;
	target = (void *)raw_syscall(__NR_mmap, hint, 4096,
				    PROT_READ | PROT_WRITE,
				    MAP_PRIVATE | MAP_ANONYMOUS |
				    MAP_FIXED_NOREPLACE, -1UL, 0);
	if ((unsigned long)target != hint)
		goto unmap_source;
	physical = (unsigned long)sv_virt2phys(source, sizeof(*source));
	if (physical == (unsigned long)source)
		goto out;
	svm_test_store(source, 0x11223344);
	svm_test_store(target, 0x55667788);
	if (raw_syscall(__NR_prctl, PR_SVM_SHARE_REGION,
			physical, physical + 4096, 0, 0, 0))
		goto out;
	ret = raw_syscall(__NR_mremap, (unsigned long)source, 4096, 4096,
			  MREMAP_MAYMOVE | MREMAP_FIXED,
			  (unsigned long)target, 0);
	if (ret != -EOPNOTSUPP ||
	    sv_virt2phys(source, sizeof(*source)) == source ||
	    sv_virt2phys(target, sizeof(*target)) == target ||
	    svm_test_load(source) != 0x11223344 ||
	    svm_test_load(target) != 0x55667788)
		goto clear;
	pid = raw_syscall(__NR_fork, 0, 0, 0, 0, 0, 0);
	if (!pid) {
		svm_test_store(source, 0xaabbccdd);
		svm_test_store(target, 0x99887766);
		raw_syscall(__NR_exit, 0, 0, 0, 0, 0, 0);
		__builtin_unreachable();
	}
	ok = svm_test_wait_child(pid, &status) &&
	     svm_test_load(source) == 0xaabbccdd &&
	     svm_test_load(target) == 0x55667788;
clear:
	raw_syscall(__NR_prctl, PR_SVM_SHARE_REGION, 0, 0, 0, 0, 0);
out:
	raw_syscall(__NR_munmap, (unsigned long)target, 4096, 0, 0, 0, 0);
unmap_source:
	raw_syscall(__NR_munmap, (unsigned long)source, 4096, 0, 0, 0, 0);
	return ok;
}

struct svm_share_race_ctx {
	int go[2], ready[2], done[2];
	unsigned long physical;
	int clear;
};

static int svm_test_share_race_worker(void *arg)
{
	struct svm_share_race_ctx *ctx = arg;
	long ret;
	char byte = 1;
	int i;

	raw_syscall(__NR_close, ctx->go[1], 0, 0, 0, 0, 0);
	raw_syscall(__NR_close, ctx->ready[0], 0, 0, 0, 0, 0);
	raw_syscall(__NR_close, ctx->done[0], 0, 0, 0, 0, 0);
	for (i = 0; i < SVM_TEST_SHARE_RACE_ITERS; i++) {
		if (raw_syscall(__NR_write, ctx->ready[1],
				(unsigned long)&byte, 1, 0, 0, 0) != 1 ||
		    raw_syscall(__NR_read, ctx->go[0],
				(unsigned long)&byte, 1, 0, 0, 0) != 1)
			return 1;
		ret = raw_syscall(__NR_prctl, PR_SVM_SHARE_REGION,
				  ctx->clear ? 0 : ctx->physical,
				  ctx->clear ? 0 : ctx->physical + 4096,
				  0, 0, 0);
		if (raw_syscall(__NR_write, ctx->done[1],
				(unsigned long)&ret, sizeof(ret), 0, 0, 0) !=
		    sizeof(ret))
			return 2;
	}
	return 0;
}

static int svm_test_share_race_read(int fd, void *buf, unsigned long size)
{
	struct pollfd pfd = { .fd = fd, .events = POLLIN };

	return raw_syscall(__NR_poll, (unsigned long)&pfd, 1, 5000,
			   0, 0, 0) == 1 && (pfd.revents & POLLIN) &&
	       raw_syscall(__NR_read, fd, (unsigned long)buf, size,
			   0, 0, 0) == (long)size;
}

/* An earlier child keeps its shared backing when the parent splits its VMA. */
static int svm_test_share_old_child_split(void)
{
	int go[2] = { -1, -1 }, done[2] = { -1, -1 };
	unsigned int *memory, *middle, *tail, status = 0;
	unsigned long physical;
	long old_child = -1, new_child;
	char byte = 1;
	int result, ok = 0;

	memory = (void *)raw_syscall(__NR_mmap, 0, 12288,
				    PROT_READ | PROT_WRITE,
				    MAP_PRIVATE | MAP_ANONYMOUS, -1UL, 0);
	if ((long)memory < 0)
		return 0;
	middle = memory + 1024;
	tail = memory + 2048;
	physical = (unsigned long)sv_virt2phys(memory, sizeof(*memory));
	if (physical == (unsigned long)memory ||
	    raw_syscall(__NR_pipe2, (unsigned long)go, 0, 0, 0, 0, 0) ||
	    raw_syscall(__NR_pipe2, (unsigned long)done, 0, 0, 0, 0, 0))
		goto out;
	svm_test_store(memory, 0x11111111);
	svm_test_store(middle, 0x22222222);
	svm_test_store(tail, 0x33333333);
	if (raw_syscall(__NR_prctl, PR_SVM_SHARE_REGION,
			physical, physical + 12288, 0, 0, 0))
		goto out;
	old_child = raw_syscall(__NR_fork, 0, 0, 0, 0, 0, 0);
	if (!old_child) {
		raw_syscall(__NR_close, go[1], 0, 0, 0, 0, 0);
		raw_syscall(__NR_close, done[0], 0, 0, 0, 0, 0);
		result = svm_test_share_race_read(go[0], &byte, 1) &&
			 svm_test_load(memory) == 0x44444444 &&
			 svm_test_load(middle) == 0x22222222 &&
			 svm_test_load(tail) == 0x55555555;
		if (result) {
			svm_test_store(memory, 0x66666666);
			svm_test_store(middle, 0x77777777);
			svm_test_store(tail, 0x88888888);
		}
		if (raw_syscall(__NR_write, done[1], (unsigned long)&result,
				4, 0, 0, 0) != 4 || !result)
			raw_syscall(__NR_exit, 1, 0, 0, 0, 0, 0);
		result = svm_test_share_race_read(go[0], &byte, 1) &&
			 svm_test_load(memory) == 0x66666666 &&
			 svm_test_load(middle) == 0x77777777 &&
			 svm_test_load(tail) == 0x88888888;
		raw_syscall(__NR_write, done[1], (unsigned long)&result,
			    4, 0, 0, 0);
		raw_syscall(__NR_exit, !result, 0, 0, 0, 0, 0);
		__builtin_unreachable();
	}
	if (old_child < 0)
		goto out;
	/* Keep the parent's copies until the forked reader has exited. */
	if (raw_syscall(__NR_munmap, (unsigned long)middle, 4096,
			0, 0, 0, 0))
		goto out;
	svm_test_store(memory, 0x44444444);
	svm_test_store(tail, 0x55555555);
	if (sv_virt2phys(middle, sizeof(*middle)) != middle ||
	    raw_syscall(__NR_write, go[1], (unsigned long)&byte,
			1, 0, 0, 0) != 1 ||
	    !svm_test_share_race_read(done[0], &result, sizeof(result)) ||
	    !result || svm_test_load(memory) != 0x66666666 ||
	    svm_test_load(tail) != 0x88888888)
		goto out;
	new_child = raw_syscall(__NR_fork, 0, 0, 0, 0, 0, 0);
	if (!new_child) {
		svm_test_store(memory, 0x99999999);
		svm_test_store(tail, 0xaaaaaaaa);
		raw_syscall(__NR_exit, 0, 0, 0, 0, 0, 0);
		__builtin_unreachable();
	}
	if (new_child < 0 || !svm_test_wait_child(new_child, &status) ||
	    svm_test_load(memory) != 0x66666666 ||
	    svm_test_load(tail) != 0x88888888 ||
	    raw_syscall(__NR_write, go[1], (unsigned long)&byte,
			1, 0, 0, 0) != 1 ||
	    !svm_test_share_race_read(done[0], &result, sizeof(result)) ||
	    !result)
		goto out;
	status = 0;
	ok = svm_test_wait_child(old_child, &status);
	old_child = -1;
out:
	if (go[1] >= 0)
		raw_syscall(__NR_close, go[1], 0, 0, 0, 0, 0);
	if (old_child > 0)
		raw_syscall(__NR_wait4, old_child, (unsigned long)&status,
			    0, 0, 0, 0);
	if (go[0] >= 0)
		raw_syscall(__NR_close, go[0], 0, 0, 0, 0, 0);
	if (done[0] >= 0)
		raw_syscall(__NR_close, done[0], 0, 0, 0, 0, 0);
	if (done[1] >= 0)
		raw_syscall(__NR_close, done[1], 0, 0, 0, 0, 0);
	raw_syscall(__NR_prctl, PR_SVM_SHARE_REGION, 0, 0, 0, 0, 0);
	raw_syscall(__NR_munmap, (unsigned long)memory, 12288, 0, 0, 0, 0);
	return ok;
}

/* T05 deferred: protected CLONE_VM/thread semantics are not in initial scope. */
static int __attribute__((unused)) svm_test_share_register_clear_fork(void)
{
	unsigned long source_hint = SVM_TEST_VA_BASE + (176UL << 20);
	struct svm_share_race_ctx ctx = {
		.go = { -1, -1 }, .ready = { -1, -1 },
		.done = { -1, -1 },
	};
	unsigned int *source = (void *)-1, *canary = (void *)-1;
	void *stack = (void *)-1, *native_stack;
	unsigned int old, updated, status = 0, observed;
	long worker = -1, child = -1, result;
	char byte;
	int i, j, ok = 0;

	source = (void *)raw_syscall(__NR_mmap, source_hint, 4096,
				    PROT_READ | PROT_WRITE,
				    MAP_PRIVATE | MAP_ANONYMOUS |
				    MAP_FIXED_NOREPLACE, -1UL, 0);
	if ((unsigned long)source != source_hint)
		return 0;
	canary = (void *)raw_syscall(__NR_mmap, 0, 4096,
				    PROT_READ | PROT_WRITE,
				    MAP_PRIVATE | MAP_ANONYMOUS, -1UL, 0);
	stack = (void *)raw_syscall(__NR_mmap, 0, 16384,
				   PROT_READ | PROT_WRITE,
				   MAP_PRIVATE | MAP_ANONYMOUS, -1UL, 0);
	if ((long)canary < 0 || (long)stack < 0 ||
	    raw_syscall(__NR_pipe2, (unsigned long)ctx.go, 0, 0, 0, 0, 0) ||
	    raw_syscall(__NR_pipe2, (unsigned long)ctx.ready, 0, 0, 0, 0, 0) ||
	    raw_syscall(__NR_pipe2, (unsigned long)ctx.done, 0, 0, 0, 0, 0))
		goto out;
	/* The assembly trampoline must write its frame through a native alias. */
	native_stack = sv_virt2phys((char *)stack + 16368, 16);
	if (native_stack == (char *)stack + 16368)
		goto out;
	worker = svm_test_clone_vm(CLONE_VM | SIGCHLD,
				   (char *)native_stack + 16,
				   svm_test_share_race_worker, &ctx);
	if (worker <= 0)
		goto out;
	raw_syscall(__NR_close, ctx.go[0], 0, 0, 0, 0, 0);
	raw_syscall(__NR_close, ctx.ready[1], 0, 0, 0, 0, 0);
	raw_syscall(__NR_close, ctx.done[1], 0, 0, 0, 0, 0);
	for (i = 0; i < SVM_TEST_SHARE_RACE_ITERS; i++) {
		ctx.clear = i & 1;
		if (raw_syscall(__NR_prctl, PR_SVM_SHARE_REGION,
				0, 0, 0, 0, 0))
			goto out;
		old = 0x11000000U + i;
		updated = 0x22000000U + i;
		svm_test_store(source, old);
		svm_test_store(canary, 0x33000000U + i);
		ctx.physical = (unsigned long)sv_virt2phys(source,
							  sizeof(*source));
		if (ctx.physical == (unsigned long)source ||
		    (ctx.clear && raw_syscall(__NR_prctl,
						PR_SVM_SHARE_REGION,
						ctx.physical,
						ctx.physical + 4096,
						0, 0, 0)))
			goto out;
		if (!svm_test_share_race_read(ctx.ready[0], &byte, 1) ||
		    raw_syscall(__NR_write, ctx.go[1],
				(unsigned long)&byte, 1, 0, 0, 0) != 1)
			goto out;
		child = raw_syscall(__NR_fork, 0, 0, 0, 0, 0, 0);
		if (!child) {
			svm_test_store(source, updated);
			svm_test_store(canary, 0x44000000U + i);
			raw_syscall(__NR_exit, 0, 0, 0, 0, 0, 0);
			__builtin_unreachable();
		}
		if (child < 0 ||
		    !svm_test_share_race_read(ctx.done[0], &result,
						     sizeof(result)))
			goto out;
		status = 0;
		if (!svm_test_wait_child(child, &status))
			goto out;
		child = -1;
		observed = svm_test_load(source);
		if ((ctx.clear ? result != 0 :
		     result != 0 && result != -EOPNOTSUPP) ||
		    (result == -EOPNOTSUPP && observed != old) ||
		    (observed != old && observed != updated) ||
		    svm_test_load(canary) != 0x33000000U + i)
			goto out;
	}
	status = 0;
	ok = svm_test_wait_child(worker, &status);
	worker = -1;
out:
	raw_syscall(__NR_close, ctx.go[1], 0, 0, 0, 0, 0);
	if (child > 0)
		raw_syscall(__NR_wait4, child, (unsigned long)&status,
			    0, 0, 0, 0);
	if (worker > 0)
		raw_syscall(__NR_wait4, worker, (unsigned long)&status,
			    0, 0, 0, 0);
	raw_syscall(__NR_prctl, PR_SVM_SHARE_REGION, 0, 0, 0, 0, 0);
	for (j = 0; j < 2; j++) {
		if (ctx.go[j] >= 0)
			raw_syscall(__NR_close, ctx.go[j], 0, 0, 0, 0, 0);
		if (ctx.ready[j] >= 0)
			raw_syscall(__NR_close, ctx.ready[j], 0, 0, 0, 0, 0);
		if (ctx.done[j] >= 0)
			raw_syscall(__NR_close, ctx.done[j], 0, 0, 0, 0, 0);
	}
	if ((long)stack >= 0)
		raw_syscall(__NR_munmap, (unsigned long)stack, 16384,
			    0, 0, 0, 0);
	if ((long)canary >= 0)
		raw_syscall(__NR_munmap, (unsigned long)canary, 4096,
			    0, 0, 0, 0);
	raw_syscall(__NR_munmap, (unsigned long)source, 4096,
		    0, 0, 0, 0);
	return ok;
}

static int svm_test_repeated_fork(void)
{
	unsigned int *memory;
	unsigned int status;
	long pid;
	int i, ok = 1;

	memory = (void *)raw_syscall(__NR_mmap, 0, 4096,
				    PROT_READ | PROT_WRITE,
				    MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	if ((long)memory < 0)
		return 0;
	svm_test_store(memory, 0x12345678);
	for (i = 0; i < 8; i++) {
		pid = raw_syscall(__NR_fork, 0, 0, 0, 0, 0, 0);
		if (!pid) {
			unsigned int *child_memory;
			int child_ok = svm_test_load(memory) == 0x12345678;

			svm_test_store(memory, 0x87654321);
			child_memory = (void *)raw_syscall(__NR_mmap, 0, 4096,
							PROT_READ | PROT_WRITE,
							MAP_PRIVATE | MAP_ANONYMOUS,
							-1, 0);
			if ((long)child_memory < 0) {
				child_ok = 0;
			} else {
				svm_test_store(child_memory, (unsigned int)i);
				child_ok &= svm_test_load(child_memory) ==
					(unsigned int)i;
				child_ok &= !raw_syscall(__NR_munmap,
						(unsigned long)child_memory, 4096,
						0, 0, 0, 0);
			}
			child_ok &= svm_test_load(memory) == 0x87654321;
			raw_syscall(__NR_exit, !child_ok, 0, 0, 0, 0, 0);
			__builtin_unreachable();
		}
		if (pid < 0) {
			ok = 0;
			break;
		}
		status = 0;
		if (raw_syscall(__NR_wait4, pid, (unsigned long)&status,
				0, 0, 0, 0) != pid || status ||
		    svm_test_load(memory) != 0x12345678) {
			ok = 0;
			break;
		}
	}
	ok &= !raw_syscall(__NR_munmap, (unsigned long)memory, 4096,
				 0, 0, 0, 0);
	return ok;
}

static int svm_test_exit_cleanup_churn(void)
{
	long inherited;
	int ok = 1;
	int i, j;

	inherited = raw_syscall(__NR_mmap, 0, 4096, PROT_READ | PROT_WRITE,
				MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	if (inherited < 0)
		return 0;
	svm_test_store((void *)inherited, 41);
	for (i = 0; i < 32; i++) {
		unsigned int status = 0;
		long pid = raw_syscall(__NR_fork, 0, 0, 0, 0, 0, 0);

		if (pid < 0) {
			ok = 0;
			break;
		}
		if (!pid) {
			if (svm_test_load((void *)inherited) != 41)
				goto child_fail;
			svm_test_store((void *)inherited, 42);
			for (j = 0; j < 16; j++) {
				long address = raw_syscall(__NR_mmap, 0, 4096,
						PROT_READ | PROT_WRITE,
						MAP_PRIVATE | MAP_ANONYMOUS,
						-1, 0);

				if (address < 0)
					goto child_fail;
				svm_test_store((void *)address, j + 1);
				if (!(j & 1)) {
					if (raw_syscall(__NR_mremap, address,
							4096, 8192, 0, 0, 0) != address ||
					    raw_syscall(__NR_mremap, address,
							8192, 4096, 0, 0, 0) != address)
						goto child_fail;
				}
				if (svm_test_load((void *)address) != (unsigned int)j + 1)
					goto child_fail;
			}
			if (svm_test_load((void *)inherited) != 42)
				goto child_fail;
			/* exit_mmap must reclaim all 16 mappings without munmap. */
			raw_syscall(__NR_exit, 0, 0, 0, 0, 0, 0);
			__builtin_unreachable();
child_fail:
			raw_syscall(__NR_exit, 1, 0, 0, 0, 0, 0);
			__builtin_unreachable();
		}
		if (raw_syscall(__NR_wait4, pid, (unsigned long)&status,
				0, 0, 0, 0) != pid || status ||
		    svm_test_load((void *)inherited) != 41) {
			ok = 0;
			break;
		}
	}
	return !raw_syscall(__NR_munmap, inherited, 4096, 0, 0, 0, 0) && ok;
}

static int svm_test_child_remap(void)
{
	unsigned long hint = SVM_TEST_VA_BASE + (52UL << 20);
	unsigned long flags = MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE;
	unsigned int status = 0;
	long address, neighbor, pid;
	int ok;

	address = raw_syscall(__NR_mmap, hint, 8192, PROT_READ | PROT_WRITE,
			      flags, -1UL, 0);
	if (address != (long)hint)
		return 0;
	neighbor = raw_syscall(__NR_mmap, hint + 8192, 4096,
			       PROT_READ | PROT_WRITE, flags, -1UL, 0);
	if (neighbor != address + 8192) {
		raw_syscall(__NR_munmap, address, 8192, 0, 0, 0, 0);
		return 0;
	}
	svm_test_store((void *)address, 0x10203040);
	svm_test_store((void *)(address + 8188), 0x50607080);
	svm_test_store((void *)neighbor, 0x90abcdef);
	pid = raw_syscall(__NR_fork, 0, 0, 0, 0, 0, 0);
	if (!pid) {
		long moved = raw_syscall(__NR_mremap, address, 8192, 16384,
					       MREMAP_MAYMOVE, 0, 0);
		int child_ok = moved >= 0 && moved != address;

		if (child_ok) {
			child_ok = svm_test_load((void *)moved) == 0x10203040 &&
				svm_test_load((void *)(moved + 8188)) == 0x50607080 &&
				!svm_test_load((void *)(moved + 8192)) &&
				sv_virt2phys((void *)address, 4) == (void *)address &&
				svm_test_load((void *)neighbor) == 0x90abcdef;
			svm_test_store((void *)moved, 0xdeadbeef);
			child_ok &= !raw_syscall(__NR_munmap, moved, 16384,
						       0, 0, 0, 0);
		}
		raw_syscall(__NR_exit, !child_ok, 0, 0, 0, 0, 0);
		__builtin_unreachable();
	}
	ok = pid > 0 &&
		raw_syscall(__NR_wait4, pid, (unsigned long)&status,
			    0, 0, 0, 0) == pid && !status &&
		svm_test_load((void *)address) == 0x10203040 &&
		svm_test_load((void *)(address + 8188)) == 0x50607080 &&
		svm_test_load((void *)neighbor) == 0x90abcdef;
	ok &= !raw_syscall(__NR_munmap, address, 8192, 0, 0, 0, 0);
	ok &= !raw_syscall(__NR_munmap, neighbor, 4096, 0, 0, 0, 0);
	return ok;
}

static int svm_test_private_file_fork(void)
{
	static const char path[] = "/svm-file-fork";
	unsigned int initial = 0x11223344, original = 0, status = 0;
	long fd, address = -1, pid;
	int ok = 0;

	fd = raw_syscall(__NR_openat, -100UL, (unsigned long)path,
			 O_CREAT | O_TRUNC | O_RDWR, 0600, 0, 0);
	if (fd < 0)
		return 0;
	if (raw_syscall(__NR_write, fd, (unsigned long)&initial, 4,
			0, 0, 0) != 4)
		goto out;
	address = raw_syscall(__NR_mmap, 0, 4096, PROT_READ | PROT_WRITE,
			      MAP_PRIVATE, fd, 0);
	if (address < 0)
		goto out;
	pid = raw_syscall(__NR_fork, 0, 0, 0, 0, 0, 0);
	if (!pid) {
		int child_ok = svm_test_load((void *)address) == initial;

		svm_test_store((void *)address, 0x55667788);
		child_ok &= svm_test_load((void *)address) == 0x55667788;
		raw_syscall(__NR_exit, !child_ok, 0, 0, 0, 0, 0);
		__builtin_unreachable();
	}
	ok = pid > 0 &&
		raw_syscall(__NR_wait4, pid, (unsigned long)&status,
			    0, 0, 0, 0) == pid && !status &&
		svm_test_load((void *)address) == initial &&
		raw_syscall(__NR_pread64, fd, (unsigned long)&original, 4,
			    0, 0, 0) == 4 && original == initial;
out:
	if (address >= 0)
		ok &= !raw_syscall(__NR_munmap, address, 4096, 0, 0, 0, 0);
	raw_syscall(__NR_close, fd, 0, 0, 0, 0, 0);
	raw_syscall(__NR_unlink, (unsigned long)path, 0, 0, 0, 0, 0);
	return ok;
}

static int svm_test_child_unmap(void)
{
	unsigned long hint = SVM_TEST_VA_BASE + (56UL << 20);
	unsigned long flags = MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE;
	unsigned int status = 0;
	long address, pid;
	int ok;

	address = raw_syscall(__NR_mmap, hint, 12288, PROT_READ | PROT_WRITE,
			      flags, -1UL, 0);
	if (address != (long)hint)
		return 0;
	svm_test_store((void *)address, 0x10203040);
	svm_test_store((void *)(address + 4096), 0x50607080);
	svm_test_store((void *)(address + 8192), 0x90abcdef);
	pid = raw_syscall(__NR_fork, 0, 0, 0, 0, 0, 0);
	if (!pid) {
		long replacement;
		int child_ok = !raw_syscall(__NR_munmap, address + 4096,
						  4096, 0, 0, 0, 0);

		child_ok &= sv_virt2phys((void *)(address + 4096), 4) ==
						(void *)(address + 4096);
		child_ok &= svm_test_load((void *)address) == 0x10203040 &&
			svm_test_load((void *)(address + 8192)) == 0x90abcdef;
		replacement = raw_syscall(__NR_mmap, address + 4096, 4096,
					  PROT_READ | PROT_WRITE, flags, -1UL, 0);
		child_ok &= replacement == address + 4096;
		if (replacement == address + 4096) {
			child_ok &= !svm_test_load((void *)replacement);
			svm_test_store((void *)replacement, 0xaabbccdd);
		}
		child_ok &= svm_test_load((void *)address) == 0x10203040 &&
			svm_test_load((void *)(address + 8192)) == 0x90abcdef;
		raw_syscall(__NR_exit, !child_ok, 0, 0, 0, 0, 0);
		__builtin_unreachable();
	}
	ok = pid > 0 &&
		raw_syscall(__NR_wait4, pid, (unsigned long)&status,
			    0, 0, 0, 0) == pid && !status &&
		svm_test_load((void *)address) == 0x10203040 &&
		svm_test_load((void *)(address + 4096)) == 0x50607080 &&
		svm_test_load((void *)(address + 8192)) == 0x90abcdef;
	ok &= !raw_syscall(__NR_munmap, address, 12288, 0, 0, 0, 0);
	return ok;
}

static int svm_test_shared_file_fork(void)
{
	static const char directory[] = "/svm-shared-ramfs";
	static const char path[] = "/svm-shared-ramfs/file";
	static const char filesystem[] = "ramfs";
	unsigned int initial = 0x11223344, observed = 0, status = 0;
	long fd = -1, address = -1, pid;
	int ok = 0;

	if (raw_syscall(__NR_mkdir, (unsigned long)directory, 0700,
			0, 0, 0, 0) &&
	    raw_syscall(__NR_access, (unsigned long)directory, 0,
			0, 0, 0, 0))
		return 0;
	if (raw_syscall(__NR_mount, (unsigned long)filesystem,
			(unsigned long)directory, (unsigned long)filesystem,
			0, 0, 0))
		return 0;
	fd = raw_syscall(__NR_openat, -100UL, (unsigned long)path,
			 O_CREAT | O_TRUNC | O_RDWR, 0600, 0, 0);
	if (fd < 0)
		goto out;
	if (raw_syscall(__NR_write, fd, (unsigned long)&initial, 4,
			0, 0, 0) != 4)
		goto out;
	address = raw_syscall(__NR_mmap, 0, 4096, PROT_READ | PROT_WRITE,
			      MAP_SHARED, fd, 0);
	if (address < 0 || svm_test_load((void *)address) != initial)
		goto out;
	pid = raw_syscall(__NR_fork, 0, 0, 0, 0, 0, 0);
	if (!pid) {
		int child_ok = svm_test_load((void *)address) == initial;

		svm_test_store((void *)address, 0x55667788);
		child_ok &= svm_test_load((void *)address) == 0x55667788;
		raw_syscall(__NR_exit, !child_ok, 0, 0, 0, 0, 0);
		__builtin_unreachable();
	}
	ok = pid > 0 &&
		raw_syscall(__NR_wait4, pid, (unsigned long)&status,
			    0, 0, 0, 0) == pid && !status &&
		svm_test_load((void *)address) == 0x55667788 &&
		raw_syscall(__NR_pread64, fd, (unsigned long)&observed, 4,
			    0, 0, 0) == 4 && observed == 0x55667788;
out:
	if (address >= 0)
		ok &= !raw_syscall(__NR_munmap, address, 4096, 0, 0, 0, 0);
	if (fd >= 0)
		raw_syscall(__NR_close, fd, 0, 0, 0, 0, 0);
	raw_syscall(__NR_unlink, (unsigned long)path, 0, 0, 0, 0, 0);
	ok &= !raw_syscall(__NR_umount2, (unsigned long)directory, 0,
			   0, 0, 0, 0);
	raw_syscall(__NR_rmdir, (unsigned long)directory, 0, 0, 0, 0, 0);
	return ok;
}

static int svm_test_head_trim_fork(void)
{
	unsigned int status = 0;
	long address, pid;
	int ok;

	address = raw_syscall(__NR_mmap, 0, 12288, PROT_READ | PROT_WRITE,
			      MAP_PRIVATE | MAP_ANONYMOUS, -1UL, 0);
	if (address < 0)
		return 0;
	svm_test_store((void *)address, 0x10203040);
	svm_test_store((void *)(address + 4096), 0x50607080);
	svm_test_store((void *)(address + 8192), 0x90abcdef);
	if (raw_syscall(__NR_munmap, address, 4096, 0, 0, 0, 0))
		return 0;
	pid = raw_syscall(__NR_fork, 0, 0, 0, 0, 0, 0);
	if (!pid) {
		int child_ok = sv_virt2phys((void *)address, 4) ==
						(void *)address &&
			svm_test_load((void *)(address + 4096)) == 0x50607080 &&
			svm_test_load((void *)(address + 8192)) == 0x90abcdef;

		svm_test_store((void *)(address + 4096), 0xaabbccdd);
		child_ok &= !raw_syscall(__NR_munmap, address + 8192,
						   4096, 0, 0, 0, 0) &&
			svm_test_load((void *)(address + 4096)) == 0xaabbccdd;
		raw_syscall(__NR_exit, !child_ok, 0, 0, 0, 0, 0);
		__builtin_unreachable();
	}
	ok = pid > 0 &&
		raw_syscall(__NR_wait4, pid, (unsigned long)&status,
			    0, 0, 0, 0) == pid && !status &&
		sv_virt2phys((void *)address, 4) == (void *)address &&
		svm_test_load((void *)(address + 4096)) == 0x50607080 &&
		svm_test_load((void *)(address + 8192)) == 0x90abcdef;
	ok &= !raw_syscall(__NR_munmap, address + 4096, 8192, 0, 0, 0, 0);
	return ok;
}

static int svm_test_concurrent_children(void)
{
	unsigned int *memory;
	unsigned int status = 0;
	long pids[SVM_TEST_LIVE_CHILDREN] = {0};
	int ready[2], release[2];
	unsigned int signal = 1;
	int i, ok = 1;

	memory = (void *)raw_syscall(__NR_mmap, 0, 4096,
				    PROT_READ | PROT_WRITE,
				    MAP_PRIVATE | MAP_ANONYMOUS, -1UL, 0);
	if ((long)memory < 0)
		return 0;
	if (raw_syscall(__NR_pipe2, (unsigned long)ready, 0, 0, 0, 0, 0) ||
	    raw_syscall(__NR_pipe2, (unsigned long)release, 0, 0, 0, 0, 0))
		return 0;
	svm_test_store(memory, 0x11223344);
	for (i = 0; i < SVM_TEST_LIVE_CHILDREN; i++) {
		pids[i] = raw_syscall(__NR_fork, 0, 0, 0, 0, 0, 0);
		if (!pids[i]) {
			unsigned int child_value = 0x55667788 + i;
			int child_ok;

			svm_test_store(memory, child_value);
			child_ok = raw_syscall(__NR_write, ready[1],
					       (unsigned long)&child_value,
					       4, 0, 0, 0) == 4 &&
				raw_syscall(__NR_read, release[0],
					    (unsigned long)&signal,
					    4, 0, 0, 0) == 4 &&
				svm_test_load(memory) == child_value;
			raw_syscall(__NR_exit, !child_ok, 0, 0, 0, 0, 0);
			__builtin_unreachable();
		}
		if (pids[i] < 0) {
			ok = 0;
			break;
		}
	}
	if (ok)
		for (i = 0; i < SVM_TEST_LIVE_CHILDREN; i++)
			ok &= raw_syscall(__NR_read, ready[0],
					       (unsigned long)&signal,
					       4, 0, 0, 0) == 4;
	ok &= svm_test_load(memory) == 0x11223344;
	for (i = 0; i < SVM_TEST_LIVE_CHILDREN; i++)
		if (pids[i] > 0)
			raw_syscall(__NR_write, release[1],
				    (unsigned long)&signal,
				    4, 0, 0, 0);
	for (i = 0; i < SVM_TEST_LIVE_CHILDREN; i++)
		if (pids[i] > 0)
			ok &= raw_syscall(__NR_wait4, pids[i],
						(unsigned long)&status,
						0, 0, 0, 0) == pids[i] && !status;
	ok &= svm_test_load(memory) == 0x11223344;
	raw_syscall(__NR_close, ready[0], 0, 0, 0, 0, 0);
	raw_syscall(__NR_close, ready[1], 0, 0, 0, 0, 0);
	raw_syscall(__NR_close, release[0], 0, 0, 0, 0, 0);
	raw_syscall(__NR_close, release[1], 0, 0, 0, 0, 0);
	ok &= !raw_syscall(__NR_munmap, (unsigned long)memory, 4096,
				  0, 0, 0, 0);
	return ok;
}

static int svm_test_fixed_move_oom(void)
{
	unsigned long hint = SVM_TEST_VA_BASE + (128UL << 20);
	unsigned long flags = MAP_PRIVATE | MAP_ANONYMOUS;
	long source, target, ret;
	int ok;

	source = raw_syscall(__NR_mmap, 0, 4096, PROT_READ | PROT_WRITE,
			     flags, -1UL, 0);
	if (source < 0)
		return 0;
	target = raw_syscall(__NR_mmap, hint, 4096, PROT_READ | PROT_WRITE,
			     flags | MAP_FIXED_NOREPLACE, -1UL, 0);
	if (target != (long)hint) {
		raw_syscall(__NR_munmap, source, 4096, 0, 0, 0, 0);
		return 0;
	}
	svm_test_store((void *)source, 0x11223344);
	svm_test_store((void *)target, 0x55667788);
	/* Common MM has no contiguous backing limit. Check the SAS aperture. */
	ret = raw_syscall(__NR_mremap, source, 4096,
			  SVM_TEST_COMMON_MM ? SVM_PT_SPAN : 768UL << 20,
			  MREMAP_MAYMOVE | MREMAP_FIXED, target, 0);
	ok = ret == -ENOMEM &&
		svm_test_load((void *)source) == 0x11223344 &&
		sv_virt2phys((void *)target, 4) != (void *)target;
	if (ok)
		ok = svm_test_load((void *)target) == 0x55667788;
	ok &= !raw_syscall(__NR_munmap, source, 4096, 0, 0, 0, 0);
	ok &= !raw_syscall(__NR_munmap, target, 4096, 0, 0, 0, 0);
	return ok;
}

static int svm_test_nonexact_mremap(void)
{
	long address, ret;
	int ok;

	address = raw_syscall(__NR_mmap, 0, 8192, PROT_READ | PROT_WRITE,
			      MAP_PRIVATE | MAP_ANONYMOUS, -1UL, 0);
	if (address < 0)
		return 0;
	svm_test_store((void *)address, 0x12345678);
	svm_test_store((void *)(address + 4096), 0x87654321);
	ret = raw_syscall(__NR_mremap, address, 4096, 4096, 0, 0, 0);
	ok = ret == (SVM_TEST_COMMON_MM ? address : -EINVAL) &&
	     svm_test_load((void *)address) == 0x12345678 &&
	     svm_test_load((void *)(address + 4096)) == 0x87654321;
	ok &= !raw_syscall(__NR_munmap, address, 8192, 0, 0, 0, 0);
	return ok;
}

static int svm_test_expand_tail_unmap(void)
{
	long address, ret;
	int ok;

	address = raw_syscall(__NR_mmap, 0, 4096, PROT_READ | PROT_WRITE,
			      MAP_PRIVATE | MAP_ANONYMOUS, -1UL, 0);
	if (address < 0)
		return 0;
	svm_test_store((void *)address, 0x12345678);
	ret = raw_syscall(__NR_mremap, address, 4096, 12288, 0, 0, 0);
	if (ret != address) {
		raw_syscall(__NR_munmap, ret < 0 ? address : ret,
			    ret < 0 ? 4096 : 12288, 0, 0, 0, 0);
		return 0;
	}
	svm_test_store((void *)(address + 8192), 0x87654321);
	ok = !raw_syscall(__NR_munmap, address + 4096, 8192, 0, 0, 0, 0) &&
	     svm_test_load((void *)address) == 0x12345678 &&
	     sv_virt2phys((void *)(address + 8192), 4) ==
					(void *)(address + 8192);
	ok &= !raw_syscall(__NR_munmap, address, 4096, 0, 0, 0, 0);
	return ok;
}

static long svm_test_time_write(unsigned long address)
{
	return raw_syscall(__NR_gettimeofday, address, 0, 0, 0, 0, 0);
}

static int svm_test_protect_grow(void)
{
	unsigned long hint = SVM_TEST_VA_BASE + (96UL << 20);
	unsigned long flags = MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE;
	long address, ordinary = -1;
	int ok = 0;

	address = raw_syscall(__NR_mmap, hint, 12288, PROT_READ | PROT_WRITE,
			      flags | MAP_GROWSDOWN, -1UL, 0);
	if (address != (long)hint)
		return 0;
	svm_test_store((void *)address, 0x12345678);
	svm_test_store((void *)(address + 4096), 0x87654321);
	if (raw_syscall(__NR_mprotect, address + 4096, 4096,
			PROT_READ | PROT_GROWSDOWN, 0, 0, 0))
		goto out;
	ok = svm_test_time_write(address) == -EFAULT &&
		svm_test_time_write(address + 4096) == -EFAULT &&
		!svm_test_time_write(address + 8192) &&
		svm_test_load((void *)address) == 0x12345678 &&
		svm_test_load((void *)(address + 4096)) == 0x87654321;
	ok &= raw_syscall(__NR_mprotect, address, 8192,
			 PROT_READ | PROT_WRITE, 0, 0, 0) == 0;
	ok &= !svm_test_time_write(address) &&
		!svm_test_time_write(address + 4096);
	ok &= raw_syscall(__NR_mprotect, address, 4096,
			 PROT_READ | PROT_GROWSDOWN | PROT_GROWSUP, 0, 0, 0) == -EINVAL;
	ok &= raw_syscall(__NR_mprotect, address, 4096,
			 PROT_READ | PROT_GROWSUP, 0, 0, 0) == -EINVAL;
	ok &= raw_syscall(__NR_mprotect, address + 12288, 4096,
			 PROT_READ | PROT_GROWSDOWN, 0, 0, 0) == -ENOMEM;
	ordinary = raw_syscall(__NR_mmap, hint + 65536, 4096,
			       PROT_READ | PROT_WRITE, flags, -1UL, 0);
	if (ordinary != (long)(hint + 65536)) {
		ok = 0;
		goto out;
	}
	ok &= raw_syscall(__NR_mprotect, ordinary, 4096,
			 PROT_READ | PROT_GROWSDOWN, 0, 0, 0) == -EINVAL;
	ok &= !svm_test_time_write(ordinary);
out:
	if (ordinary >= 0)
		raw_syscall(__NR_munmap, ordinary, 4096, 0, 0, 0, 0);
	raw_syscall(__NR_munmap, address, 12288, 0, 0, 0, 0);
	return ok;
}

int svm_test_main(void)
{
	long long start_ns;
	long address, ret;
	unsigned long bootstrap_pointer;
	unsigned long reverse = 0;
	unsigned int value;
	int atomic_ok;
	int shrink_ok, tail_ok, head_ok, interior_ok, placement_ok;
	int multi_ok;
	int fixed_ok;
	int reverse_ok, write_ok, read_ok = 0, zero_ok = 1;
	int pipefd[2];

	PRINT("TAP version 13\n");
	ret = raw_syscall(__NR_prctl, PR_GET_SVM_L1_TABLE,
			  (unsigned long)&svm_root, 0, 0, 0, 0);
	if (ret == -EINVAL) {
		PRINT("1..0 # SKIP SVM root helper is unavailable\n");
		return KSFT_SKIP;
	}
	if (ret || !svm_root) {
		PRINT("1..1\nnot ok 1 SVM root helper failed\n");
		return 1;
	}
	PRINT("1..47\n");
	start_ns = tap_clock_ns();
	address = raw_syscall(__NR_mmap, 0, 8192, PROT_NONE,
			      MAP_PRIVATE | MAP_ANONYMOUS, -1UL, 0);
	if ((unsigned long)address < SVM_TEST_ALIAS_BASE ||
	    (unsigned long)address - SVM_TEST_ALIAS_BASE >= SVM_PT_SPAN ||
	    (unsigned long)&value < SVM_TEST_ALIAS_BASE ||
	    (unsigned long)raw_syscall < SVM_TEST_ALIAS_BASE) {
		TAP_RESULT(start_ns, "not ok", 1, "ELF, stack and bootstrap mmap must use data aliases\n");
		return 1;
	}
	bootstrap_pointer = address;
	TAP_RESULT(start_ns, "ok", 1, "ELF, stack and bootstrap mmap use physical aliases\n");
	ret = raw_syscall(__NR_arch_prctl, ARCH_SET_FS,
			  (unsigned long)&fixture_tcb, 0, 0, 0, 0);
	if (ret)
		return 1;
	ret = raw_syscall(__NR_prctl, PR_SVM_INSTALL_L1_TLS, 48, 0, 0, 0, 0);
	if (ret != -EINVAL) {
		TAP_RESULT(start_ns, "not ok", 2, "invalid TLS root offset rejected\n");
		return 1;
	}
	address = raw_syscall(__NR_mmap, 0, 4096, PROT_READ | PROT_WRITE,
			      MAP_PRIVATE | MAP_ANONYMOUS, -1UL, 0);
	if ((unsigned long)address < SVM_TEST_ALIAS_BASE ||
	    (unsigned long)address - SVM_TEST_ALIAS_BASE >= SVM_PT_SPAN) {
		TAP_RESULT(start_ns, "not ok", 2, "failed installation enabled SVM mmap\n");
		return 1;
	}
	raw_syscall(__NR_munmap, address, 4096, 0, 0, 0, 0);
	TAP_RESULT(start_ns, "ok", 2, "invalid TLS root offset keeps bootstrap mmap physical\n");
	svm_root = NULL;
	ret = raw_syscall(__NR_prctl, PR_SVM_INSTALL_L1_TLS,
			  offsetof(__typeof__(fixture_tcb), root), 0, 0, 0, 0);
	if (ret || !svm_root) {
		TAP_RESULT(start_ns, "not ok", 3, "TLS root installation failed\n");
		return 1;
	}
	ret = raw_syscall(__NR_prctl, PR_SVM_PHYS2VIRT, bootstrap_pointer, 4,
			  (unsigned long)&reverse, 0, 0);
	if (ret != -ENOENT) {
		TAP_RESULT(start_ns, "not ok", 3, "bootstrap alias lost native pointer identity\n");
		return 1;
	}
	ret = raw_syscall(__NR_mprotect, bootstrap_pointer, 8192,
			  PROT_READ | PROT_WRITE, 0, 0, 0);
	if (ret) {
		TAP_RESULT(start_ns, "not ok", 3, "native alias mprotect upgrade failed\n");
		return 1;
	}
	svm_test_store((void *)bootstrap_pointer, 0x1234abcd);
	if (svm_test_load((void *)bootstrap_pointer) != 0x1234abcd) {
		TAP_RESULT(start_ns, "not ok", 3, "native alias plugin access failed after upgrade\n");
		return 1;
	}
	TAP_RESULT(start_ns, "ok", 3, "native PROT_NONE alias upgrades to readable/writable access\n");
	ret = raw_syscall(__NR_execve, 0x211b, 0, 0, 0, 0, 0);
	if (ret != -EFAULT) {
		TAP_RESULT(start_ns, "not ok", 4, "invalid native exec pointer rejected\n");
		return 1;
	}
	TAP_RESULT(start_ns, "ok", 4, "invalid native exec pointer returns EFAULT\n");

	address = raw_syscall(__NR_mmap, 0, 4096, PROT_READ | PROT_WRITE,
			      MAP_PRIVATE | MAP_ANONYMOUS, -1UL, 0);
	if (address < 0 || (unsigned long)address < SVM_TEST_VA_BASE ||
	    (unsigned long)address - SVM_TEST_VA_BASE >= SVM_PT_SPAN) {
		TAP_RESULT(start_ns, "not ok", 5, "SVM mmap returned no virtual address\n");
		PRINT("not ok 6 SVM reverse lookup unavailable\n");
		PRINT("not ok 7 SVM write buffer unavailable\n");
		PRINT("not ok 8 SVM read buffer unavailable\n");
		PRINT("not ok 9 aggregate zeroing unavailable\n");
		PRINT("not ok 10 SVM munmap unavailable\n");
		PRINT("not ok 11 SVM mremap shrink unavailable\n");
		PRINT("not ok 12 SVM tail munmap unavailable\n");
		PRINT("not ok 13 SVM head munmap unavailable\n");
		PRINT("not ok 14 SVM interior munmap unavailable\n");
		return 1;
	}
	svm_test_store((void *)address, 0x5a17c0deU);
	value = svm_test_load((void *)address);
	atomic_ok = svm_test_atomics((void *)(address + 128));
	if (value == 0x5a17c0deU && atomic_ok)
		TAP_RESULT(start_ns, "ok", 5, "plugin scalar and atomic accesses use the SVM table\n");
	else
		TAP_RESULT(start_ns, "not ok", 5, "plugin scalar or atomic access returned wrong data\n");
	ret = raw_syscall(__NR_prctl, PR_SVM_PHYS2VIRT,
		(unsigned long)sv_virt2phys((void *)address, sizeof(value)),
		sizeof(value), (unsigned long)&reverse, 0, 0);
	reverse_ok = !ret && reverse == (unsigned long)address;
	if (reverse_ok)
		TAP_RESULT(start_ns, "ok", 6, "SVM reverse lookup returns the virtual address\n");
	else
		TAP_RESULT(start_ns, "not ok", 6, "SVM reverse lookup returned wrong address\n");
	svm_test_store((void *)address, 0x0a782023U); /* TAP comment: "# x\n" */
	ret = raw_syscall(__NR_write, 1, address, 4, 0, 0, 0);
	write_ok = ret == 4;
	if (write_ok)
		TAP_RESULT(start_ns, "ok", 7, "syscall write reads an SVM VA buffer\n");
	else
		TAP_RESULT(start_ns, "not ok", 7, "syscall write rejected an SVM VA buffer\n");
	ret = raw_syscall(__NR_pipe2, (unsigned long)pipefd, 0, 0, 0, 0, 0);
	if (!ret) {
		ret = raw_syscall(__NR_write, pipefd[1], (unsigned long)"ABCD",
				  4, 0, 0, 0);
		if (ret == 4) {
			ret = raw_syscall(__NR_read, pipefd[0], address, 4, 0, 0, 0);
			read_ok = ret == 4 &&
				svm_test_load((void *)address) == 0x44434241U;
		}
		raw_syscall(__NR_close, pipefd[0], 0, 0, 0, 0, 0);
		raw_syscall(__NR_close, pipefd[1], 0, 0, 0, 0, 0);
	}
	if (read_ok)
		TAP_RESULT(start_ns, "ok", 8, "syscall read writes an SVM VA buffer\n");
	else
		TAP_RESULT(start_ns, "not ok", 8, "syscall read rejected an SVM VA buffer\n");
	{
		unsigned char *physical = sv_virt2phys((void *)(address + 64), 40);
		unsigned int i;

		for (i = 0; i < 40; i++)
			physical[i] = 0xa5;
		svm_test_zero_record((void *)(address + 64));
		for (i = 0; i < 40; i++)
			if (physical[i])
				zero_ok = 0;
	}
	if (zero_ok)
		TAP_RESULT(start_ns, "ok", 9, "plugin translates aggregate zeroing\n");
	else
		TAP_RESULT(start_ns, "not ok", 9, "aggregate zeroing left nonzero data\n");
	ret = raw_syscall(__NR_munmap, address, 4096, 0, 0, 0, 0);
	if (!ret)
		TAP_RESULT(start_ns, "ok", 10, "SVM munmap accepts the virtual address\n");
	else
		TAP_RESULT(start_ns, "not ok", 10, "SVM munmap rejected the virtual address\n");
	shrink_ok = svm_test_shrink_mapping(0);
	if (shrink_ok)
		TAP_RESULT(start_ns, "ok", 11, "mremap shrink preserves prefix and revokes tail\n");
	else
		TAP_RESULT(start_ns, "not ok", 11, "mremap shrink failed prefix or tail check\n");
	tail_ok = svm_test_shrink_mapping(1);
	if (tail_ok)
		TAP_RESULT(start_ns, "ok", 12, "partial munmap preserves prefix and revokes tail\n");
	else
		TAP_RESULT(start_ns, "not ok", 12, "partial munmap failed prefix or tail check\n");
	head_ok = svm_test_partial_unmap(0);
	if (head_ok)
		TAP_RESULT(start_ns, "ok", 13, "head munmap preserves suffix and revokes prefix\n");
	else
		TAP_RESULT(start_ns, "not ok", 13, "head munmap failed suffix or prefix check\n");
	interior_ok = svm_test_partial_unmap(1);
	if (interior_ok)
		TAP_RESULT(start_ns, "ok", 14, "interior munmap splits VMA and preserves both sides\n");
	else
		TAP_RESULT(start_ns, "not ok", 14, "interior munmap failed split or survivor check\n");
	placement_ok = svm_test_va_placement();
	if (placement_ok)
		TAP_RESULT(start_ns, "ok", 15, "free and occupied VA hints preserve mappings and errno\n");
	else
		TAP_RESULT(start_ns, "not ok", 15, "VA placement or collision handling failed\n");
	multi_ok = svm_test_multi_unmap();
	if (multi_ok)
		TAP_RESULT(start_ns, "ok", 16, "range munmap splits both boundaries and crosses VMA holes\n");
	else
		TAP_RESULT(start_ns, "not ok", 16, "range munmap failed survivors or hole handling\n");
	fixed_ok = svm_test_fixed_replace();
	if (fixed_ok)
		TAP_RESULT(start_ns, "ok", 17, "MAP_FIXED replaces the middle and preserves both survivors\n");
	else
		TAP_RESULT(start_ns, "not ok", 17, "MAP_FIXED replacement or rejection damaged data\n");
	if (svm_test_file_split(0)) {
		TAP_RESULT(start_ns, "ok", 18, "file munmap preserves offsets, backing and private data\n");
	} else {
		TAP_RESULT(start_ns, "not ok", 18, "file munmap lost offsets, backing or private data\n");
		fixed_ok = 0;
	}
	if (svm_test_file_split(1)) {
		TAP_RESULT(start_ns, "ok", 19, "file MAP_FIXED preserves offsets, backing and private data\n");
	} else {
		TAP_RESULT(start_ns, "not ok", 19, "file MAP_FIXED lost offsets, backing or private data\n");
		fixed_ok = 0;
	}
	if (svm_test_file_split(2)) {
		TAP_RESULT(start_ns, "ok", 20, "file split and unmap preserve another mapping of shared backing\n");
	} else {
		TAP_RESULT(start_ns, "not ok", 20, "file split or unmap damaged shared backing\n");
		fixed_ok = 0;
	}
	if (svm_test_grow_backing()) {
		TAP_RESULT(start_ns, "ok", 21, "mremap replaces backing and preserves data on growth failures\n");
	} else {
		TAP_RESULT(start_ns, "not ok", 21, "mremap backing growth or failure handling damaged data\n");
		fixed_ok = 0;
	}
	if (svm_test_move_mapping()) {
		TAP_RESULT(start_ns, "ok", 22, "mremap maymove preserves data, neighbor and reuses old VA\n");
	} else {
		TAP_RESULT(start_ns, "not ok", 22, "mremap maymove lost data, neighbor or old VA\n");
		fixed_ok = 0;
	}
	if (svm_test_fixed_move()) {
		TAP_RESULT(start_ns, "ok", 23, "mremap fixed moves into a split destination and rejects overlap\n");
	} else {
		TAP_RESULT(start_ns, "not ok", 23, "mremap fixed lost data or accepted invalid overlap\n");
		fixed_ok = 0;
	}
	if (svm_test_file_move()) {
		TAP_RESULT(start_ns, "ok", 24, "file mremap grows backing and retains private data\n");
	} else {
		TAP_RESULT(start_ns, "not ok", 24, "file mremap lost file data or private changes\n");
		fixed_ok = 0;
	}
	if (svm_test_executable_alias()) {
		TAP_RESULT(start_ns, "ok", 25,
			   "executable SVM alias gains RX after mprotect\n");
	} else {
		TAP_RESULT(start_ns, "not ok", 25, "executable alias syscall or mprotect failed\n");
		fixed_ok = 0;
	}
	if (svm_test_protection()) {
		TAP_RESULT(start_ns, "ok", 26, "partial mprotect preserves data, neighbors and access rights\n");
	} else {
		TAP_RESULT(start_ns, "not ok", 26, "mprotect lost data, neighbors or syscall access rights\n");
		fixed_ok = 0;
	}
	if (svm_test_private_protection()) {
		TAP_RESULT(start_ns, "ok", 27, "write protection upgrade isolates private file backing\n");
	} else {
		TAP_RESULT(start_ns, "not ok", 27, "private protection upgrade modified shared backing\n");
		fixed_ok = 0;
	}
	if (svm_test_fork((void *)bootstrap_pointer)) {
		TAP_RESULT(start_ns, "ok", 28, "fork isolates native alias, heap, ELF globals, stack and TLS\n");
	} else {
		TAP_RESULT(start_ns, "not ok", 28, "fork native alias or SVM private backing failed\n");
		fixed_ok = 0;
	}
	raw_syscall(__NR_munmap, bootstrap_pointer, 8192, 0, 0, 0, 0);
	if (svm_test_shared_fork()) {
		TAP_RESULT(start_ns, "ok", 29, "shared anonymous fork retains backing across partial unmap\n");
	} else {
		TAP_RESULT(start_ns, "not ok", 29, "shared anonymous fork lost data or backing ownership\n");
		fixed_ok = 0;
	}
	if (svm_test_protect_grow()) {
		TAP_RESULT(start_ns, "ok", 30, "mprotect grow flags honor VMA direction and range boundaries\n");
	} else {
		TAP_RESULT(start_ns, "not ok", 30, "mprotect grow flags lost permissions or range boundaries\n");
		fixed_ok = 0;
	}
	if (svm_test_repeated_fork()) {
		TAP_RESULT(start_ns, "ok", 31, "repeated fork isolates private mappings and child lifetime\n");
	} else {
		TAP_RESULT(start_ns, "not ok", 31, "repeated fork lost private mapping or child cleanup\n");
		fixed_ok = 0;
	}
	if (svm_test_child_remap()) {
		TAP_RESULT(start_ns, "ok", 32, "child mremap preserves the parent's private mapping\n");
	} else {
		TAP_RESULT(start_ns, "not ok", 32, "child mremap changed the parent's private mapping\n");
		fixed_ok = 0;
	}
	if (svm_test_private_file_fork()) {
		TAP_RESULT(start_ns, "ok", 33, "private file fork isolates child writes from parent and file\n");
	} else {
		TAP_RESULT(start_ns, "not ok", 33, "private file fork changed parent or file backing\n");
		fixed_ok = 0;
	}
	if (svm_test_child_unmap()) {
		TAP_RESULT(start_ns, "ok", 34, "child unmap and reuse preserve the parent's middle page\n");
	} else {
		TAP_RESULT(start_ns, "not ok", 34, "child unmap or reuse changed the parent's middle page\n");
		fixed_ok = 0;
	}
	if (svm_test_shared_file_fork()) {
		TAP_RESULT(start_ns, "ok", 35, "shared file fork publishes child writes to parent and file\n");
	} else {
		TAP_RESULT(start_ns, "not ok", 35, "shared file fork lost the backing update\n");
		fixed_ok = 0;
	}
	if (svm_test_head_trim_fork()) {
		TAP_RESULT(start_ns, "ok", 36, "head-trimmed private VMA forks with correct backing offset\n");
	} else {
		TAP_RESULT(start_ns, "not ok", 36, "head-trimmed fork lost backing offset or isolation\n");
		fixed_ok = 0;
	}
	if (svm_test_concurrent_children()) {
		TAP_RESULT(start_ns, "ok", 37, "concurrent children retain independent private mappings\n");
	} else {
		TAP_RESULT(start_ns, "not ok", 37, "concurrent children changed each other's private mappings\n");
		fixed_ok = 0;
	}
	if (svm_test_fixed_move_oom()) {
		TAP_RESULT(start_ns, "ok", 38, "rejected fixed mremap preserves occupied destination\n");
	} else {
		TAP_RESULT(start_ns, "not ok", 38, "rejected fixed mremap removed destination\n");
		fixed_ok = 0;
	}
	if (svm_test_nonexact_mremap()) {
		TAP_RESULT(start_ns, "ok", 39, "partial no-op mremap preserves both pages\n");
	} else {
		TAP_RESULT(start_ns, "not ok", 39, "mremap partial old range damaged the VMA\n");
		fixed_ok = 0;
	}
	if (svm_test_expand_tail_unmap()) {
		TAP_RESULT(start_ns, "ok", 40, "tail munmap after mremap growth preserves the prefix\n");
	} else {
		TAP_RESULT(start_ns, "not ok", 40, "tail munmap after mremap growth lost the prefix\n");
		fixed_ok = 0;
	}
	if (svm_test_protection_fault()) {
		TAP_RESULT(start_ns, "ok", 41, "read-only write and PROT_NONE read fault in children\n");
	} else {
		TAP_RESULT(start_ns, "not ok", 41, "SVM protection fault or parent data check failed\n");
		fixed_ok = 0;
	}
	if (svm_test_exit_cleanup_churn()) {
		TAP_RESULT(start_ns, "ok", 42, "exit_mmap reclaims child mappings without changing parent\n");
	} else {
		TAP_RESULT(start_ns, "not ok", 42, "child mapping churn or exit cleanup failed\n");
		fixed_ok = 0;
	}
	if (SVM_TEST_COMMON_MM) {
		PRINT("ok 43 # SKIP SHARE05 is a NOMMU ABI; MAP_SHARED is covered by 29 and 35\n");
	} else if (svm_test_share_helper()) {
		TAP_RESULT(start_ns, "ok", 43, "SHARE05 controls fork visibility and clear\n");
	} else {
		TAP_RESULT(start_ns, "not ok", 43, "SHARE05 fork visibility or clear failed\n");
		fixed_ok = 0;
	}
	if (SVM_TEST_COMMON_MM) {
		PRINT("ok 44 # SKIP SHARE05 is a NOMMU ABI; MAP_SHARED is covered by 29 and 35\n");
	} else if (svm_test_share_partial_unmap()) {
		TAP_RESULT(start_ns, "ok", 44, "SHARE05 partial unmap revokes future-fork sharing\n");
	} else {
		TAP_RESULT(start_ns, "not ok", 44, "SHARE05 partial unmap retained fork sharing\n");
		fixed_ok = 0;
	}
	if (SVM_TEST_COMMON_MM) {
		PRINT("ok 45 # SKIP SHARE05 is a NOMMU ABI; MAP_SHARED is covered by 29 and 35\n");
	} else if (svm_test_share_move_failure()) {
		TAP_RESULT(start_ns, "ok", 45, "SHARE05 fixed-move refusal preserves both mappings\n");
	} else {
		TAP_RESULT(start_ns, "not ok", 45, "SHARE05 fixed-move rollback or sharing failed\n");
		fixed_ok = 0;
	}
	PRINT("ok 46 # SKIP T05: protected CLONE_VM/thread semantics deferred\n");
	start_ns = tap_clock_ns();
	if (SVM_TEST_COMMON_MM) {
		PRINT("ok 47 # SKIP SHARE05 is a NOMMU ABI; MAP_SHARED is covered by 29 and 35\n");
	} else if (svm_test_share_old_child_split()) {
		TAP_RESULT(start_ns, "ok", 47, "SHARE05 old child retains shared pages after parent split\n");
	} else {
		TAP_RESULT(start_ns, "not ok", 47, "SHARE05 old child lost pages or future fork policy\n");
		fixed_ok = 0;
	}
	return value != 0x5a17c0deU || !atomic_ok || !reverse_ok ||
		!write_ok || !read_ok || !zero_ok || ret || !shrink_ok || !tail_ok ||
		!head_ok || !interior_ok || !placement_ok || !multi_ok || !fixed_ok;
}
