/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _LINUX_SVM_PIN_H
#define _LINUX_SVM_PIN_H
#include <linux/types.h>
struct mm_struct;

#if defined(CONFIG_SVM) && defined(CONFIG_MMU)
struct svm_pin_out;
int svm_pin_span(struct mm_struct *, unsigned long, unsigned long,
		 struct svm_pin_out __user *);
int svm_unpin_span(struct mm_struct *, u32);
void svm_pin_release_all(struct mm_struct *);
int svm_pin_dup_mmap(struct mm_struct *, struct mm_struct *);
#else
#include <uapi/linux/svm_prctl.h>

struct svm_pins;

#if defined(CONFIG_SVM) && !defined(CONFIG_MMU)
/* Caller holds mmap_lock for write, without holding nommu_region_sem. */
int svm_pin_span(struct mm_struct *mm, unsigned long va, unsigned long length,
		 struct svm_pin_out *result);
int svm_unpin_span(struct mm_struct *mm, u32 token);
void svm_pins_destroy(struct svm_pins *pins);
void svm_pin_release_mm(struct mm_struct *mm);
unsigned int svm_pins_live_count(const struct svm_pins *pins);
bool svm_pins_active(const struct svm_pins *pins);
/*
 * Both mmap_locks held for write, without nommu_region_sem. The child already
 * has its private mappings. Success returns detached pins; failure leaves *out
 * NULL. The caller destroys these on abort, or attaches them at fork commit.
 * Origin VA must still map the complete originally pinned storage. This
 * checks mapped-storage equivalence, not the lifetime identity of a VMA.
 */
int svm_pins_clone(struct mm_struct *parent, struct mm_struct *child,
		   struct svm_pins **out);
/* Caller holds mmap_lock; remaining bytes in a live pin, or zero. */
unsigned long svm_pins_user_span(const struct svm_pins *pins, unsigned long pa);
#else
static inline void svm_pins_destroy(struct svm_pins *pins) {}
static inline void svm_pin_release_mm(struct mm_struct *mm) {}
static inline unsigned int svm_pins_live_count(const struct svm_pins *pins)
{
	return 0;
}

static inline bool svm_pins_active(const struct svm_pins *pins)
{
	return false;
}
#endif
#endif
#endif
