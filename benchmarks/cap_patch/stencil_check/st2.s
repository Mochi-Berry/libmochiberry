// verify exact encodings for hand-emitted stencils (Intel syntax via .intel_syntax)
#ifdef __x86_64__
.intel_syntax noprefix
.text
.global v_add
v_add:  pop rcx
        add qword ptr [rsp], rcx
        ret
.global v_sub
v_sub:  pop rcx
        sub qword ptr [rsp], rcx
        ret
.global v_mul
v_mul:  pop rcx
        pop rax
        imul rax, rcx
        push rax
        ret
.global v_div
v_div:  pop rcx
        pop rax
        cqo
        idiv rcx
        push rax
        ret
.global v_neg
v_neg:  neg qword ptr [rsp]
        ret
.global v_push_imm32
v_push_imm32: push 0x11223344
        ret
.global v_load_local
v_load_local: mov rax, [rbx+8]
        ret
.global v_store_local
v_store_local: pop rax
        mov [rbx+8], rax
        ret
.global v_cmp_lt
v_cmp_lt: pop rcx
        pop rax
        cmp rax, rcx
        setl al
        movzx rax, al
        push rax
        ret
.global v_cmp_ge
v_cmp_ge: pop rcx
        pop rax
        cmp rax, rcx
        setge al
        movzx rax, al
        push rax
        ret
.global v_jnz
v_jnz:  pop rcx
        test rcx, rcx
        jnz .L1
        ret
.L1:    nop
.global v_jz
v_jz:   pop rcx
        test rcx, rcx
        jz .L2
        ret
.L2:    nop
.global v_jmp
v_jmp:  jmp .L3
.L3:    ret
.global v_push_ctx
v_push_ctx: push rbx
        mov rbx, rcx
        ret
#endif
