/* ZV-E10 libmpr.so :: XavcMovieWriterFilter::SetParam (0x006376D8) Thumb-2 复原跳板
 *
 * 前 8 字节原厂序言 (libmpr.so 0x006376D8..0x006376DF):
 *   f8 b5     push {r3, r4, r5, r6, r7, lr}
 *   04 46     mov  r4, r0
 *   00 af     add  r7, sp, #0
 *   9a 48     ldr  r0, [pc, #616]   @ 取 *(libmpr_base + 0x00637948) = " SetWriteAttribute "
 * 后续 0x006376E0 为 mov r6, r1，故恢复跳转目标为 (libmpr_base + 0x006376E0) | 1。
 */
.syntax unified
.thumb
.section .text

.balign 4
.global zvp_hires_orig_set_param
.hidden zvp_hires_orig_set_param
.thumb_func
zvp_hires_orig_set_param:
    push    {r3, r4, r5, r6, r7, lr}
    mov     r4, r0
    add     r7, sp, #0
    ldr     r0, zvp_hires_setparam_log_slot
    ldr.w   pc, [pc, #0]
.balign 4
.global zvp_hires_setparam_resume_slot
.hidden zvp_hires_setparam_resume_slot
zvp_hires_setparam_resume_slot:
    .word   0
.global zvp_hires_setparam_log_slot
.hidden zvp_hires_setparam_log_slot
zvp_hires_setparam_log_slot:
    .word   0

/* ZV-E10 libmpr.so :: mp4_tkhd_payload_serializer (0x0085D39C) Thumb-2 复原跳板
 *
 * 前 8 字节原厂序言 (libmpr.so 0x0085D39C..0x0085D3A3):
 *   2d e9 f0 4f  stmdb sp!, {r4, r5, r6, r7, r8, r9, sl, fp, lr}
 *   b7 b0        sub   sp, #220
 *   04 af        add   r7, sp, #16
 * 后续 0x0085D3A4 为 mov.w r8, #0，故恢复跳转目标为 (libmpr_base + 0x0085D3A4) | 1。
 */
.balign 4
.global zvp_opengate_orig_tkhd_ser
.hidden zvp_opengate_orig_tkhd_ser
.thumb_func
zvp_opengate_orig_tkhd_ser:
    stmdb   sp!, {r4, r5, r6, r7, r8, r9, sl, fp, lr}
    sub     sp, #220
    add     r7, sp, #16
    ldr.w   pc, [pc, #0]
.balign 4
.global zvp_opengate_tkhd_resume_slot
.hidden zvp_opengate_tkhd_resume_slot
zvp_opengate_tkhd_resume_slot:
    .word   0

.section .note.GNU-stack,"",%progbits
