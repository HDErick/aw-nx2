// Where a CPU exception arrives. Horizon calls the program's entry point with
// w0 = the kind of exception and x1 = a frame it has written (libnx's
// ThreadExceptionFrameA64); hbloader passes that on to the NRO, whose crt0 comes
// here. The frame holds x0..x8, lr, sp, pc and the fault registers. Everything
// else is still live in the registers, and svcReturnFromException does not
// restore it, so it is saved before any C runs and put back after.
//
// This replaces libnx's entry: that one ends the process unless its handler
// copes, with no way to say "go on" for a page that has just been committed.
//
// The stack is our own. The kernel lets one thread at a time into a user
// exception and holds the others at the door, so one stack serves them all.

    .section .bss.aw_nx_exception_stack, "aw", %nobits
    .balign 16
aw_nx_exception_stack:
    .space 0x40000
aw_nx_exception_stack_top:

    .section .text.__libnx_exception_entry, "ax", %progbits
    .balign 4
    .global __libnx_exception_entry
    .type __libnx_exception_entry, %function
__libnx_exception_entry:
    adrp x2, aw_nx_exception_stack_top
    add  x2, x2, #:lo12:aw_nx_exception_stack_top
    sub  sp, x2, #704

    // x9..x28 at 0, x29 at 160, fpcr/fpsr at 176, q0..q31 at 192.
    stp  x9,  x10, [sp, #0]
    stp  x11, x12, [sp, #16]
    stp  x13, x14, [sp, #32]
    stp  x15, x16, [sp, #48]
    stp  x17, x18, [sp, #64]
    stp  x19, x20, [sp, #80]
    stp  x21, x22, [sp, #96]
    stp  x23, x24, [sp, #112]
    stp  x25, x26, [sp, #128]
    stp  x27, x28, [sp, #144]
    str  x29,      [sp, #160]
    mrs  x9, fpcr
    mrs  x10, fpsr
    stp  x9,  x10, [sp, #176]
    stp  q0,  q1,  [sp, #192]
    stp  q2,  q3,  [sp, #224]
    stp  q4,  q5,  [sp, #256]
    stp  q6,  q7,  [sp, #288]
    stp  q8,  q9,  [sp, #320]
    stp  q10, q11, [sp, #352]
    stp  q12, q13, [sp, #384]
    stp  q14, q15, [sp, #416]
    stp  q16, q17, [sp, #448]
    stp  q18, q19, [sp, #480]
    stp  q20, q21, [sp, #512]
    stp  q22, q23, [sp, #544]
    stp  q24, q25, [sp, #576]
    stp  q26, q27, [sp, #608]
    stp  q28, q29, [sp, #640]
    stp  q30, q31, [sp, #672]

    // bool aw_nx_exception(uint32_t type, ThreadExceptionFrameA64*, const uint64_t* saved)
    mov  x2, sp
    mov  x29, xzr
    bl   aw_nx_exception
    // w0 survives what follows: only x9 and up are put back.

    ldp  x9,  x10, [sp, #176]
    msr  fpcr, x9
    msr  fpsr, x10
    ldp  q0,  q1,  [sp, #192]
    ldp  q2,  q3,  [sp, #224]
    ldp  q4,  q5,  [sp, #256]
    ldp  q6,  q7,  [sp, #288]
    ldp  q8,  q9,  [sp, #320]
    ldp  q10, q11, [sp, #352]
    ldp  q12, q13, [sp, #384]
    ldp  q14, q15, [sp, #416]
    ldp  q16, q17, [sp, #448]
    ldp  q18, q19, [sp, #480]
    ldp  q20, q21, [sp, #512]
    ldp  q22, q23, [sp, #544]
    ldp  q24, q25, [sp, #576]
    ldp  q26, q27, [sp, #608]
    ldp  q28, q29, [sp, #640]
    ldp  q30, q31, [sp, #672]
    ldp  x9,  x10, [sp, #0]
    ldp  x11, x12, [sp, #16]
    ldp  x13, x14, [sp, #32]
    ldp  x15, x16, [sp, #48]
    ldp  x17, x18, [sp, #64]
    ldp  x19, x20, [sp, #80]
    ldp  x21, x22, [sp, #96]
    ldp  x23, x24, [sp, #112]
    ldp  x25, x26, [sp, #128]
    ldp  x27, x28, [sp, #144]
    ldr  x29,      [sp, #160]

    // svcReturnFromException: 0 resumes from the frame, anything else ends
    // the process (0xF801 is what libnx's own entry uses).
    cbz  w0, 1f
    mov  w0, #0
    svc  0x28
1:  mov  w0, #0xF801
    svc  0x28
    brk  #0
    .size __libnx_exception_entry, . - __libnx_exception_entry
