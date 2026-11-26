// SPDX-License-Identifier: MIT
/*
 * Exercise representation identity for addresses of instrumented globals.
 * Each leg is deliberately written in a different GIMPLE position so the
 * compiler-plugin regression is visible through the process exit status.
 */
#include <stdint.h>
#include <stdio.h>
#include <sys/mman.h>

#include "nommu_svm_user.h"

struct ptr_identity_state {
	int *p;
	int *pa8;
};

/* Keep all data objects non-static file-scope globals for plugin coverage. */
int g;
int g1 = 1;
int g2 = 2;
int g_arr[16];
struct ptr_identity_state s;

uint8_t global_bss_u8, global_data_u8 = 0x11;
uint16_t global_bss_u16, global_data_u16 = 0x2222;
uint32_t global_bss_u32, global_data_u32 = 0x33333333;

static int failures;

static void fail_leg(char leg)
{
	printf("PTR_IDENTITY_TEST: FAIL leg=%c\n", leg);
	failures++;
}

/* Keep the call-argument form as an actual call in the generated GIMPLE. */
__attribute__((noinline)) static int check(void *q)
{
	return q == (void *)s.p;
}

static int leg_a_global_field_cond(void)
{
	s.p = &g;
	if (s.p != &g)
		return 0;
	return 1;
}

static int leg_b_assign_compare(void)
{
	int eq = (s.p == &g);

	if (!eq)
		return 0;
	return 1;
}

static int leg_c_call_argument(void)
{
	if (!check(&g))
		return 0;
	return 1;
}

static int leg_d_pointer_arithmetic(void)
{
	s.pa8 = &g_arr[8];
	if (&g_arr[8] - &g_arr[0] != 8)
		return 0;
	if ((uintptr_t)&g_arr[8] - (uintptr_t)s.pa8 != 0)
		return 0;
	return 1;
}

static int leg_e_distinct_globals(void)
{
	int distinct = (&g1 != &g2);

	if (!distinct)
		return 0;
	return 1;
}

static int leg_f_stored_pointer_dereference(void)
{
	g = 0x13579bdf;
	s.p = &g;
	if (*s.p != 0x13579bdf)
		return 0;

	*s.p = 0x2468ace0;
	if (g != 0x2468ace0)
		return 0;
	return 1;
}

static int leg_g_global_load_store(void)
{
	global_bss_u8 = 0x11;
	global_bss_u16 = 0x2222;
	global_bss_u32 = 0x33333333;
	/* Force the loads to read the stored values. */
	asm volatile("" ::: "memory");
	return global_bss_u8 == 0x11 && global_bss_u16 == 0x2222 &&
		global_bss_u32 == 0x33333333;
}

__attribute__((noipa))
static int update_global_values(uint8_t *u8, uint16_t *u16, uint32_t *u32)
{
	if (*u8 != 0x11 || *u16 != 0x2222 || *u32 != 0x33333333)
		return 0;
	*u8 = 0x22;
	*u16 = 0x4444;
	*u32 = 0x66666666;
	return 1;
}

static int leg_h_global_pointer_load_store(void)
{
	return update_global_values(&global_data_u8, &global_data_u16,
				    &global_data_u32) &&
		global_data_u8 == 0x22 && global_data_u16 == 0x4444 &&
		global_data_u32 == 0x66666666;
}

#ifdef __x86_64__
static int leg_i_asm_memory_operand(void)
{
	unsigned int *logical, *physical, *address, value;
	int ok;

	logical = mmap(NULL, 4096, PROT_READ | PROT_WRITE,
		       MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	if (logical == MAP_FAILED)
		return 0;
	*logical = 35;
	physical = sv_virt2phys(logical, sizeof(*logical));
	/* LEA takes the logical address; ADD and MOV access the word. */
	asm ("leaq %1,%0" : "=r" (address) : "m" (*logical));
	asm volatile ("addl $7,%0" : "+m" (*physical) : : "cc");
	asm ("movl %1,%0" : "=r" (value) : "m" (*physical));
	ok = address == logical && physical != logical && value == 42 &&
	     *logical == 42;
	return !munmap(logical, 4096) && ok;
}
#endif

int svm_test_pointer_identity(void)
{
	failures = 0;
	if (!leg_a_global_field_cond())
		fail_leg('a');
	if (!leg_b_assign_compare())
		fail_leg('b');
	if (!leg_c_call_argument())
		fail_leg('c');
	if (!leg_d_pointer_arithmetic())
		fail_leg('d');
	if (!leg_e_distinct_globals())
		fail_leg('e');
	if (!leg_f_stored_pointer_dereference())
		fail_leg('f');
	if (!leg_g_global_load_store())
		fail_leg('g');
	if (!leg_h_global_pointer_load_store())
		fail_leg('h');
#ifdef __x86_64__
	if (!leg_i_asm_memory_operand())
		fail_leg('i');
#endif

	return failures != 0;
}
