// SPDX-License-Identifier: GPL-2.0-only
/* Global unique backing-region gauges count actual distinct MM owners. */
#include <linux/init.h>
#include <linux/mm.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/string.h>
#include <linux/sysfs.h>
#include <linux/uaccess.h>
#include <linux/svm_cow_stats.h>
#include <linux/svm_share.h>
#include <linux/svm_registry.h>
#include <linux/svm_pagetable.h>

/* All four words, region membership and bounds use the same serialization. */
static struct svm_cow_stats svm_cow_gauges;
static int sysctl_svm_region_cow;

bool svm_region_cow_enabled(void)
{
	return READ_ONCE(sysctl_svm_region_cow);
}

void svm_region_cow_set_enabled(bool enabled)
{
	WRITE_ONCE(sysctl_svm_region_cow, enabled);
}

static int svm_region_cow_set(const char *value)
{
	if (sysfs_streq(value, "on") || sysfs_streq(value, "1"))
		svm_region_cow_set_enabled(true);
	else if (sysfs_streq(value, "off") || sysfs_streq(value, "0"))
		svm_region_cow_set_enabled(false);
	else
		return -EINVAL;
	return 0;
}

static int __init svm_region_cow_setup(char *value)
{
	return svm_region_cow_set(value);
}
early_param("svm.region_cow", svm_region_cow_setup);

void svm_cow_region_init(struct vm_region *region)
{
	INIT_LIST_HEAD(&region->svm_cow_vmas);
	region->svm_cow_mms = 0;
	region->svm_cow_backing = false;
}

static bool svm_cow_has_mm(struct vm_region *region, struct mm_struct *mm)
{
	struct vm_area_struct *owner;

	list_for_each_entry(owner, &region->svm_cow_vmas, svm_cow_link)
		if (owner->vm_mm == mm)
			return true;
	return false;
}

static void svm_cow_gauge_share(struct vm_region *region)
{
	svm_cow_gauges.regions_now++;
	svm_cow_gauges.bytes_now += region->vm_top - region->vm_start;
	svm_cow_gauges.regions_hw = max(svm_cow_gauges.regions_hw,
					svm_cow_gauges.regions_now);
	svm_cow_gauges.bytes_hw = max(svm_cow_gauges.bytes_hw, svm_cow_gauges.bytes_now);
}

void svm_cow_mark_region(struct vm_region *region)
{
	lockdep_assert_held_write(&nommu_region_sem);
	if (!region->svm_cow_vmas.next)
		svm_cow_region_init(region);
	if (region->svm_cow_backing)
		return;
	region->svm_cow_backing = true;
	if (region->svm_cow_mms > 1)
		svm_cow_gauge_share(region);
}

void svm_cow_track_vma(struct vm_area_struct *vma)
{
	struct vm_region *region = vma->vm_region;

	lockdep_assert_held_write(&nommu_region_sem);
	/* Every original publication is tracked, including native/file VMAs. */
	if (!region->svm_cow_vmas.next)
		svm_cow_region_init(region);
	if (!vma->svm_cow_link.next)
		INIT_LIST_HEAD(&vma->svm_cow_link);
	if (WARN_ON_ONCE(!list_empty(&vma->svm_cow_link)))
		return;
	if (!svm_cow_has_mm(region, vma->vm_mm)) {
		region->svm_cow_mms++;
		if (region->svm_cow_backing && region->svm_cow_mms == 2)
			svm_cow_gauge_share(region);
	}
	list_add_tail(&vma->svm_cow_link, &region->svm_cow_vmas);
}

void svm_cow_untrack_vma(struct vm_area_struct *vma)
{
	struct vm_region *region = vma->vm_region;

	lockdep_assert_held_write(&nommu_region_sem);
	/* Detached/unpublished synthetic fixtures never established membership. */
	if (!vma->svm_cow_link.next || list_empty(&vma->svm_cow_link))
		return;
	list_del_init(&vma->svm_cow_link);
	if (!svm_cow_has_mm(region, vma->vm_mm)) {
		if (region->svm_cow_backing && region->svm_cow_mms == 2) {
			svm_cow_gauges.regions_now--;
			svm_cow_gauges.bytes_now -= region->vm_top - region->vm_start;
		}
		region->svm_cow_mms--;
	}
}

void svm_cow_note_live_sp_exclusion(void)
{
	lockdep_assert_held_write(&nommu_region_sem);
	svm_cow_gauges.excluded_live_sp_regions++;
}

