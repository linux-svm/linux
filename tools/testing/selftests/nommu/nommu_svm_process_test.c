// SPDX-License-Identifier: GPL-2.0-only
/* Exercise libc fork/exec; external loads prevent constant-folded checks. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <poll.h>
#include <sched.h>
#include <setjmp.h>
#include <signal.h>
#include <spawn.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

#include "../kselftest_time.h"
#include "nommu.h"
#include "nommu_svm_user.h"

static unsigned int process_global;
static __thread unsigned int process_tls;
static sigjmp_buf process_jump;
static struct sigaction process_action;
static int process_signal_pipe;

#define PROCESS_SIGNAL_R_SIZE (64 * 1024)
#define PROCESS_SIGNAL_A_SIZE (16 * 1024)

static unsigned char *process_signal_r;
static unsigned char *process_signal_a;
static int process_signal_ready[2] = { -1, -1 };
static int process_signal_release[2] = { -1, -1 };
static int process_signal_done[2] = { -1, -1 };
static volatile sig_atomic_t process_signal_result;

#ifndef SS_AUTODISARM
#define SS_AUTODISARM (1U << 31)
#endif

static void process_return_handler(int signo, siginfo_t *info, void *context)
{
	char token = 1;

	(void)signo;
	(void)info;
	(void)context;
	(void)write(process_signal_pipe, &token, 1);
}

static void process_jump_handler(int signo, siginfo_t *info, void *context)
{
	(void)info;
	(void)context;
	siglongjmp(process_jump, signo);
}

static int allocator_resize(void)
{
	static const volatile size_t impossible = SIZE_MAX;
	size_t words = getpagesize() / sizeof(unsigned int);
	unsigned int *p, *resized;
	int ok = 0;

	p = calloc(words, sizeof(*p));
	if (!p || svm_test_load(p) || svm_test_load(p + words - 1))
		goto out;
	svm_test_store(p, 0x12345678);
	resized = realloc(p, 2 * words * sizeof(*p));
	if (!resized)
		goto out;
	p = resized;
	if (svm_test_load(p) != 0x12345678)
		goto out;
	svm_test_store(p + words, 0xabcdef01);
	if (svm_test_load(p + words) != 0xabcdef01)
		goto out;
	resized = realloc(p, words * sizeof(*p));
	if (!resized)
		goto out;
	p = resized;
	if (svm_test_load(p) != 0x12345678)
		goto out;
	resized = realloc(p, impossible);
	if (resized) {
		p = resized;
		goto out;
	}
	ok = svm_test_load(p) == 0x12345678;
out:
	free(p);
	return ok;
}

static int signal_longjmp(void)
{
	unsigned int *mapping;
	int status = 0;
	pid_t pid;
	int jump, ok;

	mapping = mmap(NULL, 4096, PROT_READ | PROT_WRITE,
		       MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	if (mapping == MAP_FAILED)
		return 0;
	if (munmap(mapping, 4096))
		return 0;
	pid = fork();
	if (!pid) {
		alarm(5);
		process_action.sa_sigaction = process_jump_handler;
		process_action.sa_flags = SA_SIGINFO;
		sigemptyset(&process_action.sa_mask);
		if (sigaction(SIGUSR1, &process_action, NULL))
			_exit(1);
		jump = sigsetjmp(process_jump, 1);
		if (!jump) {
			raise(SIGUSR1);
			_exit(2);
		}
		ok = jump == SIGUSR1;
		if (sigaction(SIGSEGV, &process_action, NULL))
			_exit(3);
		jump = sigsetjmp(process_jump, 1);
		if (!jump) {
			(void)svm_test_load(mapping);
			_exit(4);
		}
		_exit(!(ok && jump == SIGSEGV));
	}
	return pid > 0 && waitpid(pid, &status, 0) == pid &&
		WIFEXITED(status) && !WEXITSTATUS(status);
}

static int signal_return_refault(void)
{
	unsigned int *mapping;
	int pipefd[2], status = 0;
	char token = 0;
	pid_t pid;
	int ok;

	mapping = mmap(NULL, 4096, PROT_READ | PROT_WRITE,
		       MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	if (mapping == MAP_FAILED)
		return 0;
	if (munmap(mapping, 4096) || pipe(pipefd))
		return 0;
	pid = fork();
	if (!pid) {
		alarm(5);
		close(pipefd[0]);
		process_signal_pipe = pipefd[1];
		process_action.sa_sigaction = process_return_handler;
		process_action.sa_flags = SA_SIGINFO | SA_RESETHAND;
		sigemptyset(&process_action.sa_mask);
		if (sigaction(SIGSEGV, &process_action, NULL))
			_exit(1);
		(void)svm_test_load(mapping);
		_exit(2);
	}
	close(pipefd[1]);
	if (pid < 0) {
		close(pipefd[0]);
		return 0;
	}
	ok = read(pipefd[0], &token, 1) == 1 && token == 1;
	ok &= waitpid(pid, &status, 0) == pid && WIFSIGNALED(status) &&
		WTERMSIG(status) == SIGSEGV;
	close(pipefd[0]);
	return ok;
}

static int process_region_cow(int policy)
{
	char buf[64];
	ssize_t n;
	int fd = open("/proc/svm/region_cow", policy < 0 ? O_RDONLY : O_WRONLY);

	if (fd < 0)
		return -1;
	if (policy >= 0) {
		const char *value = policy ? "on" : "off";
		int ok = write(fd, value, strlen(value)) == (ssize_t)strlen(value);

		close(fd);
		return ok ? 0 : -1;
	}
	n = read(fd, buf, sizeof(buf) - 1);
	close(fd);
	if (n <= 0) {
		if (!n)
			errno = EIO;
		return -1;
	}
	buf[n] = '\0';
	if (strstr(buf, "policy: on"))
		return 1;
	if (strstr(buf, "policy: off"))
		return 0;
	errno = EINVAL;
	return -1;
}

static int process_signal_read(int fd, char *value)
{
	struct pollfd pfd = { .fd = fd, .events = POLLIN };
	int ret;

	do {
		ret = poll(&pfd, 1, 5000);
	} while (ret < 0 && errno == EINTR);
	if (ret != 1)
		return 0;
	do {
		ret = read(fd, value, 1);
	} while (ret < 0 && errno == EINTR);
	return ret == 1;
}

static uint32_t process_signal_sum_r(void)
{
	const uint32_t *word = (const uint32_t *)process_signal_r;
	uint32_t sum = 0;
	size_t i;

	for (i = 0; i < PROCESS_SIGNAL_R_SIZE / sizeof(*word); i++)
		sum = (sum << 1 | sum >> 31) ^ word[i];
	return sum;
}

static int process_signal_tkill(int signo)
{
	return syscall(SYS_tgkill, syscall(SYS_getpid), syscall(SYS_gettid), signo);
}

static int __attribute__((noinline)) process_signal_on_r(void)
{
	volatile unsigned char frame[1024];
	stack_t stack = { .ss_sp = process_signal_a, .ss_flags = 0,
			  .ss_size = PROCESS_SIGNAL_A_SIZE };
	size_t i;

	for (i = 0; i < sizeof(frame); i++)
		frame[i] = (unsigned char)(0x5e + i);
	if (sigaltstack(&stack, NULL) || process_signal_tkill(SIGUSR1))
		return -1;
	for (i = 0; i < sizeof(frame); i++)
		if (frame[i] != (unsigned char)(0x5e + i))
			return 0;
	return 1;
}

static int __attribute__((noinline)) process_signal_burn_stack(void)
{
	volatile unsigned char frame[2048];
	unsigned int sum = 0;
	size_t i;

	for (i = 0; i < sizeof(frame); i++)
		frame[i] = 0x5e;
	for (i = 0; i < sizeof(frame); i++)
		sum += frame[i];
	return sum == 0x5eU * sizeof(frame);
}

static void process_signal_usr1(int signo)
{
	char token = 'r';
	ssize_t n;

	(void)signo;
	n = write(process_signal_ready[1], &token, 1);
	if (n == 1)
		n = read(process_signal_release[0], &token, 1);
	if (n != 1)
		process_signal_result = 2;
}

static void process_signal_usr2(int signo)
{
	(void)signo;
	if (!process_signal_result)
		process_signal_result = process_signal_on_r() == 1 &&
			process_signal_burn_stack() && process_signal_result != 2 ?
			42 : 3;
}

static void *process_signal_thread(void *unused)
{
	stack_t stack = { .ss_sp = process_signal_r,
			  .ss_flags = SS_AUTODISARM,
			  .ss_size = PROCESS_SIGNAL_R_SIZE };
	char token = 'd';

	(void)unused;
	if (sigaltstack(&stack, NULL))
		process_signal_result = 4;
	else if (process_signal_tkill(SIGUSR2))
		process_signal_result = 5;
	if (write(process_signal_done[1], &token, 1) != 1)
		process_signal_result = 6;
	return NULL;
}

static int signal_frame_fork_cow(void)
{
	struct sigaction action = { .sa_flags = SA_ONSTACK };
	struct sigaction old_usr1, old_usr2;
	char token;
	pthread_t thread;
	pid_t child = -1;
	int child_ready[2] = { -1, -1 }, child_release[2] = { -1, -1 };
	int status = 0, old_policy = -1, ok = 0, thread_started = 0;

	process_signal_r = mmap(NULL, PROCESS_SIGNAL_R_SIZE,
				PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_STACK,
				-1, 0);
	process_signal_a = mmap(NULL, PROCESS_SIGNAL_A_SIZE,
				PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_STACK,
				-1, 0);
	if (process_signal_r == MAP_FAILED || process_signal_a == MAP_FAILED)
		goto out;
	memset(process_signal_r, 0x11, PROCESS_SIGNAL_R_SIZE);
	if (pipe(process_signal_ready) || pipe(process_signal_release) ||
	    pipe(process_signal_done) || pipe(child_ready) || pipe(child_release))
		goto out;
	if (sigaction(SIGUSR1, NULL, &old_usr1) ||
	    sigaction(SIGUSR2, NULL, &old_usr2))
		goto out;
	sigemptyset(&action.sa_mask);
	action.sa_handler = process_signal_usr1;
	if (sigaction(SIGUSR1, &action, NULL))
		goto out;
	action.sa_handler = process_signal_usr2;
	if (sigaction(SIGUSR2, &action, NULL)) {
		(void)sigaction(SIGUSR1, &old_usr1, NULL);
		goto out;
	}
	old_policy = process_region_cow(-1);
	if ((old_policy < 0 && errno != ENOENT) ||
	    (old_policy >= 0 && process_region_cow(1)))
		goto restore_signals;
	if (old_policy < 0)
		ksft_print_msg("region CoW control absent; checking generic page CoW\n");
	process_signal_result = 0;
	if (pthread_create(&thread, NULL, process_signal_thread, NULL))
		goto restore_policy;
	thread_started = 1;
	if (!process_signal_read(process_signal_ready[0], &token))
		goto release_threads;
	child = fork();
	if (child < 0)
		goto release_threads;
	if (!child) {
		uint32_t before = process_signal_sum_r();

		if (write(child_ready[1], "s", 1) != 1 ||
		    read(child_release[0], &token, 1) != 1)
			_exit(1);
		_exit(process_signal_sum_r() == before ? 0 : 1);
	}
	if (!process_signal_read(child_ready[0], &token))
		goto release_threads;
	if (write(process_signal_release[1], "g", 1) != 1 ||
	    !process_signal_read(process_signal_done[0], &token))
		goto release_threads;
	if (pthread_join(thread, NULL)) {
		thread_started = 0;
		goto release_threads;
	}
	thread_started = 0;
	if (write(child_release[1], "g", 1) != 1)
		goto release_threads;
	if (waitpid(child, &status, 0) != child)
		goto release_threads;
	child = -1;
	ok = process_signal_result == 42 && WIFEXITED(status) &&
		WEXITSTATUS(status) == 0;

release_threads:
	if (thread_started) {
		(void)write(process_signal_release[1], "g", 1);
		(void)pthread_join(thread, NULL);
	}
	if (child > 0) {
		(void)write(child_release[1], "g", 1);
		(void)waitpid(child, &status, 0);
	}
restore_policy:
	if (old_policy >= 0)
		(void)process_region_cow(old_policy);
restore_signals:
	(void)sigaction(SIGUSR1, &old_usr1, NULL);
	(void)sigaction(SIGUSR2, &old_usr2, NULL);
out:
	if (!ok)
		ksft_print_msg("signal-frame fork: thread result=%d child status=%#x\n",
			       process_signal_result, status);
	if (process_signal_r != MAP_FAILED && process_signal_r)
		(void)munmap(process_signal_r, PROCESS_SIGNAL_R_SIZE);
	if (process_signal_a != MAP_FAILED && process_signal_a)
		(void)munmap(process_signal_a, PROCESS_SIGNAL_A_SIZE);
	if (process_signal_ready[0] >= 0)
		close(process_signal_ready[0]);
	if (process_signal_ready[1] >= 0)
		close(process_signal_ready[1]);
	if (process_signal_release[0] >= 0)
		close(process_signal_release[0]);
	if (process_signal_release[1] >= 0)
		close(process_signal_release[1]);
	if (process_signal_done[0] >= 0)
		close(process_signal_done[0]);
	if (process_signal_done[1] >= 0)
		close(process_signal_done[1]);
	if (child_ready[0] >= 0)
		close(child_ready[0]);
	if (child_ready[1] >= 0)
		close(child_ready[1]);
	if (child_release[0] >= 0)
		close(child_release[0]);
	if (child_release[1] >= 0)
		close(child_release[1]);
	return ok;
}

struct fork_heap_record {
	unsigned int score;
	char text[32];
};

static struct {
	unsigned int id;
	unsigned int values[8];
	char name[16];
	struct fork_heap_record *heap;
} fork_record = {
	.id = 42,
	.values = { 10, 20, 30, 40, 50, 60, 70, 80 },
	.name = "TestRecord",
};

static int fork_record_matches(unsigned int score)
{
	unsigned int i;

	if (!fork_record.heap || svm_test_load(&fork_record.id) != 42 ||
	    strcmp(fork_record.name, "TestRecord") ||
	    svm_test_load(&fork_record.heap->score) != score ||
	    strcmp(fork_record.heap->text, "HeapStringBeforeFork"))
		return 0;
	for (i = 0; i < 8; i++)
		if (svm_test_load(&fork_record.values[i]) != 10 * (i + 1))
			return 0;
	return 1;
}

static int private_fork(void)
{
	unsigned int stack = 17;
	struct fork_heap_record *heap = malloc(sizeof(*heap));
	int child_to_parent[2], parent_to_child[2], status = 0;
	char byte;
	pid_t pid;
	int ok = 0;

	if (!heap)
		return 0;
	if (pipe(child_to_parent))
		goto free_heap;
	if (pipe(parent_to_child))
		goto close_child_pipe;
	fork_record.heap = heap;
	heap->score = 23;
	strcpy(heap->text, "HeapStringBeforeFork");
	process_global = 31;
	process_tls = 47;
	if (!fork_record_matches(23))
		goto close_pipes;
	pid = fork();
	if (!pid) {
		alarm(10);
		ok = svm_test_load(&stack) == 17 && fork_record_matches(23) &&
			svm_test_load(&process_global) == 31 &&
			svm_test_load(&process_tls) == 47;
		stack = 53;
		heap->score = 59;
		process_global = 61;
		process_tls = 67;
		byte = ok;
		ok &= write(child_to_parent[1], &byte, 1) == 1;
		ok &= read(parent_to_child[0], &byte, 1) == 1;
		ok &= svm_test_load(&stack) == 53 && fork_record_matches(59) &&
			svm_test_load(&process_global) == 61 &&
			svm_test_load(&process_tls) == 67;
		free(heap);
		_exit(!ok);
	}
	ok = pid > 0;
	if (ok) {
		ok = read(child_to_parent[0], &byte, 1) == 1 && byte == 1 &&
			svm_test_load(&stack) == 17 && fork_record_matches(23) &&
			svm_test_load(&process_global) == 31 &&
			svm_test_load(&process_tls) == 47;
		stack = 71;
		heap->score = 73;
		process_global = 79;
		process_tls = 83;
		ok &= write(parent_to_child[1], &byte, 1) == 1;
		ok &= waitpid(pid, &status, 0) == pid && WIFEXITED(status) &&
			!WEXITSTATUS(status);
		ok &= svm_test_load(&stack) == 71 && fork_record_matches(73) &&
			svm_test_load(&process_global) == 79 &&
			svm_test_load(&process_tls) == 83;
	}
close_pipes:
	close(parent_to_child[0]);
	close(parent_to_child[1]);
close_child_pipe:
	close(child_to_parent[0]);
	close(child_to_parent[1]);
free_heap:
	fork_record.heap = NULL;
	free(heap);
	return ok;
}

#define FORK_CHAIN_DEPTH 16

static unsigned int fork_chain_data[FORK_CHAIN_DEPTH + 1];

static unsigned int fork_local_target(unsigned int value)
{
	return value + 7;
}

static size_t (*fork_libc_call)(const char *) = strlen;
static unsigned int (*fork_local_call)(unsigned int) = fork_local_target;

static int fork_calls_preserved(void)
{
	/* Force loads from both global slots before the indirect calls. */
	asm volatile("" : "+m" (fork_libc_call), "+m" (fork_local_call));
	if (fork_libc_call("svm-fork") == 8 && fork_local_call(35) == 42)
		return 1;
	ksft_print_msg("indirect calls through libc and local pointers failed\n");
	return 0;
}

