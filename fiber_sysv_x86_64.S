.text
.align 4
.global switch_fiber_impl
switch_fiber_impl:
    # Store callee-saved registers for the currently executing fiber
    movq %rbx, 0x00(%rdi)
    movq %rbp, 0x08(%rdi)
    movq %r12, 0x10(%rdi)
    movq %r13, 0x18(%rdi)
    movq %r14, 0x20(%rdi)
    movq %r15, 0x28(%rdi)
    # Store the return address of this function. This fiber will resume from there
    movq (%rsp), %r8
    movq %r8, 0x30(%rdi)
    # Store the stack pointer of the current fiber, skipping the return
    # address pushed when calling this function
    leaq 8(%rsp), %r8
    movq %r8, 0x38(%rdi)
    
    # Load calle-saved registers from the target fiber
    movq 0x00(%rsi), %rbx
    movq 0x08(%rsi), %rbp
    movq 0x10(%rsi), %r12
    movq 0x18(%rsi), %r13
    movq 0x20(%rsi), %r14
    movq 0x28(%rsi), %r15
    # Load the stack pointer from the target fiber and jump to its code
    movq 0x38(%rsi), %rsp
    jmp *0x30(%rsi)
    
    ret