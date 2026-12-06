;----------------------------------------------------------------------
; dcc_cp14.asm -- ARM7TDMI debug comms channel (CP14) accessors.
; TI ARM CGT (armcl) syntax, ARM state. SPDX-License-Identifier: GPL-2.0-or-later
;
; The host reaches these registers over JTAG while the core runs
; (`arm7_9 dcc_write` / `dcc_read`). Core view:
;   c0 control: bit 0 R = a host word waits for the core,
;               bit 1 W = the core's last word has not been read yet
;   c1 data:    MRC reads the host word (clears R), MCR posts a word (sets W)
;
; The instructions are written as .word: MRC/MCR p14,0,r0,cN,c0,0.
;
; C prototypes (call from ARM or Thumb code, the BX LR returns either way):
;   unsigned dcc_ctrl(void);
;   unsigned dcc_rd(void);       /* only after dcc_ctrl() & 1  */
;   void     dcc_wr(unsigned w); /* only after !(dcc_ctrl() & 2) */
;----------------------------------------------------------------------
        .arm
        .text

        .global dcc_ctrl
        .global dcc_rd
        .global dcc_wr

dcc_ctrl:
        .word   0xEE100E10              ; mrc p14,0,r0,c0,c0,0
        bx      lr

dcc_rd:
        .word   0xEE110E10              ; mrc p14,0,r0,c1,c0,0
        bx      lr

dcc_wr:
        .word   0xEE010E10              ; mcr p14,0,r0,c1,c0,0
        bx      lr

        .end
