// SPDX-License-Identifier: GPL-2.0-only
#define _GNU_SOURCE
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/wait.h>
#include <unistd.h>

#include "../kselftest.h"

#ifndef __arm__
int main(void)
{
	ksft_exit_skip("requires ARM SVM era-2 SDK and userspace\n");
}
#else
#include <asm/unistd.h>
#include <asm/svm_fault.h>
#include <sys/syscall.h>

#define PAGE 4096UL
#define CHECK(x) do { \
	if (!(x)) { \
		ksft_test_result_fail("line %d: %s errno=%d\n", __LINE__, #x, errno); \
		ksft_exit_fail(); \
	} \
} while (0)

/* The projection itself is a physical read-only ABI object, not a user VA. */
static unsigned int raw_read(unsigned long addr)
{
	unsigned int value;

	__asm__ volatile("ldr %0, [%1]" : "=r"(value) : "r"(addr) : "memory");
	return value;
}

static void raw_write(unsigned long addr, unsigned int value)
{
	__asm__ volatile("str %1, [%0]" : : "r"(addr), "r"(value) : "memory");
}

static unsigned long thread_pointer(void)
{
	unsigned long tp;

	__asm__ volatile("mov %0, r9" : "=r"(tp));
	return tp;
}

static unsigned long table_root(void)
{
	return raw_read(thread_pointer() + 4);
}

static unsigned int cached(unsigned long va)
{
	unsigned int l1 = raw_read(table_root() + (va >> 22) * 4);

	return l1 ? raw_read((l1 & ~(PAGE - 1)) + ((va >> 12) & 1023) * 4) : 0;
}

/* Volatile ensures even the deliberately faulting accesses are executed. */
static int child_signal(volatile unsigned int *p, int write, unsigned long physical)
{
	int status;
	pid_t pid = fork();

	if (pid == 0) {
		if (physical) {
			if (write)
				raw_write(table_root(), 0);
			else
				(void)raw_read(physical);
		} else {
			if (write)
				*p = 99;
			else
				(void)*p;
		}
		_exit(20);
	}
	if (pid < 0 || waitpid(pid, &status, 0) != pid)
		return 0;
	return WIFSIGNALED(status) && WTERMSIG(status) == SIGSEGV;
}

/* Keep read and write translation probes independent of compiler reuse. */
static __attribute__((noipa)) unsigned int probe_read(volatile unsigned int *p)
{
	return *p;
}

static __attribute__((noipa)) void probe_write(volatile unsigned int *p,
					      unsigned int value)
{
	*p = value;
}

static volatile sig_atomic_t signal_result;

static void fork_handler(int signo)
{
	pid_t pid = fork();
	int status;

	(void)signo;
	if (pid == 0) {
		signal_result = 2;
		return;
	}
	if (pid > 0 && waitpid(pid, &status, 0) == pid &&
	    WIFEXITED(status) && WEXITSTATUS(status) == 0)
		signal_result = 1;
	else
		signal_result = -1;
}

