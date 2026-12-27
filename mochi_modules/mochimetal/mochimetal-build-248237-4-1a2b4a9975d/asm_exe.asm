
section .text
global mt_add
mt_add:
  mov rax, rcx
  add rax, rdx
  ret
