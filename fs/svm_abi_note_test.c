// SPDX-License-Identifier: GPL-2.0-only

#include <kunit/test.h>
#include <linux/errno.h>
#include <linux/svm_abi.h>

struct svm_test_note {
	struct elf_note header;
	char name[4];
	struct svm_abi_note_desc desc;
};

static struct svm_test_note svm_test_note(unsigned int era,
					unsigned int module_id)
{
	return (struct svm_test_note) {
		.header = {
			.n_namesz = 4,
			.n_descsz = era == 2 ? 8 : 16,
			.n_type = NT_SVM_ABI,
		},
		.name = "SVM",
		.desc = {
			.abi = era,
			.tcb_size = SVM_ABI_TCB_SIZE,
			.mt_n = era == 3 ? 32 : 0,
			.module_id = module_id,
		},
	};
}

static void svm_abi_era2_test(struct kunit *test)
{
	struct svm_test_note note = svm_test_note(2, 0);
	struct svm_abi_note_desc found = {};
	int ret;

	ret = svm_abi_parse_notes(&note, sizeof(note.header) + 4 + 8,
				  0, &found);
	KUNIT_EXPECT_EQ(test, ret, 0);
	KUNIT_EXPECT_EQ(test, found.abi, 2U);
}

static void svm_abi_era3_test(struct kunit *test)
{
	struct svm_test_note note = svm_test_note(3, 1);
	struct svm_abi_note_desc found = {};

	KUNIT_EXPECT_EQ(test, svm_abi_parse_notes(&note, sizeof(note),
						 1, &found), 0);
	KUNIT_EXPECT_EQ(test, found.abi, 3U);
	KUNIT_EXPECT_EQ(test, found.module_id, 1U);
	KUNIT_EXPECT_EQ(test, svm_abi_parse_notes(&note, sizeof(note),
						 0, &found), -ELIBBAD);
}

static void svm_abi_malformed_test(struct kunit *test)
{
	struct svm_test_note note = svm_test_note(2, 0);
	struct svm_abi_note_desc found = {};

	note.desc.tcb_size = 0;
	KUNIT_EXPECT_EQ(test, svm_abi_parse_notes(&note, 24, 0, &found),
			-ELIBBAD);
	note.desc.tcb_size = SVM_ABI_TCB_SIZE;
	KUNIT_EXPECT_EQ(test, svm_abi_parse_notes(&note, 23, 0, &found),
			-ELIBBAD);
	KUNIT_EXPECT_EQ(test, svm_abi_parse_notes(&note, 24, 0, &found), 0);
	note.desc.abi = 3;
	KUNIT_EXPECT_EQ(test, svm_abi_parse_notes(&note, 24, 0, &found),
			-ELIBBAD);
}


static void svm_abi_layout_test(struct kunit *test)
{
	struct svm_test_note note = svm_test_note(2, 0);
	struct svm_abi_note_desc found = {};

	/* The common parser retains a layout; the architecture accepts it. */
	note.desc.tcb_size = 208;
	KUNIT_EXPECT_EQ(test, svm_abi_parse_notes(&note, 24, 0, &found), 0);
	KUNIT_EXPECT_EQ(test, found.tcb_size, 208U);
	KUNIT_EXPECT_TRUE(test, arch_svm_valid_tcb_size(48));
	KUNIT_EXPECT_FALSE(test, arch_svm_valid_tcb_size(40));
#ifdef CONFIG_UML_SVM_TABLE
	KUNIT_EXPECT_TRUE(test, arch_svm_valid_tcb_size(208));
#else
	KUNIT_EXPECT_FALSE(test, arch_svm_valid_tcb_size(208));
#endif
	/* A second note may not silently change the advertised layout. */
	note.desc.tcb_size = 48;
	KUNIT_EXPECT_EQ(test, svm_abi_parse_notes(&note, 24, 0, &found),
			-ELIBBAD);
}

static struct kunit_case svm_abi_note_cases[] = {
	KUNIT_CASE(svm_abi_era2_test),
	KUNIT_CASE(svm_abi_era3_test),
	KUNIT_CASE(svm_abi_malformed_test),
	KUNIT_CASE(svm_abi_layout_test),
	{}
};

static struct kunit_suite svm_abi_note_suite = {
	.name = "svm_abi_note",
	.test_cases = svm_abi_note_cases,
};

kunit_test_suite(svm_abi_note_suite);
