 .globl _start
_start:
 movhi 0, r0, r10
 movea 0x4000, r0, r10
 stsr 24, r12
 mov 0, r13
 ldsr r13, 24
loop:
 movea 60, r0, r11
1: ld.w 0[r10], r14
 add 1, r14
 st.w r14, 0[r10]
 st.h r14, 4[r10]
 in.h 0x300[r0], r15
 add 1, r15
 add 2, r15
 mov r15, r16
 add r14, r16
 mul r16, r15
 st.w r16, 8[r10]
 st.w r16, 2060[r10]
 ld.w 12[r10], r17
 add -1, r11
 bne 1b
 nop
 nop
 nop
 nop
 movea 9, r0, r11
2: add -1, r11
 bne 2b
 out.h r0, 0x600[r0]
 out.h r0, 0x600[r0]
 out.h r0, 0x600[r0]
 ld.w 0[r10], r14
 jr loop
