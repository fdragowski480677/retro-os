/* kjmp.S - int ksetjmp(kjmp_buf b) / void klongjmp(kjmp_buf b, int v) */
    .intel_syntax noprefix
    .code32
    .text
    .global ksetjmp
    .global klongjmp

ksetjmp:
    mov eax, [esp + 4]           /* buffer */
    mov [eax + 0], ebx
    mov [eax + 4], esi
    mov [eax + 8], edi
    mov [eax + 12], ebp
    lea ecx, [esp + 4]           /* stack pointer after we return */
    mov [eax + 16], ecx
    mov ecx, [esp]               /* return address */
    mov [eax + 20], ecx
    xor eax, eax
    ret

klongjmp:
    mov edx, [esp + 4]           /* buffer */
    mov eax, [esp + 8]           /* value to return, never 0 */
    test eax, eax
    jnz 1f
    inc eax
1:  mov ebx, [edx + 0]
    mov esi, [edx + 4]
    mov edi, [edx + 8]
    mov ebp, [edx + 12]
    mov esp, [edx + 16]
    jmp dword ptr [edx + 20]
