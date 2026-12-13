#ifndef RBA_UPD7810_H
#define RBA_UPD7810_H
/* NEC uPD7810 / uPD78C11 CPU (the processor inside Taito's C-Chip). Written from the published instruction
   set: 8-bit registers V A B C D E H L (+ alternate set), EA, skip-based conditionals, ports, A/D converter,
   interrupt request flags. Timers and serial port are not used by the C-Chip programs and are left out. */
#include <stdint.h>

typedef struct UPD7810 {
    uint8_t v, a, b, c, d, e, h, l;
    uint8_t v2, a2, b2, c2, d2, e2, h2, l2;     /* alternate registers (EXA / EXX / EXH) */
    uint16_t ea, ea2, sp, pc;
    uint8_t psw;                                /* Z 40, SK 20, HC 10, L1 08, L0 04, CY 01 */
    uint8_t iff, halted;
    uint16_t irr;                               /* interrupt request flags (bit per source, see .c) */
    uint8_t mkl, mkh, anm, mm, mcc, ma, mb, mc, mf, eom, tmm, etmm, smh, sml, zcm, txb, tm0, tm1;
    uint8_t pa_out, pb_out, pc_out, pd_out, pf_out;
    long cycles;                                /* states executed */
    void *ctx;
    uint8_t (*rd)(void *ctx, uint16_t a);
    void (*wr)(void *ctx, uint16_t a, uint8_t v);
    uint8_t (*port_in)(void *ctx, int port);    /* 0 PA 1 PB 2 PC 3 PD 5 PF */
    void (*port_out)(void *ctx, int port, uint8_t v);
    uint8_t (*an_in)(void *ctx, int ch);        /* A/D input 0..7 (value 0..255) */
} UPD7810;

enum { UPD_IRQ_NMI = 0, UPD_IRQ_FT0, UPD_IRQ_FT1, UPD_IRQ_F1, UPD_IRQ_F2, UPD_IRQ_FE0, UPD_IRQ_FE1, UPD_IRQ_FEIN,
       UPD_IRQ_FAD, UPD_IRQ_FSR, UPD_IRQ_FST, UPD_IRQ_ER, UPD_IRQ_OV };

void upd7810_reset(UPD7810 *u);
void upd7810_set_irq(UPD7810 *u, int which);   /* latch an interrupt request flag (e.g. UPD_IRQ_F1 = INT1) */
int  upd7810_step(UPD7810 *u);                   /* one instruction or interrupt; returns states */
void upd7810_run(UPD7810 *u, long states);
#endif
