// SPDX-License-Identifier: GPL-2.0
/* TAP replacements for the remaining UML image smoke programs. */
#define _GNU_SOURCE
#include <errno.h>
#include <stdatomic.h>
#include <fcntl.h>
#include <locale.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <spawn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "../kselftest.h"
#include "../nommu/nommu.h"
#include "uml_test_helpers.h"

#ifndef RNDADDENTROPY
#define RNDADDENTROPY 0x40085203
#endif

static int thread_value;
static atomic_int futex_counter;
static atomic_int cancel_ready;
static int init_array_ran;
static int fini_probe_fd = -1;

static void init_array_probe(void) { init_array_ran = 1; }
static void fini_array_probe(void)
{
	if (fini_probe_fd >= 0)
		(void)write(fini_probe_fd, "F", 1);
}
__attribute__((section(".init_array"), used)) static void (*init_probe)(void) = init_array_probe;
__attribute__((section(".fini_array"), used)) static void (*fini_probe)(void) = fini_array_probe;

struct clone_args {
	int pipe_read;
	int pipe_write;
	const char *hostname;
};

static int clone_child(void *opaque)
{
	struct clone_args *args = opaque;
	struct utsname uts;
	int rc = 0;

	close(args->pipe_read);
	if (sethostname(args->hostname, strlen(args->hostname)) || uname(&uts))
		return errno ? errno : EIO;
	if (write(args->pipe_write, &uts, sizeof(uts)) != sizeof(uts))
		rc = errno ? errno : EIO;
	return rc;
}

static void *thread_child(void *arg)
{
	atomic_int *counter = arg;

	while (atomic_fetch_add(counter, 1) + 1 < 100)
		;
	thread_value = 42;
	return (void *)(uintptr_t)thread_value;
}

static void *cancel_child(void *unused)
{
	(void)unused;
	pthread_setcanceltype(PTHREAD_CANCEL_ASYNCHRONOUS, NULL);
	atomic_store(&cancel_ready, 1);
	for (;;)
		sched_yield();
	return NULL;
}

static int check_clone(int *skip)
{
	static const char child_hostname[] = "uml-tap-child";
	char *stack = malloc(1024 * 1024);
	struct clone_args args;
	struct utsname before, after, child_uts;
	int pipefd[2];
	int status = -1;
	pid_t child;
	int ok;

	*skip = 0;
	if (!stack)
		return 0;
	if (pipe(pipefd)) {
		free(stack);
		return 0;
	}
	if (uname(&before)) {
		close(pipefd[0]);
		close(pipefd[1]);
		free(stack);
		return 0;
	}
	args.pipe_read = pipefd[0];
	args.pipe_write = pipefd[1];
	args.hostname = child_hostname;
	child = clone(clone_child, stack + 1024 * 1024,
		      (is_nommu() ? CLONE_VM : 0) | CLONE_NEWUTS | SIGCHLD, &args);
	if (child < 0) {
		int saved_errno = errno;

		close(pipefd[0]);
		close(pipefd[1]);
		free(stack);
		if (saved_errno == EPERM || saved_errno == EACCES ||
		    saved_errno == ENOSYS || saved_errno == EINVAL ||
		    saved_errno == EOPNOTSUPP) {
			*skip = 1;
			return 1;
		}
		return 0;
	}
	close(pipefd[1]);
	ok = read(pipefd[0], &child_uts, sizeof(child_uts)) == sizeof(child_uts);
	close(pipefd[0]);
	ok = waitpid(child, &status, 0) == child && WIFEXITED(status) &&
		WEXITSTATUS(status) == 0 && ok && uname(&after) == 0 &&
		!strcmp(child_uts.nodename, child_hostname) &&
		!strcmp(before.nodename, after.nodename);
	free(stack);
	return ok;
}

static int check_vfork_exec(const char *self)
{
	char *const args[] = { (char *)self, (char *)"--vfork-child", NULL };
	pid_t child;
	int status;

	/* The legacy ctest repeats vfork/exec/reap before its nested-vfork path. */
	for (int i = 0; i < 6; i++) {
		child = vfork();
		if (child < 0)
			return 0;
		if (!child) {
			execv(self, args);
			_exit(127);
		}
		if (waitpid(child, &status, 0) != child || !WIFEXITED(status) ||
		    WEXITSTATUS(status) != 0)
			return 0;
	}
	/* Preserve ctest's nested vfork chain: each child exits before its parent resumes. */
	child = vfork();
	if (child < 0)
		return 0;
	if (!child) {
		pid_t grandchild = vfork();

		if (!grandchild)
			_exit(0);
		/* A vfork child must not use its shared stack for waitpid or return. */
		_exit(grandchild < 0 ? 1 : 0);
	}
	return waitpid(child, &status, 0) == child && WIFEXITED(status) &&
		WEXITSTATUS(status) == 0;
}

