/* SPDX-License-Identifier: GPL-2.0 */
#ifndef __UM_SAS_ALIAS_H
#define __UM_SAS_ALIAS_H

struct mm_struct;

int uml_svm_alias_sync_range(struct mm_struct *mm, unsigned long start,
			     unsigned long end);
int uml_svm_alias_reset(void);
int uml_svm_alias_prepare(void);

#endif