static __attribute__((noinline)) pid_t fork_through_wrapper(void)
{
	pid_t pid = fork();

	/* Keep the wrapper frame live across fork. */
	asm volatile("" : "+r" (pid));
	return pid;
}

static __attribute__((noipa)) pid_t fork_through_two_wrappers(void)
{
	pid_t pid = fork_through_wrapper();

	/* Exercise return through a second live frame. */
	asm volatile("" : "+r" (pid));
	return pid;
}

static __attribute__((noipa)) void *read_thread_pointer(void)
{
	return __builtin_thread_pointer();
}

static pid_t fork_through_longjmp(pid_t (*fork_fn)(void))
{
	static void *child_tp;
	jmp_buf context;
	pid_t pid;

	if (setjmp(context)) {
		if (read_thread_pointer() != child_tp) {
			ksft_print_msg("longjmp restored the wrong thread pointer in fork child\n");
			_exit(1);
		}
		return 0;
	}

	pid = fork_fn();
	if (!pid) {
		child_tp = read_thread_pointer();
		longjmp(context, 1);
	}
	return pid;
}

static int fork_chain_generation(unsigned int **areas, unsigned int depth)
{
	pid_t (*indirect_fork)(void) = depth == FORK_CHAIN_DEPTH - 1 ?
				      fork_through_two_wrappers : fork_through_wrapper;
	unsigned int i, j;
	int status;
	pid_t pid;

	for (i = 0; i < 4; i++) {
		for (j = 0; j < depth; j++)
			if (svm_test_load(&areas[i][j]) != 8 * j + i + 1)
				return 0;
		areas[i][depth] = 8 * depth + i + 1;
	}

	if (depth == FORK_CHAIN_DEPTH)
		return 1;
	/* Keep the call indirect while areas holds pointers into private data. */
	asm volatile("" : "+r" (indirect_fork));
	pid = depth % 2 ? fork_through_longjmp(indirect_fork) : fork();
	if (!pid) {
		if (!depth && !fork_calls_preserved())
			_exit(1);
		_exit(!fork_chain_generation(areas, depth + 1));
	}
	if (pid < 0 || waitpid(pid, &status, 0) != pid ||
	    !WIFEXITED(status) || WEXITSTATUS(status))
		return 0;
	for (i = 0; i < 4; i++) {
		if (svm_test_load(&areas[i][depth]) != 8 * depth + i + 1 ||
		    svm_test_load(&areas[i][depth + 1]))
			return 0;
		areas[i][depth] = 8 * depth + i + 5;
		if (svm_test_load(&areas[i][depth]) != 8 * depth + i + 5)
			return 0;
	}
	return 1;
}

