// SPDX-License-Identifier: GPL-2.0
/* Test-only fixture for SVM's per-VMA fork semantics. */
#include <linux/fs.h>
#include <linux/init.h>
#include <linux/mm.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/uio.h>

#define SVM_FORK_FIXTURE_NAME "svm_fork_vma_fixture"
#define SVM_FORK_WIPE_PGOFF 1
#define SVM_FORK_PATTERN 0x51a7e001U

/* Fixture page PA returned verbatim as the test mapping base. */
static unsigned long dontcopy_page;

static unsigned int svm_fork_fixture_caps(struct file *file)
{
	return NOMMU_MAP_COPY | NOMMU_MAP_DIRECT |
	       NOMMU_MAP_READ | NOMMU_MAP_WRITE;
}

static unsigned long svm_fork_fixture_get_unmapped_area(struct file *file,
		unsigned long addr, unsigned long len, unsigned long pgoff,
		unsigned long flags)
{
	if (len != PAGE_SIZE || pgoff > SVM_FORK_WIPE_PGOFF)
		return -EINVAL;

	return dontcopy_page;
}

static int svm_fork_fixture_mmap(struct file *file,
				 struct vm_area_struct *vma)
{
	if (vma->vm_end - vma->vm_start != PAGE_SIZE)
		return -EINVAL;

	if (vma->vm_pgoff == 0) {
		vm_flags_set(vma, VM_DONTCOPY);
		return 0;
	}

	if (vma->vm_pgoff == SVM_FORK_WIPE_PGOFF) {
		/*
		 * Decline the possible direct mapping after setting the flag, so
		 * NOMMU makes a private SVM-owned copy from read().
		 */
		vm_flags_set(vma, VM_WIPEONFORK);
		vm_flags_clear(vma, VM_MAYSHARE | VM_SHARED);
		return -ENOSYS;
	}

	return -EINVAL;
}

static ssize_t svm_fork_fixture_read_iter(struct kiocb *iocb,
					  struct iov_iter *to)
{
	u32 pattern = SVM_FORK_PATTERN;
	loff_t base = (loff_t)SVM_FORK_WIPE_PGOFF << PAGE_SHIFT;
	size_t count, copied = 0, offset;

	if (iocb->ki_pos < base || iocb->ki_pos >= base + PAGE_SIZE)
		return 0;
	offset = iocb->ki_pos - base;
	count = min_t(size_t, iov_iter_count(to), PAGE_SIZE - offset);
	if (offset < sizeof(pattern)) {
		size_t pattern_count = min_t(size_t, count,
						  sizeof(pattern) - offset);

		if (copy_to_iter((u8 *)&pattern + offset, pattern_count, to) !=
		    pattern_count)
			return -EFAULT;
		copied = pattern_count;
	}
	if (iov_iter_zero(count - copied, to) != count - copied)
		return -EFAULT;
	iocb->ki_pos += count;
	return count;
}

static const struct file_operations svm_fork_fixture_fops = {
	.owner = THIS_MODULE,
	.read_iter = svm_fork_fixture_read_iter,
	.mmap = svm_fork_fixture_mmap,
	.get_unmapped_area = svm_fork_fixture_get_unmapped_area,
	.mmap_capabilities = svm_fork_fixture_caps,
};

static struct miscdevice svm_fork_fixture_device = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = SVM_FORK_FIXTURE_NAME,
	.fops = &svm_fork_fixture_fops,
	.mode = 0666,
};

static int __init svm_fork_fixture_init(void)
{
	int ret;

	dontcopy_page = get_zeroed_page(GFP_KERNEL);
	if (!dontcopy_page)
		return -ENOMEM;
	*(u32 *)dontcopy_page = 0xd07f0a4bU;
	ret = misc_register(&svm_fork_fixture_device);
	if (ret)
		free_page(dontcopy_page);
	return ret;
}
device_initcall(svm_fork_fixture_init);
