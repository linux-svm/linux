/* SPDX-License-Identifier: GPL-2.0-only */
/* An ABI-noted FDPIC init that reaches user code without libc or SVM helpers. */
.syntax unified
.thumb
.section .note.svm,"a",%note
.balign 4
.long 4, 8, 1
.asciz "SVM"
.balign 4
#ifdef SVM_BAD_NOTE
.long 2, 47
#else
.long 2, 48
#endif
.balign 4
.text
.global _start
.type _start, %function
_start:
#ifdef SVM_BAD_NOTE
    /* This image must be rejected before its first user instruction. */
    movs r0, #1
    adr r1, bad_message
    movs r2, #22
    movs r7, #4
    svc #0
#else
    /* ARM EABI write(1, message, sizeof(message) - 1). */
    movs r0, #1
    adr r1, message
    movs r2, #25
    movs r7, #4
    svc #0
#ifdef SVM_MPU_PROBE
    sub sp, sp, #96
    /* Exercise a schedulable syscall before the protected child probes. */
    movs r0, #0
    str r0, [sp]
    ldr r0, =20000000
    str r0, [sp, #4]
    mov r0, sp
    movs r1, #0
    movs r7, #162              /* nanosleep, 20 ms */
    svc #0
    cmp r0, #0
    bne mpu_failed
    bl mpu_helpers
    cmp r0, #0
    bne mpu_failed
    bl mpu_clone_gate
    cmp r0, #0
    bne mpu_failed
    movs r8, #0
    movs r6, #0
    bl mpu_probe
    movs r6, #1
    bl mpu_probe
    movs r6, #2
    bl mpu_probe
    movs r6, #3
    bl mpu_probe
    movs r6, #4
    bl mpu_probe
    movs r6, #5
    bl mpu_probe
    movs r6, #6
    bl mpu_probe
    cmp r8, #7
    bne mpu_failed
    bl mpu_refill
    cmp r0, #0
    bne mpu_failed
    movs r0, #1
    adr r1, mpu_pass
    movs r2, #26
    movs r7, #4
    svc #0
    b mpu_done
mpu_failed:
    movs r0, #1
    adr r1, mpu_fail
    movs r2, #20
    movs r7, #4
    svc #0
mpu_done:
    add sp, sp, #96
#endif
    /* execve("/bad", {"/bad", NULL}, NULL) must return -ELIBBAD. */
    adr r0, bad_path
    sub sp, sp, #8
    str r0, [sp]
    movs r1, #0
    str r1, [sp, #4]
    mov r1, sp
    movs r2, #0
    movs r7, #11
    svc #0
    rsbs r4, r0, #0
    cmp r4, #80
    bne 1f
    movs r0, #1
    adr r1, rejected_message
    movs r2, #22
    movs r7, #4
    svc #0
1:
#endif
    /* ARM EABI reboot(LINUX_REBOOT_CMD_HALT). */
    ldr r0, =0xfee1dead
    ldr r1, =0x28121969
    ldr r2, =0xcdef0123
    movs r3, #0
    movs r7, #88
    svc #0
1:  b 1b
#ifdef SVM_MPU_PROBE
/* This is raw bootstrap code: no libc, compiler plugin or helper stubs. */
.thumb_func
mpu_helpers:
    mov r10, lr
    ldr r0, =0x53764d01
    add r1, sp, #12
    movs r2, #0
    movs r3, #0
    movs r4, #0
    movs r7, #172
    svc #0
    cmp r0, #0
    bne helpers_failed
    ldr r0, [sp, #12]
    cmp r0, #0
    beq helpers_failed
    ldr r1, [r0, #-4]
    ldr r2, =0x53564d43
    cmp r1, r2
    bne helpers_failed
    ldr r1, [r0, #-8]
    cmp r1, #0                /* FORCE_VA policy */
    bne helpers_failed
    ldr r1, [r0, #-12]
    cmp r1, #0
    beq helpers_failed
    tst r1, #1
    bne helpers_failed
    ldr r0, =0x53764d02
    mov r1, sp
    movs r2, #4
    add r3, sp, #68
    movs r4, #0
    movs r7, #172
    svc #0
    cmp r0, #0
    bne helpers_failed
    ldr r0, [sp, #68]
    bl mpu_translate
    mov r1, sp
    cmp r0, r1
    bne helpers_failed
    add r0, sp, #16
    ldr r7, =0xf0005            /* ARM set_tls */
    svc #0
    cmp r0, #0
    bne helpers_failed
    ldr r0, =0x53764d03
    movs r1, #4
    movs r2, #0
    movs r3, #0
    movs r4, #0
    movs r7, #172
    svc #0
    cmp r0, #0
    bne helpers_failed
    ldr r0, [sp, #12]
    ldr r1, [sp, #20]
    cmp r0, r1
    bne helpers_failed
    movs r0, #0
    movw r1, #4096
    movs r2, #3
    movs r3, #0x22
    mov r4, #-1
    movs r5, #0
    movs r7, #192              /* mmap2 returns a virtual pointer after TLS */
    svc #0
    mov r5, r0
    lsrs r1, r0, #30
    cmp r1, #3
    bne helpers_failed
    bl mpu_translate
    cmp r0, #0
    beq helpers_failed
    mov r6, r0
    str r6, [sp, #72]
    mov r0, r5
    movs r7, #122              /* uname writes through a virtual user pointer */
    svc #0
    cmp r0, #0
    bne helpers_failed
    ldrb r0, [r6]
    cmp r0, #'L'
    bne helpers_failed
    movs r0, #1
    ldr r1, =0x70008000
    movs r2, #1
    movs r7, #4                /* syscall must not bypass the MPU's denial */
    svc #0
    cmn r0, #14
    bne helpers_failed
    adr r1, helpers_message
    mov r2, r6
    movs r3, #21
3:  ldrb r0, [r1], #1
    strb r0, [r2], #1
    subs r3, r3, #1
    bne 3b
    movs r0, #1
    mov r1, r5
    movs r2, #21
    movs r7, #4                /* write reads through the same virtual pointer */
    svc #0
    cmp r0, #21
    bne helpers_failed
    bl mpu_thumb_transfers
    cmp r0, #0
    bne helpers_failed
    bl mpu_exclusive
    cmp r0, #0
    bne helpers_failed
    movs r0, #1
    adr r1, thumb_message
    movs r2, #19
    movs r7, #4
    svc #0
    mov r0, r5
    movw r1, #4096
    movs r7, #91               /* munmap revokes its common PTE */
    svc #0
    cmp r0, #0
    bne helpers_failed
    mov r0, r5
    bl mpu_translate
    cmp r0, #0
    bne helpers_failed
    movs r0, #0
    bx r10
helpers_failed:
    movs r0, #1
    bx r10

.balign 2
/* Private-mm creation must fail until ARM supplies fork-time PA repair. */
.thumb_func
mpu_clone_gate:
    push {r4, r5, r6, r7, r8, lr}
    /* Keep clone_args and wait status below the caller's live TLS/TCB. */
    sub sp, sp, #96
    movs r0, #0
    mov r1, sp
    movs r2, #24
1:  str r0, [r1], #4
    subs r2, r2, #1
    bne 1b
    movs r0, #17               /* clone_args.exit_signal = SIGCHLD */
    str r0, [sp, #32]
    movs r6, #0
clone_gate_next:
    movs r0, #0
    movs r1, #0
    movs r2, #0
    movs r3, #0
    movs r4, #0
    movs r7, #2                /* fork */
    cmp r6, #0
    beq clone_gate_call
    movs r0, #17               /* clone(SIGCHLD, NULL, ...) */
    movs r7, #120
    cmp r6, #1
    beq clone_gate_call
    mov r0, sp                 /* clone3(&args, sizeof(args)) */
    movs r1, #88
    movw r7, #435
clone_gate_call:
    svc #0
    cmp r0, #0
    beq clone_gate_child
    bgt clone_gate_reap
    cmn r0, #22                /* inactive runtime: -EINVAL */
    beq clone_gate_rejected
    cmn r0, #14                /* incomplete fixed-donor bootstrap: -EFAULT */
    beq clone_gate_rejected
    cmn r0, #71                /* raw code has no compiler fork frame: -EPROTO */
    beq clone_gate_rejected
    cmn r0, #95                /* raw VMAs lack fork lineage: -EOPNOTSUPP */
    bne clone_gate_failed
clone_gate_rejected:
    adds r6, r6, #1
    cmp r6, #3
    bne clone_gate_next
    movs r0, #1
    adr r1, clone_gate_message
    movs r2, #24
    movs r7, #4
    svc #0
    cmp r0, #24
    bne clone_gate_failed
    movs r0, #0
    b clone_gate_return
clone_gate_reap:
    mov r5, r0
2:  mov r0, r5
    add r1, sp, #88
    movs r2, #0
    movs r3, #0
    movs r7, #114              /* Reap an unexpected child before failing. */
    svc #0
    cmp r0, r5
    beq clone_gate_failed
    cmn r0, #4                 /* Retry wait4 only for -EINTR. */
    beq 2b
clone_gate_failed:
    movs r0, #1
clone_gate_return:
    add sp, sp, #96
    pop {r4, r5, r6, r7, r8, pc}
clone_gate_child:
    /* Never let an unexpected child run the parent's probe continuation. */
    movs r0, #0
    movs r7, #1
    svc #0
    b .
.balign 4
clone_gate_message:
    .ascii "SVM_ARM_CLONE_GATE_PASS\n"

.balign 2
.thumb_func
mpu_translate:
    ldr r1, [sp, #12]
    ubfx r2, r0, #21, #9
    ldr r1, [r1, r2, lsl #2]
    tst r1, #1
    beq translate_absent
    bfc r1, #0, #12
    ubfx r2, r0, #12, #9
    ldr r1, [r1, r2, lsl #2]
    tst r1, #1
    beq translate_absent
    bfc r1, #0, #12
    ubfx r0, r0, #0, #12
    add r0, r0, r1
    bx lr
translate_absent:
    movs r0, #0
    bx lr
.balign 4
helpers_message:
    .ascii "SVM_ARM_HELPERS_PASS\n"

.balign 2
/* Exercise actual fault entry/return with canonical VA operands. */
.thumb_func
mpu_thumb_transfers:
    mov r0, r5
    movs r1, #0x80
    str.n r1, [r0]
    movs r3, #0
    ldrsb.n r2, [r0, r3]
    cmn r2, #128
    bne thumb_failed
    ldrsb.w r2, [r0, #0]
    cmn r2, #128
    bne thumb_failed
    movw r1, #0x8001
    strh.n r1, [r0, #2]
    movs r3, #2
    ldrsh.n r2, [r0, r3]
    movw r1, #0x7fff
    adds r2, r2, r1
    bne thumb_failed
    movs r1, #0x31
    movs r3, #1
    str.w r1, [r0, r3, lsl #2]
    ldr.w r2, [r0, r3, lsl #2]
    cmp r2, r1
    bne thumb_failed
    movs r4, #0x42
    movs r2, #0x24
    strd r4, r2, [r0, #8]
    movs r4, #0
    movs r2, #0
    ldrd r4, r2, [r0, #8]
    cmp r4, #0x42
    bne thumb_failed
    cmp r2, #0x24
    bne thumb_failed
    cmp r2, #0x24
    ite eq
    ldreq.w r1, [r0, #4]
    ldrne.w r1, [r0, #0]
    cmp r1, #0x31
    bne thumb_failed
    movs r1, #0x63
    .inst.w 0xe8c01faf          /* stl r1, [r0] */
    .inst.w 0xe8d02faf          /* lda r2, [r0] */
    cmp r2, #0x63
    bne thumb_failed
    adr r1, thumb_pc_target
    orr r1, r1, #1
    str.n r1, [r0, #24]
    ldr.w pc, [r0, #24]
    b thumb_failed
thumb_pc_target:
    movs r0, #0
    bx lr
thumb_failed:
    movs r0, #1
    bx lr
.balign 4
thumb_message:
    .ascii "SVM_ARM_THUMB_PASS\n"

.balign 2
/* Native exclusive monitors must survive ordinary progress, never emulation. */
.thumb_func
mpu_exclusive:
    movs r1, #2
    str r1, [r6]
    add r0, r5, #0
    movw r4, #1000
exclusive_loop_0:
    ldrex r1, [r0]
    adds r2, r1, #1
    strex r3, r2, [r0]
    cmp r3, #0
    beq exclusive_done_0
    subs r4, r4, #1
    bne exclusive_loop_0
    b exclusive_failed
exclusive_done_0:
    add r1, r6, #0
    cmp r0, r1
    bne exclusive_failed
    ldr r1, [r0]
    cmp r1, r2
    bne exclusive_failed
    add r0, r5, #4
    movw r4, #1000
exclusive_loop_1:
    ldrexb r1, [r0]
    adds r2, r1, #1
    strexb r3, r2, [r0]
    cmp r3, #0
    beq exclusive_done_1
    subs r4, r4, #1
    bne exclusive_loop_1
    b exclusive_failed
exclusive_done_1:
    add r1, r6, #4
    cmp r0, r1
    bne exclusive_failed
    ldrb r1, [r0]
    uxtb r2, r2
    cmp r1, r2
    bne exclusive_failed
    add r0, r5, #6
    movw r4, #1000
exclusive_loop_2:
    ldrexh r1, [r0]
    adds r2, r1, #1
    strexh r3, r2, [r0]
    cmp r3, #0
    beq exclusive_done_2
    subs r4, r4, #1
    bne exclusive_loop_2
    b exclusive_failed
exclusive_done_2:
    add r1, r6, #6
    cmp r0, r1
    bne exclusive_failed
    ldrh r1, [r0]
    uxth r2, r2
    cmp r1, r2
    bne exclusive_failed
    add r0, r5, #8
    movw r4, #1000
exclusive_loop_3:
    .inst.w 0xe8d01fef    /* ldaex r1,[r0] */
    adds r2, r1, #1
    .inst.w 0xe8c02fe3    /* stlex r3,r2,[r0] */
    cmp r3, #0
    beq exclusive_done_3
    subs r4, r4, #1
    bne exclusive_loop_3
    b exclusive_failed
exclusive_done_3:
    add r1, r6, #8
    cmp r0, r1
    bne exclusive_failed
    ldr r1, [r0]
    cmp r1, r2
    bne exclusive_failed
    add r0, r5, #12
    movw r4, #1000
exclusive_loop_4:
    .inst.w 0xe8d01fcf    /* ldaexb r1,[r0] */
    adds r2, r1, #1
    .inst.w 0xe8c02fc3    /* stlexb r3,r2,[r0] */
    cmp r3, #0
    beq exclusive_done_4
    subs r4, r4, #1
    bne exclusive_loop_4
    b exclusive_failed
exclusive_done_4:
    add r1, r6, #12
    cmp r0, r1
    bne exclusive_failed
    ldrb r1, [r0]
    uxtb r2, r2
    cmp r1, r2
    bne exclusive_failed
    add r0, r5, #14
    movw r4, #1000
exclusive_loop_5:
    .inst.w 0xe8d01fdf    /* ldaexh r1,[r0] */
    adds r2, r1, #1
    .inst.w 0xe8c02fd3    /* stlexh r3,r2,[r0] */
    cmp r3, #0
    beq exclusive_done_5
    subs r4, r4, #1
    bne exclusive_loop_5
    b exclusive_failed
exclusive_done_5:
    add r1, r6, #14
    cmp r0, r1
    bne exclusive_failed
    ldrh r1, [r0]
    uxth r2, r2
    cmp r1, r2
    bne exclusive_failed
    /* A VA STREX after a PA LDREX must fail after exception return. */
    mov r0, r6
    ldrex r1, [r0]
    mov r0, r5
    movs r2, #77
    strex r3, r2, [r0]
    cmp r3, #0
    beq exclusive_failed
    cmp r0, r6
    beq exclusive_strex_check
    cmp r0, r5               /* a failed unmatched STREX may not fault */
    bne exclusive_failed
    movs r0, #1
    adr r1, exclusive_strex_message
    movs r2, #34
    movs r7, #4
    svc #0
exclusive_strex_check:
    ldr r1, [r6]
    cmp r1, #3
    bne exclusive_failed
    /* The word immediate requires a contiguous base-to-access span. */
    mov r0, r5
    movw r4, #1000
exclusive_offset:
    ldrex r1, [r0, #16]
    adds r2, r1, #1
    strex r3, r2, [r0, #16]
    cmp r3, #0
    beq exclusive_offset_done
    subs r4, r4, #1
    bne exclusive_offset
    b exclusive_failed
exclusive_offset_done:
    cmp r0, r6
    bne exclusive_failed
    movs r0, #1
    adr r1, exclusive_message
    movs r2, #23
    movs r7, #4
    svc #0
    movs r0, #0
    bx lr
exclusive_failed:
    movs r0, #1
    bx lr
.balign 4
exclusive_message:
    .ascii "SVM_ARM_EXCLUSIVE_PASS\n"
exclusive_strex_message:
    .ascii "SVM_ARM_STREX_FAIL_WITHOUT_REPAIR\n"

.balign 2
/* More owned mappings than hardware slots, using actual physical accesses. */
.thumb_func
mpu_refill:
    mov r11, lr
    ldr r8, [sp, #12]          /* read-only root from the bootstrap helper */
    sub sp, sp, #256
    movs r9, #0
refill_allocate:
    movs r0, #0
    movw r1, #4096
    movs r2, #3
    cmp r9, #0
    it eq
    moveq r2, #7              /* one explicitly executable anonymous mapping */
    movs r3, #0x22
    mov r4, #-1
    movs r5, #0
    movs r7, #192
    svc #0
    lsrs r1, r0, #30
    cmp r1, #3
    bne refill_failed
    str r0, [sp, r9, lsl #2]
    bl refill_translate
    cmp r0, #0
    beq refill_failed
    add r1, sp, #128
    str r0, [r1, r9, lsl #2]
    add r1, r9, #0x50
    str r1, [r0]              /* no compiler/plugin translation or syscall copy */
    add r9, r9, #1
    cmp r9, #32
    bne refill_allocate
refill_read_reverse:
    sub r9, r9, #1
    add r1, sp, #128
    ldr r0, [r1, r9, lsl #2]
    ldr r2, [r0]
    add r1, r9, #0x50
    cmp r2, r1
    bne refill_failed
    cmp r9, #0
    bne refill_read_reverse
    ldr r6, [sp, #128]
    ldr r1, =0x47702037        /* movs r0,#0x37; bx lr (little-endian fixture) */
    str r1, [r6]
    dsb sy
    isb
    movs r9, #1
refill_evict_code:
    add r1, sp, #128
    ldr r0, [r1, r9, lsl #2]
    ldr r2, [r0]
    add r1, r9, #0x50
    cmp r2, r1
    bne refill_failed
    add r9, r9, #1
    cmp r9, #32
    bne refill_evict_code
    orr r6, r6, #1
    blx r6                    /* instruction miss, then return to caller text */
    cmp r0, #0x37
    bne refill_failed
    movs r0, #1
    adr r1, refill_message
    movs r2, #20
    movs r7, #4
    svc #0
    movs r0, #0
    add sp, sp, #256
    bx r11
refill_failed:
    movs r0, #1
    add sp, sp, #256
    bx r11
.thumb_func
refill_translate:
    ubfx r1, r0, #21, #9
    ldr r1, [r8, r1, lsl #2]
    tst r1, #1
    beq refill_absent
    bfc r1, #0, #12
    ubfx r2, r0, #12, #9
    ldr r1, [r1, r2, lsl #2]
    tst r1, #1
    beq refill_absent
    bfc r1, #0, #12
    ubfx r0, r0, #0, #12
    add r0, r0, r1
    bx lr
refill_absent:
    movs r0, #0
    bx lr
.balign 4
refill_message:
    .ascii "SVM_ARM_REFILL_PASS\n"

.balign 2
/* vfork children share the stack; use no C calls or stack writes in them. */
.thumb_func
mpu_probe:
    mov r9, lr
    str r8, [sp, #84]
    movs r0, #0
    str r0, [sp]
    str r0, [sp, #4]
    ldr r0, =0x4111             /* CLONE_VM | CLONE_VFORK | SIGCHLD */
    mov r1, sp
    movs r2, #0
    movs r3, #0
    movs r4, #0
    movs r7, #120              /* clone */
    svc #0
    cmp r0, #0
    beq mpu_child
    blt mpu_return
    mov r5, r0
    mov r1, sp
    movs r2, #0
    movs r3, #0
    movs r7, #114              /* wait4 */
    svc #0
    cmp r0, r5
    bne mpu_return
    ldr r0, [sp]
    and r0, r0, #127
    cmp r0, #11                /* SIGSEGV, including a possible core bit */
    bne mpu_return
    ldr r0, [sp, #4]
    add r1, r6, #64
    cmp r0, r1
    bne mpu_return
    add r8, r8, #1
mpu_return:
    ldr r0, [sp, #84]
    adds r0, r0, #1
    cmp r8, r0
    beq mpu_return_done
    movs r0, #1
    adr r1, mpu_probe_fail
    movs r2, #25
    movs r7, #4
    svc #0
    add r0, r6, #'0'
    strb r0, [sp, #80]
    movs r0, #'\n'
    strb r0, [sp, #81]
    movs r0, #1
    add r1, sp, #80
    movs r2, #2
    movs r7, #4
    svc #0
mpu_return_done:
    bx r9
mpu_child:
    /* Let timer IRQs return directly to this child before probing protection. */
    ldr r0, =0x20000
2:  subs r0, r0, #1
    bne 2b
    add r0, r6, #64
    str r0, [sp, #4]           /* proves this child reached its selected probe */
    cmp r6, #1
    beq mpu_kernel_read
    cmp r6, #2
    beq mpu_stack_exec
    cmp r6, #3
    beq mpu_root_write
    cmp r6, #4
    beq mpu_stale_read
    cmp r6, #5
    beq mpu_header_write
    cmp r6, #6
    beq mpu_prefix_read
    adr r0, mpu_sentinel
    movs r1, #0
    str r1, [r0]               /* code mapping must be read-only */
    b mpu_child_exit
mpu_header_write:
    ldr r0, [sp, #12]
    movs r1, #0
    str r1, [r0, #-4]          /* the published header must remain read-only */
    b mpu_child_exit
mpu_prefix_read:
    ldr r0, [sp, #12]
    ldr r1, [r0, #-36]         /* the granule below the header stays private */
    b mpu_child_exit
mpu_stale_read:
    ldr r0, [sp, #72]
    ldr r1, [r0]               /* munmap must revoke its old backing slot */
    b mpu_child_exit
mpu_root_write:
    ldr r0, [sp, #12]
    movs r1, #0
    str r1, [r0]               /* user-readable root must remain read-only */
    b mpu_child_exit
mpu_kernel_read:
    ldr r0, =0x70008000        /* fixture kernel XIP image, outside user VMAs */
    ldr r1, [r0]
    b mpu_child_exit
mpu_stack_exec:
    ldr r0, =0x47704770        /* Thumb bx lr; bx lr */
    str r0, [sp, #8]
    add r0, sp, #9
    blx r0                    /* stack VMA must be execute-never */
mpu_child_exit:
    movs r0, #1
    movs r7, #1
    svc #0
    b .
.balign 4
mpu_sentinel:
    .word 0xa55aa55a
mpu_pass:
    .ascii "SVM_ARM_MPU_PROBES_PASS_7\n"
mpu_fail:
    .ascii "SVM_ARM_MPU_FAILURE\n"
mpu_probe_fail:
    .ascii "SVM_ARM_MPU_PROBE_FAILED_"
#endif
.balign 4
message:
    .ascii "SVM_ARM_RAW_EXEC_REACHED\n"
rejected_message:
    .ascii "SVM_BAD_NOTE_REJECTED\n"
bad_message:
    .ascii "SVM_BAD_NOTE_EXECUTED\n"
bad_path:
    .asciz "/bad"
.size _start, .-_start
.section .note.GNU-stack,"",%progbits