int main(void)
{
	volatile unsigned int *p, *moved;
	unsigned long root = table_root();
	pid_t pid;
	int status;
	stack_t alt, disable = { .ss_flags = SS_DISABLE };
	struct sigaction action = {
		.sa_handler = fork_handler,
		.sa_flags = SA_ONSTACK | SA_RESTART,
	};
	pid_t parent;

	ksft_print_header();
	ksft_set_plan(9);
	CHECK(root > 1 && !(root & (PAGE - 1)));
	CHECK(child_signal(NULL, 1, root));
	/* A child must not read its parent's cache. */
	CHECK(child_signal(NULL, 0, root));
	ksft_test_result_pass("metadata read-only and private across fork\n");

	p = mmap(NULL, 3 * PAGE, PROT_READ | PROT_WRITE,
		 MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	CHECK(p != MAP_FAILED);
	*p = 11;
	CHECK(*p == 11 && cached((unsigned long)p));
	pid = fork();
	if (pid == 0) {
		if (*p != 11)
			_exit(21);
		*p = 22;
		_exit(*p == 22 ? 0 : 22);
	}
	CHECK(pid > 0 && waitpid(pid, &status, 0) == pid);
	CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0 && *p == 11);
	ksft_test_result_pass("private fork CoW\n");

	CHECK(mprotect((void *)p, PAGE, PROT_READ) == 0);
	CHECK(cached((unsigned long)p) == 0);
	CHECK(*p == 11);
	CHECK(cached((unsigned long)p) & 0x80);
	CHECK(child_signal(p, 1, 0));
	CHECK(mprotect((void *)p, PAGE, PROT_NONE) == 0);
	CHECK(cached((unsigned long)p) == 0);
	CHECK(child_signal(p, 0, 0));
	CHECK(mprotect((void *)p, PAGE, PROT_READ | PROT_WRITE) == 0);
	*p = 33;
	CHECK(*p == 33);
	ksft_test_result_pass("mprotect revoke and restore\n");

	CHECK(munmap((void *)p, 3 * PAGE) == 0);
	CHECK(cached((unsigned long)p) == 0);
	CHECK(mmap((void *)p, PAGE, PROT_READ | PROT_WRITE,
		   MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0) == (void *)p);
	CHECK(*p == 0);
	*p = 44;
	CHECK(*p == 44);
	CHECK(munmap((void *)p, PAGE) == 0);
	ksft_test_result_pass("unmap and address reuse\n");

	p = mmap((void *)0x40000000, 1UL << 22, PROT_READ | PROT_WRITE,
		 MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
	CHECK(p == (void *)0x40000000);
	*p = 55;
	CHECK(*p == 55 && cached((unsigned long)p));
	moved = mremap((void *)p, 1UL << 22, 1UL << 22,
		       MREMAP_MAYMOVE | MREMAP_FIXED, (void *)0x50000000);
	CHECK(moved == (void *)0x50000000);
	CHECK(cached((unsigned long)p) == 0);
	CHECK(*moved == 55);
	*moved = 66;
	CHECK(*moved == 66);
	CHECK(munmap((void *)moved, 1UL << 22) == 0);
	ksft_test_result_pass("PMD-aligned mremap and cache revoke\n");
	pid = fork();
	if (pid == 0) {
		unsigned long child_root = table_root();
		pid_t nested = fork();

		if (nested == 0)
			_exit(table_root() != child_root ? 0 : 23);
		if (nested < 0 || waitpid(nested, &status, 0) != nested ||
		    !WIFEXITED(status) || WEXITSTATUS(status))
			_exit(24);
		_exit(0);
	}
	CHECK(pid > 0 && waitpid(pid, &status, 0) == pid);
	CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);
	ksft_test_result_pass("nested fork owns a separate cache\n");

	alt.ss_size = 64 * 1024;
	alt.ss_flags = 0;
	alt.ss_sp = mmap(NULL, alt.ss_size, PROT_READ | PROT_WRITE,
			 MAP_PRIVATE | MAP_ANONYMOUS | MAP_STACK, -1, 0);
	CHECK(alt.ss_sp != MAP_FAILED);
	CHECK(sigaltstack(&alt, NULL) == 0);
	CHECK(sigemptyset(&action.sa_mask) == 0);
	CHECK(sigaction(SIGUSR1, &action, NULL) == 0);
	parent = getpid();
	CHECK(raise(SIGUSR1) == 0);
	if (getpid() != parent)
		_exit(signal_result == 2 && table_root() != root ? 0 : 25);
	CHECK(signal_result == 1);
	CHECK(sigaltstack(&disable, NULL) == 0);
	CHECK(munmap(alt.ss_sp, alt.ss_size) == 0);
	ksft_test_result_pass("fork in altstack handler and sigreturn\n");
	/* Exercise the existing checked-resolver mode used on allocation failure. */
	p = mmap(NULL, PAGE, PROT_READ | PROT_WRITE,
		 MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	CHECK(p != MAP_FAILED);
	root = table_root();
	raw_write(thread_pointer() + 4, 1);
	CHECK(table_root() == 1);
	*p = 77;
	CHECK(*p == 77);
	raw_write(thread_pointer() + 4, root);
	CHECK(table_root() == root && *p == 77);
	CHECK(munmap((void *)p, PAGE) == 0);
	ksft_test_result_pass("checked-resolver fallback and cache return\n");
	/* The existing resolver gives a valid VA priority over a stack PA. */
	p = mmap(NULL, PAGE, PROT_READ | PROT_WRITE,
		 MAP_PRIVATE | MAP_ANONYMOUS | MAP_STACK, -1, 0);
	CHECK(p != MAP_FAILED);
	*p = 88;
	{
		unsigned long pa = syscall(__ARM_NR_svm_fault, (unsigned long)p,
			__ARM_SVM_FAULT_RESOLVE | __ARM_SVM_FAULT_WRITE);
		volatile unsigned int *alias;

		CHECK(pa != (unsigned long)-1 && !(pa & (PAGE - 1)));
		alias = mmap((void *)pa, PAGE, PROT_READ | PROT_WRITE,
			     MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE | MAP_POPULATE,
			     -1, 0);
		CHECK(alias == (void *)pa);
		probe_write(alias, 111);
		CHECK(probe_read(p) == 88);
		CHECK(mprotect((void *)alias, PAGE, PROT_READ) == 0);
		CHECK(probe_read(alias) == 111);
		root = table_root();
		ksft_print_msg("alias=%p owned=%p read-pa=%lx write-pa=%lx cached=%x\n",
			       (void *)alias, (void *)p,
			       (unsigned long)syscall(__ARM_NR_svm_fault,
				       (unsigned long)alias, __ARM_SVM_FAULT_RESOLVE),
			       (unsigned long)syscall(__ARM_NR_svm_fault,
				       (unsigned long)alias, __ARM_SVM_FAULT_RESOLVE |
				       __ARM_SVM_FAULT_WRITE), cached((unsigned long)alias));
		probe_write(alias, 222);
		ksft_print_msg("ambiguous read=%u owned=%u resolver=%s\n",
			       probe_read(alias), probe_read(p),
			       table_root() == 1 ? "kernel" : "cache");
		CHECK(probe_read(alias) == 111 && probe_read(p) == 222);
		CHECK(table_root() == 1);
		raw_write(thread_pointer() + 4, root);
		CHECK(probe_read(alias) == 111);
		CHECK(munmap((void *)alias, PAGE) == 0);
	}
	CHECK(munmap((void *)p, PAGE) == 0);
	ksft_test_result_pass("ambiguous VA/PA read and write targets use fallback\n");
	ksft_finished();
}
#endif /* __arm__ */
