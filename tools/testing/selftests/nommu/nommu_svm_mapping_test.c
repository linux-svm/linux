// SPDX-License-Identifier: GPL-2.0-only
/* Syscall-level mapping regressions adapted from nommu_swmmu_test.c. */
#define _GNU_SOURCE
#include <errno.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/sysinfo.h>
#include <sys/wait.h>
#include <unistd.h>

#ifndef MADV_WIPEONFORK
#include <asm/mman.h>
#endif

#include "../kselftest_time.h"
#include "nommu.h"

static size_t page_size;
static int nommu;

static uint64_t *new_mapping(size_t pages)
{
	return mmap(NULL, page_size * pages, PROT_READ | PROT_WRITE,
		    MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
}

static int mapped_buffer_roundtrip(int file)
{
	unsigned char *source, *dest;
	char path[] = "/tmp/svm-mapped-io.XXXXXX";
	int fds[2], ok = 0;
	size_t i;
	const size_t length = 256;

	if (file) {
		fds[0] = mkstemp(path);
		if (fds[0] < 0)
			return 0;
		fds[1] = fds[0];
		if (unlink(path)) {
			close(fds[0]);
			return 0;
		}
	} else if (pipe(fds)) {
		return 0;
	}

	source = (unsigned char *)new_mapping(1);
	if (source == MAP_FAILED)
		goto close_fds;
	dest = (unsigned char *)new_mapping(1);
	if (dest == MAP_FAILED)
		goto unmap_source;
	for (i = 0; i < length; i++)
		source[i] = (unsigned char)(i * 37 + 7);

	if (write(fds[1], source, length) != length ||
	    (file && lseek(fds[0], 0, SEEK_SET) != 0) ||
	    read(fds[0], dest, length) != length)
		goto unmap;
	for (i = 0; i < length; i++)
		if (dest[i] != (unsigned char)(i * 37 + 7))
			goto unmap;
	ok = 1;

unmap:
	if (munmap(dest, page_size))
		ok = 0;
unmap_source:
	if (munmap(source, page_size))
		ok = 0;
close_fds:
	close(fds[0]);
	if (!file)
		close(fds[1]);
	return ok;
}

static int child_ok(pid_t pid)
{
	int status;
	pid_t waited;

	if (pid <= 0)
		return 0;
	do {
		waited = waitpid(pid, &status, 0);
	} while (waited < 0 && errno == EINTR);
	return waited == pid &&
		WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

static int shrink_preserves_data(void)
{
	uint64_t *base = new_mapping(2), *shrunk;
	int ok;

	if (base == MAP_FAILED)
		return 0;
	base[0] = UINT64_C(0x1122334455667788);
	shrunk = mremap(base, page_size * 2, page_size, 0);
	if (shrunk == MAP_FAILED) {
		munmap(base, page_size * 2);
		return 0;
	}
	ok = shrunk == base && shrunk[0] == UINT64_C(0x1122334455667788);
	return !munmap(shrunk, page_size) && ok;
}

static int middle_split_preserves_data(void)
{
	uint64_t *base = new_mapping(3);
	int ok;

	if (base == MAP_FAILED)
		return 0;
	base[0] = 1234;
	base[page_size * 2 / sizeof(*base)] = 5678;
	if (munmap((char *)base + page_size, page_size)) {
		munmap(base, page_size * 3);
		return 0;
	}
	ok = base[0] == 1234 &&
		base[page_size * 2 / sizeof(*base)] == 5678;
	if (munmap(base, page_size))
		ok = 0;
	if (munmap((char *)base + page_size * 2, page_size))
		return 0;
	return ok;
}

static int tail_trim_preserves_data(void)
{
	uint64_t *base = new_mapping(2);
	int ok;

	if (base == MAP_FAILED)
		return 0;
	base[0] = 1234;
	if (munmap((char *)base + page_size, page_size)) {
		munmap(base, page_size * 2);
		return 0;
	}
	ok = base[0] == 1234;
	return !munmap(base, page_size) && ok;
}

static int expand_preserves_data(void)
{
	uint64_t *base = new_mapping(1), *expanded;
	int ok;

	if (base == MAP_FAILED)
		return 0;
	base[0] = UINT64_C(0x1122334455667788);
	if (!nommu) {
		struct rlimit saved, limited;
		int error;

		/* Force ENOMEM without guest-wide memory pressure, then retry. */
		if (getrlimit(RLIMIT_AS, &saved))
			goto fail;
		limited = saved;
		limited.rlim_cur = 0;
		if (setrlimit(RLIMIT_AS, &limited))
			goto fail;
		expanded = mremap(base, page_size, page_size * 2, MREMAP_MAYMOVE);
		error = errno;
		if (setrlimit(RLIMIT_AS, &saved))
			ksft_exit_fail_msg("could not restore RLIMIT_AS: %s\n", strerror(errno));
		if (expanded != MAP_FAILED) {
			munmap(expanded, page_size * 2);
			return 0;
		}
		if (error != ENOMEM || base[0] != UINT64_C(0x1122334455667788))
			goto fail;
	}
	expanded = mremap(base, page_size, page_size * 2,
			  nommu ? 0 : MREMAP_MAYMOVE);
	if (expanded == MAP_FAILED) {
		ksft_print_msg("mremap expansion failed: errno=%d\n", errno);
		munmap(base, page_size);
		return 0;
	}
	ok = (!nommu || expanded == base) &&
		expanded[0] == UINT64_C(0x1122334455667788) &&
		expanded[page_size / sizeof(*expanded)] == 0;
	expanded[page_size / sizeof(*expanded)] =
		UINT64_C(0xaabbccddeeff0011);
	ok &= expanded[0] == UINT64_C(0x1122334455667788) &&
		expanded[page_size / sizeof(*expanded)] ==
		UINT64_C(0xaabbccddeeff0011);
	return !munmap(expanded, page_size * 2) && ok;
fail:
	munmap(base, page_size);
	return 0;
}

static int expand_then_trim_tail(void)
{
	uint64_t *base = new_mapping(1), *expanded;
	int ok;

	if (base == MAP_FAILED)
		return 0;
	base[0] = 1234;
	expanded = mremap(base, page_size, page_size * 2,
			  nommu ? 0 : MREMAP_MAYMOVE);
	if (expanded == MAP_FAILED) {
		munmap(base, page_size);
		return 0;
	}
	if (munmap((char *)expanded + page_size, page_size)) {
		munmap(expanded, page_size * 2);
		return 0;
	}
	ok = expanded[0] == 1234;
	return !munmap(expanded, page_size) && ok;
}

static int reject_partial_old_range(void)
{
	uint64_t *base = new_mapping(2), *result;
	int saved_errno, ok;

	if (base == MAP_FAILED)
		return 0;
	base[0] = 1234;
	errno = 0;
	result = mremap(base, page_size, page_size, 0);
	saved_errno = errno;
	ok = result == MAP_FAILED && saved_errno == EINVAL && base[0] == 1234;
	return !munmap(base, page_size * 2) && ok;
}

static int fixed_noreplace_keeps_existing_mapping(void)
{
	uint64_t *base = new_mapping(1), *replacement;
	int saved_errno, ok;

	if (base == MAP_FAILED)
		return 0;
	base[0] = 1234;
	errno = 0;
	replacement = mmap(base, page_size, PROT_READ | PROT_WRITE,
			   MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE,
			   -1, 0);
	saved_errno = errno;
	ok = replacement == MAP_FAILED && saved_errno == EEXIST &&
		base[0] == 1234;
	if (replacement != MAP_FAILED && replacement != base)
		munmap(replacement, page_size);
	return !munmap(base, page_size) && ok;
}

static int occupied_hint_keeps_existing_mapping(void)
{
	uint64_t *base = new_mapping(1), *hint;
	int ok;

	if (base == MAP_FAILED)
		return 0;
	base[0] = 1234;
	hint = mmap(base, page_size, PROT_READ | PROT_WRITE,
		    MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	if (hint == MAP_FAILED) {
		munmap(base, page_size);
		return 0;
	}
	ok = hint != base && base[0] == 1234;
	if (munmap(hint, page_size))
		ok = 0;
	return !munmap(base, page_size) && ok;
}

static int read_only_mapping_is_zero_filled(void)
{
	const uint64_t *base;
	int ok;

	base = mmap(NULL, page_size, PROT_READ,
		    MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	if (base == MAP_FAILED)
		return 0;
	ok = base[0] == 0;
	return !munmap((void *)base, page_size) && ok;
}

static int fixed_mapping_uses_free_hole(void)
{
	uint64_t *base = new_mapping(3), *fixed;
	int ok;

	if (base == MAP_FAILED)
		return 0;
	base[page_size / sizeof(*base)] = 1234;
	if (munmap(base, page_size)) {
		munmap(base, page_size * 3);
		return 0;
	}
	fixed = mmap(base, page_size, PROT_READ | PROT_WRITE,
		     MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
	ok = fixed == base && fixed[0] == 0 &&
		base[page_size / sizeof(*base)] == 1234;
	if (fixed != MAP_FAILED) {
		fixed[0] = 5678;
		ok &= fixed[0] == 5678;
		if (munmap(fixed, page_size))
			ok = 0;
	}
	return !munmap((char *)base + page_size, page_size * 2) && ok;
}

/* The old SWMMU test used a fixed 64-bit hint.  Reuse a released hole so
 * the same syscall contract can be checked on 32-bit ARM as well as UML.
 */
static int free_hint_reuses_hole(void)
{
	uint64_t *base = new_mapping(2), *hint;
	int ok;

	if (base == MAP_FAILED)
		return 0;
	base[page_size / sizeof(*base)] = 1234;
	if (munmap(base, page_size)) {
		munmap(base, page_size * 2);
		return 0;
	}
	hint = mmap(base, page_size, PROT_READ | PROT_WRITE,
		    MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	ok = hint == base && hint[0] == 0 &&
		base[page_size / sizeof(*base)] == 1234;
	if (hint != MAP_FAILED && munmap(hint, page_size))
		ok = 0;
	return !munmap((char *)base + page_size, page_size) && ok;
}

/* PROT_NONE must be accepted as a mapping and remain removable without
 * triggering a kernel fault.  Access checking belongs to a separate test.
 */
static int prot_none_mapping_can_unmap(void)
{
	void *base = mmap(NULL, page_size, PROT_NONE,
			  MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);

	return base != MAP_FAILED && !munmap(base, page_size);
}

static int overlap_expand_keeps_neighbor(void)
{
	uint64_t *large = new_mapping(4), *head, *expanded;
	int saved_errno, ok;

	if (large == MAP_FAILED)
		return 0;
	if (munmap(large, page_size)) {
		munmap(large, page_size * 4);
		return 0;
	}
	*(uint64_t *)((char *)large + page_size) = UINT64_C(0xfeedface);
	head = mmap(large, page_size, PROT_READ | PROT_WRITE,
		    MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
	if (head == MAP_FAILED || head != large) {
		if (head != MAP_FAILED)
			munmap(head, page_size);
		munmap((char *)large + page_size, page_size * 3);
		return 0;
	}
	head[0] = 1234;
	errno = 0;
	expanded = mremap(head, page_size, page_size * 2, 0);
	saved_errno = errno;
	ok = expanded == MAP_FAILED &&
		(saved_errno == ENOMEM || saved_errno == EEXIST) &&
		head[0] == 1234 &&
		*(uint64_t *)((char *)large + page_size) == UINT64_C(0xfeedface);
	if (expanded != MAP_FAILED) {
		munmap(expanded, page_size * 2);
		return 0;
	}
	if (ok && !nommu) {
		expanded = mremap(head, page_size, page_size * 2, MREMAP_MAYMOVE);
		if (expanded != MAP_FAILED) {
			ok = expanded != head && expanded[0] == 1234 &&
				expanded[page_size / sizeof(*expanded)] == 0 &&
				*(uint64_t *)((char *)large + page_size) == UINT64_C(0xfeedface);
			ok = !munmap(expanded, page_size * 2) && ok;
			return !munmap((char *)large + page_size, page_size * 3) && ok;
		}
		ok = 0;
	}
	if (munmap(head, page_size))
		ok = 0;
	return !munmap((char *)large + page_size, page_size * 3) && ok;
}

static int fork_isolates_mapping(void)
{
	unsigned long *data = (void *)new_mapping(1);
	const size_t words = 64;
	size_t i;
	pid_t pid;
	int ok;

	if (data == MAP_FAILED)
		return 0;
	for (i = 0; i < words; i++)
		data[i] = 0xdeadbeefUL + i;
	pid = fork();
	if (!pid) {
		for (i = 0; i < words; i++)
			if (data[i] != 0xdeadbeefUL + i)
				_exit(1);
		for (i = 0; i < words; i++)
			data[i] = 0xcafebabeUL + i;
		/* Read back the mapped storage after writing it. */
		asm volatile("" ::: "memory");
		for (i = 0; i < words; i++)
			if (data[i] != 0xcafebabeUL + i)
				_exit(1);
		_exit(0);
	}
	ok = child_ok(pid);
	for (i = 0; i < words; i++)
		if (data[i] != 0xdeadbeefUL + i)
			ok = 0;
	return !munmap(data, page_size) && ok;
}

/* Replacing the middle page in the child must preserve both neighbors. */
static int fork_replace_middle(void)
{
	volatile unsigned char *base = (void *)new_mapping(3);
	size_t i;
	pid_t pid;
	int ok;

	if (base == MAP_FAILED)
		return 0;
	for (i = 0; i < 3 * page_size; i++)
		base[i] = 1 + i / page_size;
	pid = fork();
	if (!pid) {
		void *middle = (void *)(base + page_size);

		for (i = 0; i < 3 * page_size; i++)
			if (base[i] != 1 + i / page_size)
				_exit(1);
		if (mmap(middle, page_size, PROT_READ | PROT_WRITE,
			 MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0) != middle)
			_exit(2);
		for (i = 0; i < 3 * page_size; i++) {
			unsigned char expected = i < page_size ? 1 :
						 i < 2 * page_size ? 0 : 3;

			if (base[i] != expected)
				_exit(3);
			base[i] = 4;
		}
		_exit(0);
	}
	ok = child_ok(pid);
	for (i = 0; ok && i < 3 * page_size; i++)
		ok = base[i] == 1 + i / page_size;
	return !munmap((void *)base, 3 * page_size) && ok;
}

/* Port the two 128-cycle private-backing tests from nommu_swmmu_test.c. */
static int repeated_fork(int heap)
{
	struct sysinfo info;
	int i;

	for (i = 0; i <= 128; i++) {
		volatile unsigned int *value;
		pid_t pid;
		int ok;

		if (!(i % 32) && !sysinfo(&info))
			ksft_print_msg("%s cycles=%d free_kib=%llu\n",
				       heap ? "heap" : "mmap", i,
				       (unsigned long long)info.freeram * info.mem_unit / 1024);
		if (i == 128)
			break;
		value = heap ? malloc(sizeof(*value)) : (void *)new_mapping(1);
		if (!value || value == MAP_FAILED)
			return 0;
		*value = 41;
		pid = fork();
		if (!pid) {
			++*value;
			_exit(*value != 42);
		}
		ok = child_ok(pid) && *value == 41;
		if (heap)
			free((void *)value);
		else if (munmap((void *)value, page_size))
			ok = 0;
		if (!ok) {
			ksft_print_msg("fork isolation failed at cycle %d\n", i + 1);
			return 0;
		}
	}
	return 1;
}

static int fork_after_head_trim(void)
{
	uint64_t *base = new_mapping(2), *remaining;
	pid_t pid;
	int ok;

	if (base == MAP_FAILED)
		return 0;
	remaining = (void *)((char *)base + page_size);
	remaining[0] = 41;
	if (munmap(base, page_size)) {
		munmap(base, page_size * 2);
		return 0;
	}
	pid = fork();
	if (!pid) {
		if (remaining[0] != 41)
			_exit(1);
		remaining[0] = 42;
		_exit(remaining[0] != 42);
	}
	ok = child_ok(pid) && remaining[0] == 41;
	return !munmap(remaining, page_size) && ok;
}

static int fork_child_unmap(void)
{
	uint64_t *base = new_mapping(2);
	pid_t pid;
	int ok;

	if (base == MAP_FAILED)
		return 0;
	base[0] = 41;
	pid = fork();
	if (!pid)
		_exit(base[0] != 41 || munmap(base, page_size * 2));
	ok = child_ok(pid) && base[0] == 41;
	return !munmap(base, page_size * 2) && ok;
}

static int fork_child_shrink(void)
{
	uint64_t *base = new_mapping(2);
	pid_t pid;
	int ok;

	if (base == MAP_FAILED)
		return 0;
	base[0] = 41;
	pid = fork();
	if (!pid) {
		uint64_t *shrunk = mremap(base, page_size * 2,
					   page_size, 0);

		if (shrunk == MAP_FAILED)
			_exit(1);
		shrunk[0] = 42;
		_exit(shrunk[0] != 42 || munmap(shrunk, page_size));
	}
	ok = child_ok(pid) && base[0] == 41;
	return !munmap(base, page_size * 2) && ok;
}

static int fork_child_grow_then_shrink(void)
{
	uint64_t *base = new_mapping(1);
	pid_t pid;
	int ok;

	if (base == MAP_FAILED)
		return 0;
	base[0] = 41;
	pid = fork();
	if (!pid) {
		uint64_t *grown = mremap(base, page_size, page_size * 2,
					 nommu ? 0 : MREMAP_MAYMOVE);
		uint64_t *shrunk;

		if (grown == MAP_FAILED)
			_exit(1);
		if (nommu && grown != base)
			_exit(3);
		shrunk = mremap(grown, page_size * 2, page_size, 0);
		if (shrunk == MAP_FAILED)
			_exit(2);
		shrunk[0] = 42;
		_exit(shrunk[0] != 42 || munmap(shrunk, page_size));
	}
	ok = child_ok(pid) && base[0] == 41;
	return !munmap(base, page_size) && ok;
}

static int child_exit_reclaims_mapping(void)
{
	uint64_t *base = new_mapping(1);
	pid_t pid;
	int ok;

	if (base == MAP_FAILED)
		return 0;
	base[0] = 41;
	pid = fork();
	if (!pid) {
		uint64_t *other = new_mapping(1);

		if (other == MAP_FAILED)
			_exit(1);
		other[0] = 99;
		_exit(other[0] != 99);
	}
	ok = child_ok(pid) && base[0] == 41;
	return !munmap(base, page_size) && ok;
}

static int two_children_keep_parent_mapping(void)
{
	uint64_t *base = new_mapping(1);
	pid_t first, second;
	int ok;

	if (base == MAP_FAILED)
		return 0;
	base[0] = 41;
	first = fork();
	if (!first) {
		base[0] = 42;
		_exit(base[0] != 42);
	}
	second = fork();
	if (!second) {
		base[0] = 43;
		_exit(base[0] != 43);
	}
	ok = child_ok(first);
	ok &= child_ok(second);
	ok &= base[0] == 41;
	return !munmap(base, page_size) && ok;
}

static int concurrent_children_keep_parent_mapping(void)
{
	uint64_t *base = new_mapping(1);
	static pid_t children[4];
	int i, started = 0, ok = 1;

	if (base == MAP_FAILED)
		return 0;
	base[0] = 41;
	for (i = 0; i < 4; i++) {
		pid_t pid = fork();

		if (pid < 0) {
			ok = 0;
			break;
		}
		if (!pid) {
			base[0] = 42 + i;
			_exit(base[0] != (uint64_t)(42 + i));
		}
		children[started++] = pid;
	}
	for (i = 0; i < started; i++)
		ok &= child_ok(children[i]);
	ok &= base[0] == 41;
	return !munmap(base, page_size) && ok;
}

static int child_exit_reclaims_many_mappings(void)
{
	pid_t pid = fork();
	int i;

	if (!pid) {
		for (i = 0; i < 8; i++) {
			uint64_t *base = new_mapping(1);
			uint64_t *grown;

			if (base == MAP_FAILED)
				_exit(1);
			base[0] = i + 1;
			if (i & 1)
				continue;
			grown = mremap(base, page_size, page_size * 2,
				       nommu ? 0 : MREMAP_MAYMOVE);
			if (grown == MAP_FAILED || grown[0] != (uint64_t)(i + 1))
				_exit(2);
		}
		/* exit_mmap() must reclaim all mappings left by the child. */
		_exit(0);
	}
	return child_ok(pid);
}

static int shared_anon_fork_propagates_writes(void)
{
	uint64_t *base;
	pid_t pid;
	int ok;

	base = mmap(NULL, page_size, PROT_READ | PROT_WRITE,
		    MAP_SHARED | MAP_ANONYMOUS, -1, 0);
	if (base == MAP_FAILED)
		return 0;
	base[0] = 0;
	pid = fork();
	if (!pid) {
		base[0] = UINT64_C(0x13579bdf);
		_exit(0);
	}
	ok = child_ok(pid) && base[0] == UINT64_C(0x13579bdf);
	base[0] = UINT64_C(0x2468ace0);
	pid = fork();
	if (!pid)
		_exit(base[0] != UINT64_C(0x2468ace0));
	ok &= child_ok(pid);
	return !munmap(base, page_size) && ok;
}

static int shared_anon_mappings_are_independent(void)
{
	uint64_t *large, *small;
	int ok;

	/* Different sizes also catch an erroneous offset-zero backing match. */
	large = mmap(NULL, page_size * 2, PROT_READ | PROT_WRITE,
		     MAP_SHARED | MAP_ANONYMOUS, -1, 0);
	if (large == MAP_FAILED)
		return 0;
	small = mmap(NULL, page_size, PROT_READ | PROT_WRITE,
		     MAP_SHARED | MAP_ANONYMOUS, -1, 0);
	if (small == MAP_FAILED) {
		munmap(large, page_size * 2);
		return 0;
	}
	large[0] = UINT64_C(0x11223344);
	small[0] = UINT64_C(0xa1b2c3d4);
	ok = large[0] == UINT64_C(0x11223344) &&
		small[0] == UINT64_C(0xa1b2c3d4);
	large[0] = UINT64_C(0x55667788);
	ok &= small[0] == UINT64_C(0xa1b2c3d4);
	small[0] = UINT64_C(0xe5f60718);
	ok &= large[0] == UINT64_C(0x55667788);
	if (munmap(small, page_size))
		ok = 0;
	return !munmap(large, page_size * 2) && ok;
}

static int shared_anon_child_unmap_keeps_parent(void)
{
	uint64_t *base;
	pid_t pid;
	int ok;

	base = mmap(NULL, page_size, PROT_READ | PROT_WRITE,
		    MAP_SHARED | MAP_ANONYMOUS, -1, 0);
	if (base == MAP_FAILED)
		return 0;
	base[0] = UINT64_C(0x55aa33cc);
	pid = fork();
	if (!pid)
		_exit(munmap(base, page_size) != 0);
	ok = child_ok(pid) && base[0] == UINT64_C(0x55aa33cc);
	return !munmap(base, page_size) && ok;
}

static int fork_advice(int advice)
{
	volatile unsigned char *data = (void *)new_mapping(1);
	void *addr = (void *)data;
	pid_t child;
	int ok = 0;

	if (addr == MAP_FAILED)
		return 0;
	data[0] = 0xa5;
	if (madvise(addr, page_size, advice)) {
		ksft_print_msg("madvise(%d): %s\n", advice, strerror(errno));
		goto out;
	}
	child = fork();
	if (!child) {
		if (advice == MADV_DONTFORK)
			_exit(!(madvise(addr, page_size, MADV_NORMAL) == -1 &&
				errno == ENOMEM));
		if (data[0] != 0)
			_exit(1);
		data[0] = 0x5a;
		_exit(data[0] != 0x5a);
	}
	ok = child_ok(child) && data[0] == 0xa5;
out:
	return !munmap(addr, page_size) && ok;
}

static int mapped_buffer_libc(void)
{
	unsigned char *mapping = (unsigned char *)new_mapping(4);
	size_t length = page_size / 2;
	unsigned char *src, *dst;
	size_t i;
	int ok = 1;

	if (mapping == MAP_FAILED)
		return 0;
	src = mapping + page_size - length / 2;
	dst = src + 2 * page_size;
	memset(src, 0x3d, length);
	memset(src, 0xa7, length / 2);
	memcpy(dst, src, length);
	memmove(dst + 1, dst, length);

	ok = dst[-1] == 0 && dst[0] == 0xa7 && dst[length + 1] == 0;
	for (i = 0; ok && i < length; i++) {
		unsigned char expected = i < length / 2 ? 0xa7 : 0x3d;

		ok = src[i] == expected && dst[i + 1] == expected;
	}
	return !munmap(mapping, 4 * page_size) && ok;
}

int main(void)
{
	page_size = sysconf(_SC_PAGESIZE);
	nommu = ksft_is_nommu();
	if (!page_size || nommu < 0)
		ksft_exit_skip("page size or NOMMU status unavailable\n");
	ksft_print_header();
	ksft_set_plan(33);
	timed_result(shrink_preserves_data(), "mremap shrink preserves data\n");
	timed_result(middle_split_preserves_data(),
		     "munmap middle split preserves both sides\n");
	timed_result(tail_trim_preserves_data(),
		     "munmap tail trim preserves head\n");
	timed_result(expand_preserves_data(),
		     "mremap expand preserves data and zero fills tail\n");
	timed_result(expand_then_trim_tail(),
		     "mremap expand then munmap tail preserves head\n");
	if (nommu)
		timed_result(reject_partial_old_range(),
			     "mremap rejects partial old range without corruption\n");
	else
		ksft_test_result_skip("partial old range is valid on MMU\n");
	timed_result(fixed_noreplace_keeps_existing_mapping(),
		     "MAP_FIXED_NOREPLACE preserves occupied mapping\n");
	timed_result(occupied_hint_keeps_existing_mapping(),
		     "occupied mmap hint preserves existing mapping\n");
	timed_result(read_only_mapping_is_zero_filled(),
		     "read-only mmap starts zero filled\n");
	timed_result(prot_none_mapping_can_unmap(),
		     "PROT_NONE mmap can be unmapped\n");
	timed_result(free_hint_reuses_hole(),
		     "free mmap hint reuses a released hole\n");
	timed_result(fixed_mapping_uses_free_hole(),
		     "MAP_FIXED uses a free hole without changing its neighbor\n");
	timed_result(overlap_expand_keeps_neighbor(),
		     "overlapping mremap expansion preserves neighbor\n");
	timed_result(fork_isolates_mapping(), "fork isolates private mapping\n");
	timed_result(fork_after_head_trim(), "fork isolates head-trimmed mapping\n");
	timed_result(fork_child_unmap(), "fork child unmap keeps parent mapping\n");
	timed_result(fork_child_shrink(), "fork child shrink keeps parent mapping\n");
	timed_result(fork_child_grow_then_shrink(),
		     "fork child grow and shrink keeps parent mapping\n");
	timed_result(child_exit_reclaims_mapping(),
		     "child exit leaves parent mapping intact\n");
	timed_result(two_children_keep_parent_mapping(),
		     "two children keep parent mapping intact\n");
	timed_result(concurrent_children_keep_parent_mapping(),
		     "concurrent children keep parent mapping intact\n");
	timed_result(child_exit_reclaims_many_mappings(),
		     "child exit reclaims multiple mappings\n");
	timed_result(shared_anon_fork_propagates_writes(),
		     "shared anonymous fork propagates writes both ways\n");
	timed_result(shared_anon_mappings_are_independent(),
		     "different-size shared anonymous mappings stay independent\n");
	timed_result(shared_anon_child_unmap_keeps_parent(),
		     "child unmap leaves parent shared anonymous mapping intact\n");
	timed_result(repeated_fork(1), "128 heap fork/exit cycles preserve parent data\n");
	timed_result(repeated_fork(0), "128 mmap fork/exit cycles preserve parent data\n");
	timed_result(mapped_buffer_roundtrip(0),
		     "pipe read and write through mapped buffers\n");
	timed_result(mapped_buffer_roundtrip(1),
		     "file read and write through mapped buffers\n");
	timed_result(mapped_buffer_libc(),
		     "memset, memcpy and overlapping memmove cross page boundaries\n");
	timed_result(fork_advice(MADV_DONTFORK), "DONTFORK omits the child mapping\n");
	timed_result(fork_advice(MADV_WIPEONFORK), "WIPEONFORK clears the child mapping\n");
	timed_result(fork_replace_middle(),
		     "fork child replaces middle page and preserves neighbors\n");
	ksft_finished();
}