static int fork_chain_modes(void)
{
	long page_size = sysconf(_SC_PAGESIZE);
	unsigned int stack[FORK_CHAIN_DEPTH + 1] = {};
	unsigned int *areas[] = { fork_chain_data, NULL, NULL, stack };
	int old_policy, policy, ok = 1;
	unsigned int i;

	if (page_size <= 0)
		return 0;
	areas[1] = calloc(FORK_CHAIN_DEPTH + 1, sizeof(*areas[1]));
	if (!areas[1])
		return 0;
	areas[2] = mmap(NULL, page_size, PROT_READ | PROT_WRITE,
			MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	if (areas[2] == MAP_FAILED) {
		free(areas[1]);
		return 0;
	}
	old_policy = process_region_cow(-1);
	if (old_policy < 0 && errno != ENOENT)
		ok = 0;
	if (old_policy < 0 && ok)
		ksft_print_msg("region CoW control absent; checking generic page CoW\n");
	for (policy = 0; ok && policy <= (old_policy >= 0 ? 1 : 0); policy++) {
		for (i = 0; i < ARRAY_SIZE(areas); i++)
			memset(areas[i], 0,
			       (FORK_CHAIN_DEPTH + 1) * sizeof(*areas[i]));
		if ((old_policy >= 0 && process_region_cow(policy)) ||
		    !fork_calls_preserved() || !fork_chain_generation(areas, 0))
			ok = 0;
	}
	if (old_policy >= 0)
		(void)process_region_cow(old_policy);
	(void)munmap(areas[2], page_size);
	free(areas[1]);
	if (!ok)
		ksft_print_msg("depth-16 fork chain failed\n");
	return ok;
}

static int exec_child(const char *program, int shared_vm)
{
	char *const args[] = { "nommu-svm-exec", "--exec-argv-child",
			       "argument with spaces", "", NULL };
	char *const env[] = { "SVM_TEST_ENV=EnvValueOK", "PATH=/usr/bin:/bin", NULL };
	int status = 0;
	pid_t pid = shared_vm ? vfork() : fork();

	if (!pid) {
		execve(program, args, env);
		_exit(127);
	}
	return pid > 0 && waitpid(pid, &status, 0) == pid &&
		WIFEXITED(status) && WEXITSTATUS(status) == 42;
}

static int clone_return_status(void *arg)
{
	return svm_test_load(arg);
}

static int clone_waitpid(void)
{
	const size_t stack_size = 64 * 1024;
	unsigned int child_status = 37;
	char *stack = mmap(NULL, stack_size, PROT_READ | PROT_WRITE,
			   MAP_PRIVATE | MAP_ANONYMOUS | MAP_STACK, -1, 0);
	int status = 0, ok;
	pid_t pid;

	if (stack == MAP_FAILED)
		return 0;
	pid = clone(clone_return_status, stack + stack_size,
		    CLONE_VM | CLONE_VFORK | SIGCHLD, &child_status);
	ok = pid > 0 && waitpid(pid, &status, 0) == pid &&
		WIFEXITED(status) && WEXITSTATUS(status) == child_status;
	if (!ok)
		ksft_print_msg("clone callback: pid=%ld status=%#x errno=%d\n",
			       (long)pid, status, errno);
	(void)munmap(stack, stack_size);
	return ok;
}

static int spawn_child(void *program)
{
	char *args[3];
	int status = 0;
	pid_t pid;

	args[0] = program;
	args[1] = "--exec-child";
	args[2] = NULL;
	if (posix_spawn(&pid, program, NULL, NULL, args, environ))
		return 1;
	return waitpid(pid, &status, 0) != pid || !WIFEXITED(status) ||
		WEXITSTATUS(status) != 42;
}

static void *thread_spawn(void *program)
{
	return (void *)(long)spawn_child(program);
}

static int spawn_on_thread_stack(char *program)
{
	pthread_t thread;
	void *result;

	return !pthread_create(&thread, NULL, thread_spawn, program) &&
		!pthread_join(thread, &result) && !result;
}

static void *fork_from_thread_worker(void *token)
{
	static char child_token;
	pthread_key_t key = *(pthread_key_t *)token;
	int status = 0;
	pid_t pid;
	int ok;

	if (pthread_getspecific(key) || pthread_setspecific(key, token))
		return NULL;

	process_tls = 107;
	process_global = 109;
	pid = fork();
	if (!pid) {
		ok = svm_test_load(&process_tls) == 107 &&
			svm_test_load(&process_global) == 109 &&
			pthread_getspecific(key) == token;
		process_tls = 113;
		process_global = 127;
		_exit(!(ok && svm_test_load(&process_tls) == 113 &&
			svm_test_load(&process_global) == 127 &&
			!pthread_setspecific(key, &child_token) &&
			pthread_getspecific(key) == &child_token));
	}
	ok = pid > 0 && waitpid(pid, &status, 0) == pid &&
		WIFEXITED(status) && !WEXITSTATUS(status);
	ok &= svm_test_load(&process_tls) == 107 &&
		svm_test_load(&process_global) == 109 &&
		pthread_getspecific(key) == token;
	return ok ? token : NULL;
}

static int fork_from_thread(void)
{
	static pthread_key_t key;
	pthread_t thread;
	void *result = NULL;
	unsigned int main_tls = process_tls;
	int ok;

	if (pthread_key_create(&key, NULL))
		return 0;
	ok = !pthread_create(&thread, NULL, fork_from_thread_worker, &key) &&
		!pthread_join(thread, &result) && result == &key &&
		process_tls == main_tls && !pthread_getspecific(key);
	return !pthread_key_delete(key) && ok;
}

struct pthread_self_check {
	pthread_barrier_t ready;
	pthread_t thread;
	pthread_t creator;
};

static void *verify_pthread_self(void *arg)
{
	static const char name[] = "svm-thread";
	struct pthread_self_check *check = arg;
	char via_prctl[16], via_self[16];
	pthread_t self = pthread_self();

	pthread_barrier_wait(&check->ready);
	if (!pthread_equal(self, check->thread) ||
	    pthread_equal(self, check->creator) || pthread_kill(self, 0) ||
	    pthread_setname_np(self, name) || prctl(PR_GET_NAME, via_prctl) ||
	    pthread_getname_np(self, via_self, sizeof(via_self)) ||
	    strcmp(name, via_prctl) || strcmp(name, via_self))
		return NULL;
	return check;
}

static int pthread_self_calls(void)
{
	struct pthread_self_check check = { .creator = pthread_self() };
	void *result = NULL;
	int rc;

	if (pthread_barrier_init(&check.ready, NULL, 2))
		return 0;
	rc = pthread_create(&check.thread, NULL, verify_pthread_self, &check);
	if (!rc) {
		pthread_barrier_wait(&check.ready);
		rc = pthread_join(check.thread, &result);
	}
	pthread_barrier_destroy(&check.ready);
	return !rc && result == &check;
}

static void *cancel_self_worker(void *unused)
{
	(void)unused;
	if (!pthread_cancel(pthread_self()))
		pthread_testcancel();
	return NULL;
}

static int pthread_cancel_self(void)
{
	pthread_t thread;
	void *result;

	return !pthread_create(&thread, NULL, cancel_self_worker, NULL) &&
		!pthread_join(thread, &result) && result == PTHREAD_CANCELED;
}

static void *join_main_worker(void *handle)
{
	int error = pthread_join(*(pthread_t *)handle, NULL);

	if (error)
		ksft_print_msg("pthread_join of the initial thread: %s\n", strerror(error));
	_exit(error != 0);
}

static int exit_main_thread(void)
{
	static pthread_t main_handle;
	pthread_t worker;

	alarm(22);
	main_handle = pthread_self();
	if (pthread_create(&worker, NULL, join_main_worker, &main_handle))
		return 1;
	/* As in the ARM fixture, let the worker enter pthread_join first. */
	usleep(100000);
	pthread_exit(NULL);
}

static int run_thread_case(const char *program, char *mode)
{
	char *const args[] = { "nommu-svm-pthread", mode, NULL };
	char *const env[] = { "PATH=/usr/bin:/bin", NULL };
	int status;
	pid_t pid = fork();

	if (!pid) {
		execve(program, args, env);
		_exit(127);
	}
	if (pid < 0 || waitpid(pid, &status, 0) != pid) {
		ksft_print_msg("could not wait for %s: %m\n", mode);
		return 0;
	}
	if (status)
		ksft_print_msg("%s wait status: %#x\n", mode, status);
	return !status;
}

static void *verify_new_thread_tls(void *token)
{
	if (svm_test_load(&process_tls))
		return NULL;
	process_tls = 137;
	return svm_test_load(&process_tls) == 137 ? token : NULL;
}

static int pthread_after_fork(void)
{
	static char token;
	unsigned int parent_tls = process_tls;
	int status = 0;
	pid_t pid;
	int i;

	process_tls = 131;
	pid = fork();
	if (!pid) {
		for (i = 0; i < 2; i++) {
			pthread_t thread;
			void *result;

			if (pthread_create(&thread, NULL, verify_new_thread_tls, &token) ||
			    pthread_join(thread, &result) || result != &token ||
			    svm_test_load(&process_tls) != 131)
				_exit(1);
		}
		_exit(0);
	}
	i = pid > 0 && waitpid(pid, &status, 0) == pid &&
		WIFEXITED(status) && !WEXITSTATUS(status) &&
		svm_test_load(&process_tls) == 131;
	process_tls = parent_tls;
	return i;
}

static int spawn_on_clone_stack(char *program)
{
	const size_t size = 1024 * 1024;
	void *stack = malloc(size);
	int status = 0, ok;
	pid_t pid;

	if (!stack)
		return 0;
	pid = clone(spawn_child, (char *)stack + size, CLONE_VM | SIGCHLD, program);
	ok = pid > 0 && waitpid(pid, &status, 0) == pid &&
		WIFEXITED(status) && !WEXITSTATUS(status);
	free(stack);
	return ok;
}

struct access_bits {
	unsigned int mode : 4;
	unsigned int bit4 : 1;
	unsigned int bit5 : 1;
	unsigned int bit6 : 1;
	unsigned int bit7 : 1;
};

static struct access_bits access_bits_slots[3];

__attribute__((noipa))
static int access_bits_match(const struct access_bits *bits, unsigned int value)
{
	unsigned char byte;

	memcpy(&byte, bits, sizeof(byte));
	return byte == value && bits->mode == (value & 15) &&
		bits->bit4 == ((value >> 4) & 1) && bits->bit5 == ((value >> 5) & 1) &&
		bits->bit6 == ((value >> 6) & 1) && bits->bit7 == ((value >> 7) & 1);
}

static int access_bits_roundtrip(struct access_bits *bits)
{
	int ok;

	memset(bits, 0, sizeof(*bits));
	ok = access_bits_match(bits, 0x00);
	bits->mode = 10;
	ok &= access_bits_match(bits, 0x0a);
	bits->bit4 = 1;
	ok &= access_bits_match(bits, 0x1a);
	bits->bit5 = 1;
	ok &= access_bits_match(bits, 0x3a);
	bits->bit6 = 1;
	ok &= access_bits_match(bits, 0x7a);
	bits->bit7 = 1;
	ok &= access_bits_match(bits, 0xfa);
	bits->bit4 = 0;
	ok &= access_bits_match(bits, 0xea);
	bits->bit6 = 0;
	ok &= access_bits_match(bits, 0xaa);
	bits->bit5 = 0;
	ok &= access_bits_match(bits, 0x8a);
	bits->bit7 = 0;
	ok &= access_bits_match(bits, 0x0a);
	bits->mode = 5;
	return ok && access_bits_match(bits, 0x05);
}

__attribute__((noipa))
static int access_bits_global(unsigned int slot)
{
	int ok;

	memset(&access_bits_slots[slot], 0, sizeof(access_bits_slots[slot]));
	access_bits_slots[slot].mode = 10;
	ok = access_bits_match(&access_bits_slots[slot], 0x0a);
	access_bits_slots[slot].bit4 = 1;
	ok &= access_bits_match(&access_bits_slots[slot], 0x1a);
	access_bits_slots[slot].bit6 = 1;
	ok &= access_bits_match(&access_bits_slots[slot], 0x5a);
	access_bits_slots[slot].bit4 = 0;
	return ok && access_bits_match(&access_bits_slots[slot], 0x4a);
}

static int bitfield_accesses(unsigned int slot)
{
	struct access_bits stack, *heap;
	int ok;

	if (sizeof(stack) != sizeof(unsigned int))
		return 0;
	heap = malloc(sizeof(*heap));
	if (!heap)
		return 0;
	ok = access_bits_roundtrip(&stack);
	ok &= access_bits_roundtrip(heap);
	ok &= access_bits_global(slot % 3U);
	free(heap);
	return ok;
}

int main(int argc, char **argv)
{
	int arm_svm = argc == 2 && !strcmp(argv[1], "--arm-svm");

	if (argc == 4 && !strcmp(argv[1], "--exec-argv-child")) {
		const char *value = getenv("SVM_TEST_ENV");

		return !strcmp(argv[0], "nommu-svm-exec") &&
		       !strcmp(argv[2], "argument with spaces") && !argv[3][0] &&
		       value && !strcmp(value, "EnvValueOK") &&
		       environ[0] && environ[1] && !environ[2] &&
		       !svm_test_load(&process_global) &&
		       !svm_test_load(&process_tls) ? 42 : 43;
	}
	if (argc == 2 && !strcmp(argv[1], "--pthread-cancel-self")) {
		alarm(22);
		return !pthread_cancel_self();
	}
	if (argc == 2 && !strcmp(argv[1], "--pthread-join-initial"))
		return exit_main_thread();
	if (argc == 2 && !strcmp(argv[1], "--exec-child")) {
		/* New libc/TLS and zeroed ELF storage must replace the old mm. */
		return !svm_test_load(&process_global) && !svm_test_load(&process_tls) ? 42 : 43;
	}
	if (argc != 1 && !arm_svm)
		return 2;
	/* Allow both bounded pthread cases to run on the emulated MPU. */
	alarm(arm_svm ? 90 : 20);
	ksft_print_header();
	ksft_set_plan(arm_svm ? 17 : 18);
	timed_result(allocator_resize(), "calloc and realloc preserve instrumented heap access\n");
	timed_result(private_fork(), "libc fork isolates heap/global/stack/TLS\n");
	timed_result(fork_chain_modes(),
			 "depth-16 fork preserves private snapshots\n");
	timed_result(exec_child(argv[0], 0),
			 "fork child exec copies argv/env and resets ELF/TLS\n");
	timed_result(clone_waitpid() && exec_child(argv[0], 1),
			 "clone callback exit status and vfork exec\n");
	timed_result(spawn_on_thread_stack(argv[0]), "posix_spawn from pthread stack\n");
	timed_result(fork_from_thread(), "fork from pthread keeps child and parent TLS\n");
	if (arm_svm)
		timed_result(signal_frame_fork_cow(),
				 "fork preserves sibling signal-frame stack under CoW\n");
	else
		ksft_test_result_skip("ARM-only signal-frame CoW case\n");
	timed_result(pthread_self_calls(), "pthread self handle and thread name\n");
	timed_result(run_thread_case(argv[0], "--pthread-join-initial"),
			 "pthread joins the initial thread after pthread_exit\n");
	timed_result(run_thread_case(argv[0], "--pthread-cancel-self"),
			 "pthread honors a deferred self-cancel\n");
	timed_result(pthread_after_fork(), "fork child creates threads with independent TLS\n");
	timed_result(!svm_test_pointer_identity(), "instrumented global pointer identity\n");
	timed_result(!svm_test_ptrdiff(), "pointer subtraction after compiler PHI joins\n");
	/* ARM era 2 needs a distinct TCB for CLONE_VM. */
	if (!arm_svm)
		timed_result(spawn_on_clone_stack(argv[0]),
			     "posix_spawn from CLONE_VM stack\n");
	timed_result(signal_longjmp(),
		     "siglongjmp after SIGUSR1 and unmapped SVM access\n");
	timed_result(signal_return_refault(),
			 "SIGSEGV handler return refaults on unmapped SVM access\n");
	timed_result(bitfield_accesses(argc),
			 "bitfield writes preserve adjacent fields and byte representation\n");
	ksft_finished();
}
