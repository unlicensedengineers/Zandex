; Copies between the kernel and a program's memory that survive a fault.
;
; uint64_t user_copy(void* dst, const void* src, uint64_t n)   (win64: rcx, rdx, r8)
; returns the bytes NOT copied: 0 when all went.
;
; A page fault on the rep movsb that the page-fault handler cannot serve (the
; program unmapped the page meanwhile, which another of its threads may do
; while a syscall without the big kernel lock copies) is not a kernel crash:
; handleException sees its rip at user_copy_fault and resumes at
; user_copy_fixup, where rcx still counts what was left (rep movsb stops with
; rcx, rsi and rdi at the faulting byte).

section .text
global user_copy
global user_copy_fault
global user_copy_fixup

user_copy:
    push rdi
    push rsi
    mov rdi, rcx
    mov rsi, rdx
    mov rcx, r8
user_copy_fault:
    rep movsb
user_copy_fixup:
    mov rax, rcx
    pop rsi
    pop rdi
    ret
