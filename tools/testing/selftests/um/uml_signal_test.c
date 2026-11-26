// SPDX-License-Identifier: GPL-2.0
/* Exercise x86 UML delivery of synchronous user faults and raised signals. */
#define _GNU_SOURCE
#include <cpuid.h>
#include <errno.h>
#include <elf.h>
#include <signal.h>
#include <spawn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/ptrace.h>
#include <sys/uio.h>
#include <sys/wait.h>
#include <unistd.h>

#include "../kselftest.h"
#include "../nommu/nommu.h"
#include "uml_test_helpers.h"

#ifndef __x86_64__
int main(void)
{
	ksft_exit_skip("x86-64 UML signal test\n");
}
#else
enum fault_kind {
	FAULT_NULL_READ,
	FAULT_NULL_WRITE,
	FAULT_DIVIDE,
	FAULT_RAISE,
	FAULT_NX,
};

struct signal_report {
	int signal;
	int code;
	uintptr_t address;
};

static int report_fd = -1;

static void signal_handler(int signal, siginfo_t *info, void *context)
{
	struct signal_report report = {
		.signal = signal,
		.code = info ? info->si_code : 0,
		.address = info ? (uintptr_t)info->si_addr : 0,
	};

	(void)context;
	if (report_fd >= 0 && write(report_fd, &report, sizeof(report)) != sizeof(report))
		_exit(1);
	_exit(0);
}

static void trigger(enum fault_kind kind)
{
	switch (kind) {
	case FAULT_NULL_READ:
		asm volatile("xor %%rax, %%rax; mov (%%rax), %%rax"
			     : : : "rax", "memory");
		break;
	case FAULT_NULL_WRITE:
		asm volatile("xor %%rax, %%rax; movq $1, (%%rax)"
			     : : : "rax", "memory");
		break;
	case FAULT_DIVIDE:
		asm volatile("mov $1, %%eax; xor %%edx, %%edx;"
			     "xor %%ecx, %%ecx; idiv %%ecx"
			     : : : "rax", "rcx", "rdx", "cc");
		break;
	case FAULT_NX: {
		void *page = mmap(NULL, 4096, PROT_READ | PROT_WRITE,
				  MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);

		if (page == MAP_FAILED)
			_exit(4);
		*(unsigned char *)page = 0xc3; /* ret; the mapping must remain NX. */
		((void (*)(void))page)();
		break;
	}
	case FAULT_RAISE:
		raise(SIGSEGV);
		break;
	}
	_exit(2);
}

static pid_t spawn_probe(enum fault_kind kind, int signal, int fd, int handler)
{
	char kind_text[16], signal_text[16], fd_text[16];
	char *const args[] = { "uml_signal_test", handler ? "--handler-child" : "--default-child",
		kind_text, signal_text, fd_text, NULL };
	pid_t child;

	snprintf(kind_text, sizeof(kind_text), "%d", kind);
	snprintf(signal_text, sizeof(signal_text), "%d", signal);
	snprintf(fd_text, sizeof(fd_text), "%d", fd);
	return posix_spawn(&child, "/proc/self/exe", NULL, NULL, args, environ) ? -1 : child;
}

static void handler_probe(enum fault_kind kind, int signal, int fd)
{
	struct sigaction action = {
		.sa_sigaction = signal_handler,
		.sa_flags = SA_SIGINFO,
	};

	report_fd = fd;
	sigemptyset(&action.sa_mask);
	if (sigaction(signal, &action, NULL))
		_exit(3);
	trigger(kind);
}

static int expect_handler(enum fault_kind kind, int signal, int code,
			  int address_is_null)
{
	struct signal_report report;
	int pipefd[2];
	int status;
	ssize_t count;
	pid_t child;

	if (pipe(pipefd))
		return 0;
	child = is_nommu() ? spawn_probe(kind, signal, pipefd[1], 1) : fork();
	if (child < 0) {
		close(pipefd[0]);
		close(pipefd[1]);
		return 0;
	}
	if (!child) {
		close(pipefd[0]);
		handler_probe(kind, signal, pipefd[1]);
	}
	close(pipefd[1]);
	do {
		count = read(pipefd[0], &report, sizeof(report));
	} while (count < 0 && errno == EINTR);
	if (count < 0)
		ksft_print_msg("reading signal report: %s\n", strerror(errno));
	close(pipefd[0]);
	while (waitpid(child, &status, 0) < 0) {
		if (errno == EINTR)
			continue;
		ksft_print_msg("waiting for signal probe: %s\n", strerror(errno));
		return 0;
	}
	if (!WIFEXITED(status) || WEXITSTATUS(status) || count != sizeof(report)) {
		ksft_print_msg("signal probe wait status=%#x, report bytes=%zd/%zu\n",
			       status, count, sizeof(report));
		return 0;
	}
	if (report.signal != signal || (code && report.code != code) ||
	    (address_is_null && report.address)) {
		ksft_print_msg("signal=%d code=%d address=%#lx\n",
			       report.signal, report.code,
			       (unsigned long)report.address);
		return 0;
	}
	return 1;
}

static int expect_default(enum fault_kind kind, int signal)
{
	int status;
	pid_t child = is_nommu() ? spawn_probe(kind, signal, -1, 0) : fork();

	if (child < 0)
		return 0;
	if (!child)
		trigger(kind);
	return waitpid(child, &status, 0) == child && WIFSIGNALED(status) &&
		WTERMSIG(status) == signal;
}

