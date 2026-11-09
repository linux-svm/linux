// SPDX-License-Identifier: GPL-2.0-only
/* Verify translated field addresses retain GCC's MEM_REF byte displacement. */
#include <stdio.h>
#include <sys/reboot.h>
#include <unistd.h>
#include "nommu_svm_bitfield_rebase.h"

union svm_rebase_packet svm_rebase_packet;

int main(void)
{
	int offset, zero, compare;

	puts("TAP version 13\n1..3");
	svm_rebase_packet.content.words[24] = 2;
	svm_rebase_packet.content.words[25] = 1;
	offset = !svm_rebase_packet_read();
	svm_rebase_packet.content.words[24] = 4;
	offset &= svm_rebase_packet_read();
	printf("%s 1 nonzero MEM_REF displacement reads the intended fields\n",
	       offset ? "ok" : "not ok");

	svm_rebase_packet.content.words[22] = 4;
	svm_rebase_packet.content.words[23] = 1;
	zero = svm_rebase_packet_read_zero();
	printf("%s 2 zero displacement preserves the reinterpreted object view\n",
	       zero ? "ok" : "not ok");

	svm_rebase_packet.content.words[24] = 6;
	compare = svm_rebase_packet_compare();
	svm_rebase_packet.content.words[24] = 0;
	compare &= svm_rebase_packet_compare();
	printf("%s 3 folded mask expressions keep the correct base address\n",
	       compare ? "ok" : "not ok");
	fflush(stdout);
	if (getpid() == 1)
		reboot(RB_POWER_OFF);
	return !offset || !zero || !compare;
}
