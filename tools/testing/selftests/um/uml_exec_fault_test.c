// SPDX-License-Identifier: GPL-2.0
/* Exercise the first instruction fetch through an indirect x86-64 call. */
#define _GNU_SOURCE
#include <sys/mman.h>

#include "uml_test_helpers.h"

extern long call_through_rax(void *target);
asm(".pushsection .text\n"
	".type call_through_rax, @function\n"
	"call_through_rax:\n"
	"mov %rdi, %rax\n"
	"sub $8, %rsp\n"
	"call *%rax\n"
	"add $8, %rsp\n"
	"ret\n"
	".size call_through_rax, .-call_through_rax\n"
	".popsection");

int main(void)
{
	/* mov $90, %eax; ret */
	const unsigned char code[] = { 0xb8, 0x5a, 0, 0, 0, 0xc3 };
	void *target;
	long result;
	int fd;

	ksft_print_header();
	if (is_nommu())
		ksft_exit_skip("requires demand paging\n");
	fd = memfd_create("uml-exec-fault", MFD_CLOEXEC);
	if (fd == -1 && errno == ENOSYS)
		ksft_exit_skip("memfd_create unavailable\n");
	if (fd == -1)
		ksft_exit_fail_perror("memfd_create");
	if (write(fd, code, sizeof(code)) != sizeof(code))
		ksft_exit_fail_perror("write");
	target = mmap(NULL, sizeof(code), PROT_READ | PROT_EXEC, MAP_PRIVATE,
		      fd, 0);
	if (target == MAP_FAILED)
		ksft_exit_fail_perror("mmap");
	close(fd);

	result = call_through_rax(target);
	munmap(target, sizeof(code));

	ksft_set_plan(1);
	ksft_test_result(result == 90,
			 "indirect call after lazy instruction fetch (returned %ld)\n",
			 result);
	ksft_finished();
}
