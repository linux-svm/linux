// SPDX-License-Identifier: GPL-2.0-only
/* Exercise libc fork/exec; external loads prevent constant-folded checks. */
#define _GNU_SOURCE
#include <pthread.h>
#include <sched.h>
#include <setjmp.h>
#include <signal.h>
#include <spawn.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

#include "../kselftest.h"
#include "nommu_svm_user.h"

static unsigned int process_global;
static __thread unsigned int process_tls;
static sigjmp_buf process_jump;
static struct sigaction process_action;
static int process_signal_pipe;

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

static int private_fork(void)
{
	unsigned int stack = 17;
	unsigned int *heap = malloc(sizeof(*heap));
	int child_to_parent[2], parent_to_child[2], status = 0;
	char byte;
	pid_t pid;
	int ok;

	if (!heap)
		return 0;
	if (pipe(child_to_parent) || pipe(parent_to_child))
		return 0;
	*heap = 23;
	process_global = 31;
	process_tls = 47;
	pid = fork();
	if (!pid) {
		alarm(10);
		ok = svm_test_load(&stack) == 17 && svm_test_load(heap) == 23 &&
			svm_test_load(&process_global) == 31 &&
			svm_test_load(&process_tls) == 47;
		stack = 53;
		*heap = 59;
		process_global = 61;
		process_tls = 67;
		byte = ok;
		ok &= write(child_to_parent[1], &byte, 1) == 1;
		ok &= read(parent_to_child[0], &byte, 1) == 1;
		ok &= svm_test_load(&stack) == 53 && svm_test_load(heap) == 59 &&
			svm_test_load(&process_global) == 61 &&
			svm_test_load(&process_tls) == 67;
		free((void *)heap);
		_exit(!ok);
	}
	ok = pid > 0;
	if (ok) {
		ok = read(child_to_parent[0], &byte, 1) == 1 && byte == 1 &&
			svm_test_load(&stack) == 17 && svm_test_load(heap) == 23 &&
			svm_test_load(&process_global) == 31 &&
			svm_test_load(&process_tls) == 47;
		stack = 71;
		*heap = 73;
		process_global = 79;
		process_tls = 83;
		ok &= write(parent_to_child[1], &byte, 1) == 1;
		ok &= waitpid(pid, &status, 0) == pid && WIFEXITED(status) &&
			!WEXITSTATUS(status);
		ok &= svm_test_load(&stack) == 71 && svm_test_load(heap) == 73 &&
			svm_test_load(&process_global) == 79 &&
			svm_test_load(&process_tls) == 83;
	}
	close(child_to_parent[0]);
	close(child_to_parent[1]);
	close(parent_to_child[0]);
	close(parent_to_child[1]);
	free((void *)heap);
	return ok;
}

static int exec_child(const char *program)
{
	int status = 0;
	pid_t pid = fork();

	if (!pid) {
		execl(program, program, "--exec-child", NULL);
		_exit(127);
	}
	return pid > 0 && waitpid(pid, &status, 0) == pid &&
		WIFEXITED(status) && WEXITSTATUS(status) == 42;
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

int main(int argc, char **argv)
{
	if (argc == 2 && !strcmp(argv[1], "--exec-child")) {
		/* New libc/TLS and zeroed ELF storage must replace the old mm. */
		return !svm_test_load(&process_global) && !svm_test_load(&process_tls) ? 42 : 43;
	}
	alarm(20);
	ksft_print_header();
	ksft_set_plan(6);
	ksft_test_result(private_fork(), "libc fork isolates heap/global/stack/TLS\n");
	ksft_test_result(exec_child(argv[0]), "fork child exec installs fresh ELF/TLS\n");
	ksft_test_result(spawn_on_thread_stack(argv[0]), "posix_spawn from pthread stack\n");
	ksft_test_result(spawn_on_clone_stack(argv[0]), "posix_spawn from CLONE_VM stack\n");
	ksft_test_result(signal_longjmp(), "siglongjmp after SIGUSR1 and unmapped SVM access\n");
	ksft_test_result(signal_return_refault(),
			 "SIGSEGV handler return refaults on unmapped SVM access\n");
	ksft_finished();
}