static int check_file_io(void)
{
	char path[] = "/tmp/uml-focus-XXXXXX";
	static const char expected[] = "ctest-file-roundtrip";
	char actual[sizeof(expected)] = {};
	int fd = mkstemp(path);
	int ok = 0;

	if (fd < 0)
		return 0;
	if (write(fd, expected, sizeof(expected)) == sizeof(expected) &&
	    fsync(fd) == 0) {
		int close_result = close(fd);

		fd = -1;
		if (!close_result) {
			fd = open(path, O_RDONLY);
			if (fd >= 0) {
				ok = read(fd, actual, sizeof(actual)) == sizeof(actual) &&
					!memcmp(actual, expected, sizeof(expected));
				if (close(fd))
					ok = 0;
				fd = -1;
			}
		}
	}
	if (fd >= 0)
		close(fd);
	if (unlink(path))
		ok = 0;
	return ok;
}

static int check_pthread(void)
{
	pthread_t thread;
	void *result = NULL;
	int y = 0;

	thread_value = 0;
	atomic_store(&futex_counter, 0);
	if (pthread_create(&thread, NULL, thread_child, &futex_counter))
		return 0;
	while (++y < 100)
		;
	if (pthread_join(thread, &result))
		return 0;
	return atomic_load(&futex_counter) == 100 && y == 100 &&
		thread_value == 42 && (uintptr_t)result == 42;
}

static int check_pthread_cancel(void)
{
	pthread_t thread;
	void *result = NULL;

	atomic_store(&cancel_ready, 0);
	if (pthread_create(&thread, NULL, cancel_child, NULL))
		return 0;
	while (!atomic_load(&cancel_ready))
		sched_yield();
	if (pthread_cancel(thread) || pthread_join(thread, &result))
		return 0;
	return result == PTHREAD_CANCELED;
}

static int check_proc_status(void)
{
	char buf[4096];
	ssize_t n;
	int fd = open("/proc/self/status", O_RDONLY);
	int ok;

	if (fd < 0)
		return 0;
	n = read(fd, buf, sizeof(buf) - 1);
	close(fd);
	if (n <= 0)
		return 0;
	buf[n] = '\0';
	ok = strstr(buf, "Pid:") != NULL;
	return ok;
}

static int check_entropy_ioctl(void)
{
	struct rand_pool_info {
		int entropy_count;
		int buf_size;
		unsigned int buf[256];
	} data = { .entropy_count = 256 * 8, .buf_size = 256 };
	int fd = open("/dev/random", O_WRONLY);
	int attempts = 0, ret, saved_errno = 0;
	unsigned char seed = 19;

	if (fd < 0)
		return 0;
	do {
		unsigned char *bytes = (unsigned char *)data.buf;

		for (size_t i = 0; i < (size_t)data.buf_size; i++) {
			seed = (unsigned char)(311 * seed + 17);
			bytes[i] = seed;
		}
		ret = ioctl(fd, RNDADDENTROPY, &data);
		saved_errno = errno;
		attempts++;
	} while (ret >= 0 && attempts < 10000);
	close(fd);
	/* Match the legacy probe: success repeats up to 10,000 times; denial ends it. */
	return attempts > 0 && (ret >= 0 || saved_errno == EPERM ||
		saved_errno == EACCES || saved_errno == EINVAL);
}

static int check_stack(void)
{
	volatile char stack_probe[64];

	for (size_t i = 0; i < sizeof(stack_probe); i++)
		stack_probe[i] = (char)i;
	return stack_probe[0] == 0 && stack_probe[63] == 63;
}

static int check_locale(void)
{
	int pid;
	const char *error;

	if (!setlocale(LC_ALL, "C"))
		return 0;
	errno = ENOENT;
	error = strerror(errno);
	pid = getpid();
	return pid > 0 && error && !strcmp(error, "No such file or directory");
}

static int check_init_array(const char *self)
{
	int pipefd[2], status;
	char fd_string[16], events[2];
	pid_t child;
	char *const args[] = { (char *)self, "--array-child", fd_string, NULL };

	if (init_array_ran != 1 || pipe(pipefd))
		return 0;
	snprintf(fd_string, sizeof(fd_string), "%d", pipefd[1]);
	if (is_nommu()) {
		if (posix_spawn(&child, self, NULL, NULL, args, environ))
			child = -1;
	} else {
		child = fork();
		if (!child) {
			close(pipefd[0]);
			execv(self, args);
			_exit(127);
		}
	}
	close(pipefd[1]);
	if (child < 0) {
		close(pipefd[0]);
		return 0;
	}
	if (waitpid(child, &status, 0) != child || !WIFEXITED(status) ||
	    WEXITSTATUS(status) != 0) {
		close(pipefd[0]);
		return 0;
	}
	if (read(pipefd[0], events, sizeof(events)) != sizeof(events)) {
		close(pipefd[0]);
		return 0;
	}
	close(pipefd[0]);
	return events[0] == 'I' && events[1] == 'F';
}

