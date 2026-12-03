// SPDX-License-Identifier: GPL-2.0

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <sys/prctl.h>
#include <sys/syscall.h>   /* For SYS_xxx definitions */
#include <init.h>
#include <as-layout.h>
#include <os.h>
#include <linux/filter.h>
#include <linux/seccomp.h>

extern unsigned long task_size;

#if defined(CONFIG_UML_NOMMU_SAS) && defined(CONFIG_NOMMU_SVM)
unsigned long um_nommu_svm_user_end;
unsigned long um_nommu_svm_direct_start;
unsigned long um_nommu_svm_direct_end;
static int svm_direct_requested;

static int __init svm_direct_setup(char *line, int *add)
{
	*add = 0;
	svm_direct_requested = !strcmp(line, "1");
	return 0;
}
__uml_setup("svm_direct=", svm_direct_setup,
"svm_direct=1\n"
"    Reserve an experimental guest-only SVM direct-access alias window.\n\n"
);
#endif

int __init os_find_first_host_mapping(unsigned long lower_bound,
				     unsigned long *mapping_start)
{
	FILE *maps;
	char line[512];
	unsigned long start, end;

	maps = fopen("/proc/self/maps", "r");
	if (!maps) {
		os_warn("cannot read /proc/self/maps (errno=%d)\n", errno);
		return -errno;
	}

	while (fgets(line, sizeof(line), maps)) {
		if (sscanf(line, "%lx-%lx", &start, &end) != 2)
			continue;

		if (end <= lower_bound)
			continue;

		*mapping_start = start > lower_bound ? start : lower_bound;
		fclose(maps);
		return 0;
	}

	if (ferror(maps)) {
		int err = errno ? -errno : -EIO;

		fclose(maps);
		return err;
	}

	fclose(maps);
	*mapping_start = ~0UL;
	return 0;
}

int __init os_install_seccomp_ip_filter(unsigned long userspace_start,
					       unsigned long userspace_end)
{
	struct sock_filter filter[] = {
		/* if (IP_high > __userspace_end) allow; */
		BPF_STMT(BPF_LD + BPF_W + BPF_ABS,
			 offsetof(struct seccomp_data, instruction_pointer) + 4),
		BPF_JUMP(BPF_JMP + BPF_JGT + BPF_K, userspace_end >> 32,
			 /*true-skip=*/0, /*false-skip=*/1),
		BPF_STMT(BPF_RET + BPF_K, SECCOMP_RET_ALLOW),

		/* if (IP_high == __userspace_end && IP_low >= __userspace_end) allow; */
		BPF_STMT(BPF_LD + BPF_W + BPF_ABS,
			 offsetof(struct seccomp_data, instruction_pointer) + 4),
		BPF_JUMP(BPF_JMP + BPF_JEQ + BPF_K, userspace_end >> 32,
			 /*true-skip=*/0, /*false-skip=*/3),
		BPF_STMT(BPF_LD + BPF_W + BPF_ABS,
			 offsetof(struct seccomp_data, instruction_pointer)),
		BPF_JUMP(BPF_JMP + BPF_JGE + BPF_K, userspace_end,
			 /*true-skip=*/0, /*false-skip=*/1),
		BPF_STMT(BPF_RET + BPF_K, SECCOMP_RET_ALLOW),

		/* if (IP_high < __userspace_start) allow; */
		BPF_STMT(BPF_LD + BPF_W + BPF_ABS,
			 offsetof(struct seccomp_data, instruction_pointer) + 4),
		BPF_JUMP(BPF_JMP + BPF_JGE + BPF_K, userspace_start >> 32,
			 /*true-skip=*/1, /*false-skip=*/0),
		BPF_STMT(BPF_RET + BPF_K, SECCOMP_RET_ALLOW),

		/* if (IP_high == __userspace_start && IP_low < __userspace_start) allow; */
		BPF_STMT(BPF_LD + BPF_W + BPF_ABS,
			 offsetof(struct seccomp_data, instruction_pointer) + 4),
		BPF_JUMP(BPF_JMP + BPF_JEQ + BPF_K, userspace_start >> 32,
			 /*true-skip=*/0, /*false-skip=*/3),
		BPF_STMT(BPF_LD + BPF_W + BPF_ABS,
			 offsetof(struct seccomp_data, instruction_pointer)),
		BPF_JUMP(BPF_JMP + BPF_JGE + BPF_K, userspace_start,
			 /*true-skip=*/1, /*false-skip=*/0),
		BPF_STMT(BPF_RET + BPF_K, SECCOMP_RET_ALLOW),

		/* other address; trap  */
		BPF_STMT(BPF_RET + BPF_K, SECCOMP_RET_TRAP),
	};
	struct sock_fprog prog = {
		.len = ARRAY_SIZE(filter),
		.filter = filter,
	};

	return syscall(SYS_seccomp, SECCOMP_SET_MODE_FILTER,
		       SECCOMP_FILTER_FLAG_TSYNC, &prog);
}