/* Prove that split views still have one private MM owner and disjoint bytes. */
int svm_region_owned_private(struct vm_area_struct *vma)
{
	struct vm_region *region = vma->vm_region;
	struct vm_area_struct *owner, *prior;
	unsigned int count = 0;
	bool found = false;

	lockdep_assert_held(&nommu_region_sem);
	mmap_assert_locked(vma->vm_mm);
	if (!region || region->vm_usage < 2 ||
	    region->vm_start >= region->vm_end ||
	    !region->svm_cow_vmas.next || region->svm_cow_mms != 1 ||
	    is_nommu_shared_mapping(region->vm_flags) ||
	    region->svm_cow_backing)
		return 0;
	if (region->vm_usage > 32)
		return -EOPNOTSUPP;
	list_for_each_entry(owner, &region->svm_cow_vmas, svm_cow_link) {
		unsigned long start, end, length;

		if (++count > region->vm_usage || owner->vm_region != region ||
		    owner->vm_mm != vma->vm_mm ||
		    !(owner->vm_flags & VM_MAPPED_COPY) ||
		    owner->vm_flags & (VM_SHARED | VM_IO | VM_PFNMAP) ||
		    svm_share_write(owner) ||
		    owner->vm_start >= owner->vm_end ||
		    owner->vm_pgoff < region->vm_pgoff)
			return false;
		length = owner->vm_end - owner->vm_start;
		if (owner->vm_pgoff - region->vm_pgoff >
		    (region->vm_end - region->vm_start) >> PAGE_SHIFT)
			return false;
		start = nommu_vma_backing(owner, owner->vm_start);
		if (start < region->vm_start || start >= region->vm_end ||
		    length > region->vm_end - start)
			return false;
		end = start + length;
		if (owner == vma)
			found = true;
		list_for_each_entry(prior, &region->svm_cow_vmas, svm_cow_link) {
			unsigned long prior_start, prior_length;

			if (prior == owner)
				break;
			prior_start = nommu_vma_backing(prior, prior->vm_start);
			prior_length = prior->vm_end - prior->vm_start;
			if (start < prior_start + prior_length && prior_start < end)
				return false;
		}
	}
	return found && count == region->vm_usage;
}

static atomic64_t svm_translations_unrepairable = ATOMIC64_INIT(0);

void svm_note_translation_unrepairable(void)
{
	atomic64_inc(&svm_translations_unrepairable);
}

void svm_cow_stats_read(struct svm_cow_stats *stats)
{
	down_read(&nommu_region_sem);
	*stats = svm_cow_gauges;
	up_read(&nommu_region_sem);
}

int svm_cow_stats_checkpoint(unsigned long arg2, unsigned long arg3,
			     unsigned long arg4, unsigned long arg5)
{
	if (arg2 || arg3 || arg4 || arg5)
		return -EINVAL;
	down_write(&nommu_region_sem);
	svm_cow_gauges.regions_hw = svm_cow_gauges.regions_now;
	svm_cow_gauges.bytes_hw = svm_cow_gauges.bytes_now;
	up_write(&nommu_region_sem);
	return 0;
}

#ifdef CONFIG_PROC_FS
static int svm_region_cow_show(struct seq_file *seq, void *unused)
{
	seq_printf(seq, "policy: %s\n", svm_region_cow_enabled() ? "on" : "off");
	seq_puts(seq, "boot_parameter: svm.region_cow\n");
	return 0;
}

static int svm_region_cow_open(struct inode *inode, struct file *file)
{
	return single_open(file, svm_region_cow_show, NULL);
}

static ssize_t svm_region_cow_write(struct file *file, const char __user *ubuf,
				    size_t count, loff_t *ppos)
{
	char buf[16];
	size_t len = min(count, sizeof(buf) - 1);

	if (!count || count >= sizeof(buf))
		return -EINVAL;
	if (copy_from_user(buf, ubuf, len))
		return -EFAULT;
	buf[len] = '\0';
	if (svm_region_cow_set(strim(buf)))
		return -EINVAL;
	return count;
}

static const struct proc_ops svm_region_cow_proc_ops = {
	.proc_open	= svm_region_cow_open,
	.proc_read	= seq_read,
	.proc_lseek	= seq_lseek,
	.proc_release	= single_release,
	.proc_write	= svm_region_cow_write,
};

static int svm_cow_stats_show(struct seq_file *seq, void *unused)
{
	struct svm_cow_stats stats;

	svm_cow_stats_read(&stats);
	svm_share_stats_show(seq);
	seq_printf(seq, "translations_unrepairable: %llu\n",
		   (u64)atomic64_read(&svm_translations_unrepairable));
	seq_printf(seq, "cow_shared_regions_now: %llu\n", stats.regions_now);
	seq_printf(seq, "cow_shared_regions_hw: %llu\n", stats.regions_hw);
	seq_printf(seq, "cow_shared_bytes_now: %llu\n", stats.bytes_now);
	seq_printf(seq, "cow_shared_bytes_hw: %llu\n", stats.bytes_hw);
	seq_printf(seq, "cow_excluded_live_sp_regions: %llu\n",
		   stats.excluded_live_sp_regions);
	svm_registry_stats_show(seq);
	return 0;
}
DEFINE_PROC_SHOW_ATTRIBUTE(svm_cow_stats);

static int __init svm_cow_stats_init(void)
{
	struct proc_dir_entry *directory = proc_mkdir("svm", NULL);

	if (!directory ||
	    !proc_create("stats", 0444, directory, &svm_cow_stats_proc_ops) ||
	    !proc_create("region_cow", 0644, directory, &svm_region_cow_proc_ops))
		return -ENOMEM;
	return 0;
}

/* The ARM policy's late init uses this same directory instead of recreating it. */
fs_initcall(svm_cow_stats_init);
#endif
