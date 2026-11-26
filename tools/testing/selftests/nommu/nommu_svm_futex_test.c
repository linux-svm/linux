// SPDX-License-Identifier: GPL-2.0-only
/* Libc-free UML SVM: a child futex syscall must prepare private COW backing. */
#define _GNU_SOURCE
#include <assert.h>
#include <stddef.h>
#include <errno.h>
#include <asm/unistd.h>
#include <asm/prctl.h>
#include <sys/mman.h>
#include <linux/futex.h>
#include <linux/svm_page_table.h>
#include <linux/svm_prctl.h>
#include "nommu_svm_user.h"

#define SVM_TEST_VA_BASE 0x1000000000UL

static struct {
	unsigned long reserved[5];
	unsigned long *root;
} fixture_tcb;
#define svm_root fixture_tcb.root

static_assert(sizeof(fixture_tcb) == 48, "fixture TCB note layout");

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

/* Same helper and two-level table walk as the existing 42-case fixture. */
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

struct child_report {
	long result;
	unsigned int value;
	unsigned int canary;
};

static int wake_op_cow(void)
{
	int report_pipe[2] = { -1, -1 }, release_pipe[2] = { -1, -1 };
	unsigned int status = 0, release = 1;
	struct child_report report = {};
	unsigned int *memory;
	long address, pid, bytes, ret;
	int ok = 0;

	address = raw_syscall(__NR_mmap, 0, 4096, PROT_READ | PROT_WRITE,
			      MAP_PRIVATE | MAP_ANONYMOUS, -1UL, 0);
	if (address < 0)
		return 0;
	if ((unsigned long)address < SVM_TEST_VA_BASE ||
	    (unsigned long)address - SVM_TEST_VA_BASE >= SVM_PT_SPAN)
		goto unmap;
	memory = (void *)address;
	/* This separate mapping is untouched by the child before FUTEX_WAKE_OP. */
	svm_test_store(memory, 0x13572468);
	svm_test_store(memory + 1, 17);
	if (raw_syscall(__NR_pipe2, (unsigned long)report_pipe, 0, 0, 0, 0, 0) ||
	    raw_syscall(__NR_pipe2, (unsigned long)release_pipe, 0, 0, 0, 0, 0))
		goto close_pipes;
	pid = raw_syscall(__NR_fork, 0, 0, 0, 0, 0, 0);
	if (!pid) {
		raw_syscall(__NR_close, report_pipe[0], 0, 0, 0, 0, 0);
		raw_syscall(__NR_close, release_pipe[1], 0, 0, 0, 0, 0);
		/* No waiter is needed: WAKE_OP always performs its atomic operation. */
		report.result = raw_syscall(__NR_futex, (unsigned long)memory,
					    FUTEX_WAKE_OP_PRIVATE, 0, 0,
					    (unsigned long)(memory + 1),
					    FUTEX_OP(FUTEX_OP_ADD, 1, FUTEX_OP_CMP_EQ, 17));
		report.value = svm_test_load(memory + 1);
		report.canary = svm_test_load(memory);
		ok = report.result == 0 && report.value == 18 &&
			report.canary == 0x13572468;
		bytes = raw_syscall(__NR_write, report_pipe[1], (unsigned long)&report,
				    sizeof(report), 0, 0, 0);
		ok &= bytes == (long)sizeof(report);
		ret = raw_syscall(__NR_read, release_pipe[0], (unsigned long)&release,
				  sizeof(release), 0, 0, 0);
		ok &= ret == (long)sizeof(release);
		raw_syscall(__NR_exit, !ok, 0, 0, 0, 0, 0);
		__builtin_unreachable();
	}
	if (pid < 0)
		goto close_pipes;
	raw_syscall(__NR_close, report_pipe[1], 0, 0, 0, 0, 0);
	report_pipe[1] = -1;
	raw_syscall(__NR_close, release_pipe[0], 0, 0, 0, 0, 0);
	release_pipe[0] = -1;
	bytes = raw_syscall(__NR_read, report_pipe[0], (unsigned long)&report,
			    sizeof(report), 0, 0, 0);
	/* Check the parent while the child is alive and holding its own mapping. */
	ok = bytes == (long)sizeof(report) && !report.result && report.value == 18 &&
		report.canary == 0x13572468 && svm_test_load(memory + 1) == 17 &&
		svm_test_load(memory) == 0x13572468;
	if (bytes == (long)sizeof(report)) {
		if (report.result == -EFAULT)
			PRINT("# child FUTEX_WAKE_OP returned -EFAULT\n");
		ret = raw_syscall(__NR_write, release_pipe[1], (unsigned long)&release,
				  sizeof(release), 0, 0, 0);
		ok &= ret == (long)sizeof(release);
	}
	/* Closing also releases a child if its report could not be read. */
	raw_syscall(__NR_close, release_pipe[1], 0, 0, 0, 0, 0);
	release_pipe[1] = -1;
	ret = raw_syscall(__NR_wait4, pid, (unsigned long)&status, 0, 0, 0, 0);
	ok &= ret == pid && !status && svm_test_load(memory + 1) == 17 &&
		svm_test_load(memory) == 0x13572468;
close_pipes:
	if (report_pipe[0] >= 0)
		raw_syscall(__NR_close, report_pipe[0], 0, 0, 0, 0, 0);
	if (report_pipe[1] >= 0)
		raw_syscall(__NR_close, report_pipe[1], 0, 0, 0, 0, 0);
	if (release_pipe[0] >= 0)
		raw_syscall(__NR_close, release_pipe[0], 0, 0, 0, 0, 0);
	if (release_pipe[1] >= 0)
		raw_syscall(__NR_close, release_pipe[1], 0, 0, 0, 0, 0);
unmap:
	ret = raw_syscall(__NR_munmap, address, 4096, 0, 0, 0, 0);
	return ok && !ret;
}

int svm_test_main(void)
{
	long long start_ns;
	long ret;

	PRINT("TAP version 13\n1..1\n");
	start_ns = tap_clock_ns();
	ret = raw_syscall(__NR_prctl, PR_GET_SVM_L1_TABLE,
			  (unsigned long)&svm_root, 0, 0, 0, 0);
	if (ret || !svm_root)
		goto bootstrap_failed;
	ret = raw_syscall(__NR_arch_prctl, ARCH_SET_FS,
			  (unsigned long)&fixture_tcb, 0, 0, 0, 0);
	if (ret)
		goto bootstrap_failed;
	ret = raw_syscall(__NR_prctl, PR_SVM_INSTALL_L1_TLS,
			  offsetof(__typeof__(fixture_tcb), root), 0, 0, 0, 0);
	if (ret || !svm_root)
		goto bootstrap_failed;
	if (wake_op_cow()) {
		TAP_RESULT(start_ns, "ok", 1, "FUTEX_WAKE_OP prepares private COW after fork\n");
		return 0;
	}
	TAP_RESULT(start_ns, "not ok", 1, "FUTEX_WAKE_OP prepares private COW after fork\n");
	return 1;
bootstrap_failed:
	TAP_RESULT(start_ns, "not ok", 1, "SVM root and TLS bootstrap\n");
	return 1;
}