int __init os_setup_seccomp(void)
{
	int err;
#ifndef CONFIG_UML_NOMMU_SAS
	unsigned long userspace_start = uml_reserved;
	unsigned long userspace_end = high_physmem;
#else
	unsigned long native_start = uml_reserved + 1;
	unsigned long native_end = high_physmem;
#ifdef CONFIG_SVM_PAGETABLE
	/*
	 * All UML tasks share the host VA space. Reserve this metadata range
	 * before any per-mm root or leaf alias can be published there.
	 */
	if (end_vm > UM_NOMMU_SVM_TABLE_START) {
		os_warn("SVM table window overlaps UML kernel mappings\n");
		exit(1);
	}
	err = os_reserve_memory((void *)UM_NOMMU_SVM_TABLE_START,
				UM_NOMMU_SVM_TABLE_BYTES, 0);
	if (err) {
		os_warn("SVM table window unavailable: %d\n", err);
		exit(1);
	}
	os_info("SVM table window: %llx-%llx\n",
		(unsigned long long)UM_NOMMU_SVM_TABLE_START,
		(unsigned long long)UM_NOMMU_SVM_VA_BASE);
	err = os_reserve_memory((void *)UM_NOMMU_SVM_ALIAS_BASE, SVM_PT_SPAN, 0);
	if (err) {
		os_warn("SVM data alias window unavailable: %d\n", err);
		exit(1);
	}
#endif
#ifdef CONFIG_NOMMU_SVM
	unsigned long svm_start = UM_NOMMU_SVM_VA_BASE;
	unsigned long svm_end = task_size;
	unsigned long first_host_mapping;

	err = os_find_first_host_mapping(UM_NOMMU_SVM_VA_BASE,
					 &first_host_mapping);
	if (err) {
		os_warn("failed to determine first host mapping (err=%d)\n", err);
		exit(1);
	}
	if (first_host_mapping < svm_end)
		svm_end = first_host_mapping;
	um_nommu_svm_user_end = svm_end;
	if (svm_direct_requested && !IS_ENABLED(CONFIG_SMP) &&
	    svm_start >= end_vm &&
	    svm_end > svm_start) {
		unsigned long length = svm_end - svm_start;

		/* Bound the reservation to 1 TiB; never reserve host-owned space. */
		if (length > (1UL << 40))
			length = 1UL << 40;
		length &= ~4095UL;
		err = os_reserve_memory((void *)svm_start, length, 0);
		if (!err) {
			um_nommu_svm_direct_start = svm_start;
			um_nommu_svm_direct_end = svm_start + length;
			os_info("SVM direct window: %lx-%lx\n",
				svm_start, svm_start + length);
		} else {
			os_warn("SVM direct window unavailable: %d\n", err);
		}
	}
#endif
#endif

	err = prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0);
	if (err)
		os_warn("PR_SET_NO_NEW_PRIVS (err=%d, ernro=%d)\n",
		       err, errno);

#ifndef CONFIG_UML_NOMMU_SAS
	err = os_install_seccomp_ip_filter(userspace_start, userspace_end);
#else
	/*
	 * Stack one filter for each disjoint user-IP range. Seccomp evaluates
	 * all stacked filters, so the two TRAP intervals match nommu_user_ip().
	 */
	err = os_install_seccomp_ip_filter(native_start, native_end);
#endif
	if (err) {
		os_warn("SECCOMP_SET_MODE_FILTER (err=%d, ernro=%d)\n",
		       err, errno);
		exit(1);
	}

#ifdef CONFIG_UML_SVM_GENERIC_MMU
	/* Guest text is below the UML host image rather than in physmem. */
	err = os_install_seccomp_ip_filter(0, uml_physmem);
	if (err) {
		os_warn("SAS MMU user filter failed: %d\n", errno);
		exit(1);
	}
	err = os_install_seccomp_ip_filter(end_vm, task_size);
	if (err) {
		os_warn("SAS MMU high user filter failed: %d\n", errno);
		exit(1);
	}
#endif


#ifdef CONFIG_SVM_PAGETABLE
	err = os_install_seccomp_ip_filter(UM_NOMMU_SVM_ALIAS_BASE,
					   UM_NOMMU_SVM_ALIAS_BASE + SVM_PT_SPAN);
	if (err) {
		os_warn("SVM data alias seccomp filter failed: %d\n", err);
		exit(1);
	}
#endif

#if defined(CONFIG_UML_NOMMU_SAS) && defined(CONFIG_NOMMU_SVM)
	err = os_install_seccomp_ip_filter(svm_start, svm_end);
	if (err) {
		os_warn("SECCOMP_SET_MODE_FILTER (err=%d, errno=%d)\n",
			err, errno);
		exit(1);
	}
#endif

	set_handler(SIGSYS);

#ifndef CONFIG_UML_NOMMU_SAS
	os_info("seccomp: setup filter syscalls in the range: 0x%lx-0x%lx\n",
		userspace_start, userspace_end);
#else
	os_info("seccomp: setup native filter in the range: 0x%lx-0x%lx\n",
		native_start, native_end);
#ifdef CONFIG_NOMMU_SVM
	os_info("seccomp: setup SVM filter in the range: 0x%lx-0x%lx\n",
		svm_start, svm_end);
	os_info("seccomp: first host mapping starts at: 0x%lx; task_size=0x%lx\n",
		first_host_mapping, task_size);
#endif
#endif

	return 0;
}