static void empty_handler(int sig)
{
	(void)sig;
}

static void ptrace_child(void)
{
	signal(SIGUSR1, empty_handler);
	if (ptrace(PTRACE_TRACEME, 0, 0, 0))
		_exit(2);
	raise(SIGSTOP);
	raise(SIGUSR1);
	raise(SIGSTOP);
	_exit(0);
}

static int xstate_metadata(pid_t child, unsigned char metadata[48])
{
	unsigned char state[16384];
	struct iovec iov = { .iov_base = state, .iov_len = sizeof(state) };

	if (ptrace(PTRACE_GETREGSET, child, (void *)NT_X86_XSTATE, &iov) || iov.iov_len < 512)
		return 0;
	memcpy(metadata, state + 464, 48);
	return 1;
}

static int ptrace_xstate_metadata(void)
{
	unsigned char before[48], after[48];
	unsigned long long mask, supported;
	unsigned int a, b, c, d;
	pid_t child;
	int status, ok = 0;

	__cpuid_count(0xd, 0, a, b, c, d);
	supported = a | (unsigned long long)d << 32;
	if (is_nommu()) {
		char *const args[] = { "uml_signal_test", "--ptrace-child", NULL };

		if (posix_spawn(&child, "/proc/self/exe", NULL, NULL, args, environ))
			return 0;
	} else {
		child = fork();
		if (!child)
			ptrace_child();
		if (child < 0)
			return 0;
	}
	if (waitpid(child, &status, 0) != child || !WIFSTOPPED(status) ||
	    WSTOPSIG(status) != SIGSTOP || !xstate_metadata(child, before))
		goto out;
	memcpy(&mask, before, sizeof(mask));
	ksft_print_msg("ptrace XSTATE features=%#llx supported=%#llx\n", mask, supported);
	if ((mask & 3) != 3 || (mask & ~supported))
		goto out;
	if (ptrace(PTRACE_CONT, child, 0, 0) ||
	    waitpid(child, &status, 0) != child || !WIFSTOPPED(status) ||
	    WSTOPSIG(status) != SIGUSR1)
		goto out;
	if (ptrace(PTRACE_CONT, child, 0, (void *)(long)SIGUSR1) ||
	    waitpid(child, &status, 0) != child || !WIFSTOPPED(status) ||
	    WSTOPSIG(status) != SIGSTOP || !xstate_metadata(child, after))
		goto out;
	if (memcmp(before, after, sizeof(before)))
		goto out;
	if (ptrace(PTRACE_CONT, child, 0, 0) ||
	    waitpid(child, &status, 0) != child || !WIFEXITED(status) || WEXITSTATUS(status))
		goto out;
	ok = 1;
out:
	if (!ok) {
		kill(child, SIGKILL);
		ptrace(PTRACE_CONT, child, 0, (void *)(long)SIGKILL);
		while (waitpid(child, &status, 0) < 0 && errno == EINTR)
			;
	}
	return ok;
}

int main(int argc, char **argv)
{
	int zpoline = argc > 1 && atoi(argv[1]);

	if (argc == 2 && !strcmp(argv[1], "--ptrace-child"))
		ptrace_child();
	if (argc == 5 && !strcmp(argv[1], "--handler-child"))
		handler_probe(atoi(argv[2]), atoi(argv[3]), atoi(argv[4]));
	if (argc == 5 && !strcmp(argv[1], "--default-child"))
		trigger(atoi(argv[2]));

	ksft_print_header();
	ksft_set_plan(7);
	ksft_print_msg("process creation: %s\n", is_nommu() ? "NOMMU spawn/exec" : "MMU fork");
	timed_result(expect_default(FAULT_RAISE, SIGSEGV),
			 "raised SIGSEGV uses the default disposition\n");
	timed_result(expect_handler(FAULT_RAISE, SIGSEGV, 0, 0),
			 "SA_SIGINFO handler receives raised SIGSEGV\n");
	if (zpoline)
		ksft_test_result_skip("zpoline trampoline makes page zero readable\n");
	else
		timed_result(expect_handler(FAULT_NULL_READ, SIGSEGV,
						SEGV_MAPERR, 1),
				 "NULL read reports SIGSEGV, SEGV_MAPERR and address zero\n");
	timed_result(expect_handler(FAULT_NULL_WRITE, SIGSEGV,
					SEGV_MAPERR, 1),
			 "NULL write reports SIGSEGV, SEGV_MAPERR and address zero\n");
	timed_result(expect_handler(FAULT_DIVIDE, SIGFPE, FPE_INTDIV, 0),
			 "integer divide by zero reports SIGFPE and FPE_INTDIV\n");
	if (is_nommu())
		ksft_test_result_skip("MMU page-table NX enforcement only\n");
	else
		timed_result(expect_handler(FAULT_NX, SIGSEGV, SEGV_ACCERR, 0),
				 "instruction fetch from an NX mapping reports SEGV_ACCERR\n");
	{
		unsigned int a, b, c, d;

		if (!__get_cpuid(1, &a, &b, &c, &d) || !(c & bit_OSXSAVE))
			ksft_test_result_skip("XSTATE regset requires OSXSAVE\n");
		else
			timed_result(ptrace_xstate_metadata(),
				 "ptrace XSTATE metadata is valid and stable across signal return\n");
	}
	ksft_finished();
}
#endif