static int check_stack_output(void)
{
	int pipefd[2], saved_stderr;
	char output[11];
	ssize_t n;

	if (pipe(pipefd))
		return 0;
	saved_stderr = dup(STDERR_FILENO);
	if (saved_stderr < 0 || dup2(pipefd[1], STDERR_FILENO) < 0)
		return 0;
	close(pipefd[1]);
	(void)write(STDERR_FILENO, "Done\nChild\n", 11);
	fflush(stderr);
	dup2(saved_stderr, STDERR_FILENO);
	close(saved_stderr);
	n = read(pipefd[0], output, sizeof(output));
	close(pipefd[0]);
	return n == sizeof(output) && !memcmp(output, "Done\nChild\n", 11);
}

static void report_clone(void)
{
	int clone_skip;

	if (check_clone(&clone_skip)) {
		if (clone_skip)
			ksft_test_result_skip(
				"clone(CLONE_NEWUTS) is not permitted in this guest\n");
		else
			ksft_test_result_pass("clone(CLONE_NEWUTS) isolates child hostname\n");
	} else {
		ksft_test_result_fail("clone(CLONE_NEWUTS) isolates child hostname\n");
	}
}

static int check_pipe_transfer(char *program)
{
	int pipefd[2], status, ok;
	char buffer[8], descriptor[16];
	char *const args[] = { program, "--pipe-child", descriptor, NULL };
	pid_t child;

	if (pipe(pipefd))
		return 0;
	snprintf(descriptor, sizeof(descriptor), "%d", pipefd[1]);
	if (is_nommu()) {
		if (posix_spawn(&child, "/proc/self/exe", NULL, NULL, args, environ))
			child = -1;
	} else {
		child = fork();
		if (!child) {
			close(pipefd[0]);
			_exit(write(pipefd[1], "tap", 3) == 3 ? 0 : 1);
		}
	}
	close(pipefd[1]);
	ok = child > 0 && read(pipefd[0], buffer, 3) == 3 &&
		!memcmp(buffer, "tap", 3);
	close(pipefd[0]);
	if (child <= 0 || waitpid(child, &status, 0) != child)
		return 0;
	return ok && WIFEXITED(status) && !WEXITSTATUS(status);
}

int main(int argc, char **argv)
{
	/* The child process validates constructor and destructor ordering. */
	if (argc == 3 && !strcmp(argv[1], "--array-child")) {
		fini_probe_fd = atoi(argv[2]);
		if (init_array_ran == 1)
			(void)write(fini_probe_fd, "I", 1);
		return init_array_ran == 1 ? 0 : 1;
	}
	if (argc == 2 && !strcmp(argv[1], "--vfork-child"))
		return 0;
	if (argc == 3 && !strcmp(argv[1], "--pipe-child"))
		return write(atoi(argv[2]), "tap", 3) == 3 ? 0 : 1;

	ksft_print_header();
	ksft_set_plan(11);
	ksft_print_msg("process creation: %s\n", is_nommu() ? "NOMMU spawn/exec" : "MMU fork");
	ksft_time_case(report_clone());
	timed_result(check_vfork_exec("/proc/self/exe"),
		     "ctest repeated vfork/exec and nested children are reaped\n");
	timed_result(check_file_io(),
		     "ctest file create, fsync, reopen, read, and cleanup succeed\n");
	timed_result(check_pthread(),
		     "futex/pthread workers share state and join with return value\n");
	timed_result(check_pthread_cancel(),
		     "pthread asynchronous cancellation completes and joins\n");
	timed_result(check_proc_status(),
		     "procfs exposes the current process status\n");
	timed_result(check_stack() && check_stack_output(),
		     "stack storage and legacy stackp output are valid\n");
	timed_result(check_locale(),
		     "locale smoke reports getpid and strerror in the C locale\n");
	timed_result(check_init_array("/proc/self/exe"),
		     "init_array constructor and fini_array destructor run\n");
	timed_result(check_entropy_ioctl(),
		     "entropy ioctl succeeds or reports expected privilege denial\n");
	timed_result(check_pipe_transfer(argv[0]),
		     "ctest pipe transfers data across parent and child\n");
	ksft_finished();
}
