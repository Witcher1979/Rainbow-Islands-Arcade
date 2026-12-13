/* NEC uPD7810 / uPD78C11 CPU (see upd7810.h). */
#include "upd7810.h"
#include <string.h>

enum { Z = 0x40, SK = 0x20, HC = 0x10, L1 = 0x08, L0 = 0x04, CY = 0x01 };

#define RD(a) u->rd(u->ctx, (uint16_t)(a))
#define WR(a, v) u->wr(u->ctx, (uint16_t)(a), (uint8_t)(v))
static uint8_t fetch(UPD7810 *u) { uint8_t v = RD(u->pc); u->pc++; return v; }
static uint16_t fetchw(UPD7810 *u) { uint16_t v = fetch(u); return (uint16_t)(v | fetch(u) << 8); }
static uint16_t rdw(UPD7810 *u, uint16_t a) { return (uint16_t)(RD(a) | RD((uint16_t)(a + 1)) << 8); }
static void wrw(UPD7810 *u, uint16_t a, uint16_t v) { WR(a, v & 0xff); WR((uint16_t)(a + 1), v >> 8); }
static void push16(UPD7810 *u, uint16_t v) { u->sp--; WR(u->sp, v >> 8); u->sp--; WR(u->sp, v & 0xff); }
static uint16_t pop16(UPD7810 *u) { uint16_t v = RD(u->sp); u->sp++; v |= (uint16_t)(RD(u->sp) << 8); u->sp++; return v; }

static uint8_t *reg8(UPD7810 *u, int r) {
    switch (r & 7) { case 0: return &u->v; case 1: return &u->a; case 2: return &u->b; case 3: return &u->c;
                     case 4: return &u->d; case 5: return &u->e; case 6: return &u->h; default: return &u->l; }
}
#define BC ((uint16_t)(u->b << 8 | u->c))
#define DE ((uint16_t)(u->d << 8 | u->e))
#define HL ((uint16_t)(u->h << 8 | u->l))
static void setbc(UPD7810 *u, uint16_t v) { u->b = (uint8_t)(v >> 8); u->c = (uint8_t)v; }
static void setde(UPD7810 *u, uint16_t v) { u->d = (uint8_t)(v >> 8); u->e = (uint8_t)v; }
static void sethl(UPD7810 *u, uint16_t v) { u->h = (uint8_t)(v >> 8); u->l = (uint8_t)v; }
static uint16_t wa(UPD7810 *u, uint8_t off) { return (uint16_t)(u->v << 8 | off); }

/* rp addressing for LDAX/STAX/ALU-X: 1 (BC) 2 (DE) 3 (HL) 4 (DE+) 5 (HL+) 6 (DE-) 7 (HL-) */
static uint16_t rpx(UPD7810 *u, int k) {
    uint16_t a;
    switch (k) {
    case 1: return BC;
    case 2: return DE;
    case 3: return HL;
    case 4: a = DE; setde(u, (uint16_t)(a + 1)); return a;
    case 5: a = HL; sethl(u, (uint16_t)(a + 1)); return a;
    case 6: a = DE; setde(u, (uint16_t)(a - 1)); return a;
    default: a = HL; sethl(u, (uint16_t)(a - 1)); return a;
    }
}

static void setz(UPD7810 *u, int r) { if (r & 0xff) u->psw &= ~Z; else u->psw |= Z; }
static uint8_t add8(UPD7810 *u, uint8_t x, uint8_t y, int c) {
    int r = x + y + c;
    u->psw = (uint8_t)((u->psw & ~(Z | CY | HC)) | ((r & 0xff) ? 0 : Z) | (r > 0xff ? CY : 0) | (((x & 15) + (y & 15) + c) > 15 ? HC : 0));
    return (uint8_t)r;
}
static uint8_t sub8(UPD7810 *u, uint8_t x, uint8_t y, int c) {
    int r = x - y - c;
    u->psw = (uint8_t)((u->psw & ~(Z | CY | HC)) | ((r & 0xff) ? 0 : Z) | (r < 0 ? CY : 0) | (((x & 15) - (y & 15) - c) < 0 ? HC : 0));
    return (uint8_t)r;
}
static void skip_if(UPD7810 *u, int c) { if (c) u->psw |= SK; }

/* 8-bit ALU, slot k (see the opcode map): returns the value to store and *store = 1 if it is stored */
static uint8_t alu(UPD7810 *u, int k, uint8_t d, uint8_t s, int *store) {
    uint8_t r = d; *store = 0;
    switch (k) {
    case 0: r = s; *store = 1; break;                                         /* MVI */
    case 1: r = d & s; setz(u, r); *store = 1; break;                         /* AN */
    case 2: r = d ^ s; setz(u, r); *store = 1; break;                         /* XR */
    case 3: r = d | s; setz(u, r); *store = 1; break;                         /* OR */
    case 4: r = add8(u, d, s, 0); *store = 1; skip_if(u, !(u->psw & CY)); break;   /* ADDNC */
    case 5: sub8(u, d, s, 1); skip_if(u, !(u->psw & CY)); break;              /* GT: d > s */
    case 6: r = sub8(u, d, s, 0); *store = 1; skip_if(u, !(u->psw & CY)); break;   /* SUBNB */
    case 7: sub8(u, d, s, 0); skip_if(u, u->psw & CY); break;                 /* LT */
    case 8: r = add8(u, d, s, 0); *store = 1; break;                          /* ADD */
    case 9: setz(u, d & s); skip_if(u, !(u->psw & Z)); break;                 /* ON */
    case 10: r = add8(u, d, s, u->psw & CY); *store = 1; break;               /* ADC */
    case 11: setz(u, d & s); skip_if(u, u->psw & Z); break;                   /* OFF */
    case 12: r = sub8(u, d, s, 0); *store = 1; break;                         /* SUB */
    case 13: sub8(u, d, s, 0); skip_if(u, !(u->psw & Z)); break;              /* NE */
    case 14: r = sub8(u, d, s, u->psw & CY); *store = 1; break;               /* SBB */
    case 15: sub8(u, d, s, 0); skip_if(u, u->psw & Z); break;                 /* EQ */
    }
    return r;
}
/* 16-bit ALU on EA (prefix 74 x5-x7), same slots */
static void alu16(UPD7810 *u, int k, uint16_t s) {
    uint16_t d = u->ea; int32_t r;
    switch (k) {
    case 1: u->ea = d & s; setz(u, u->ea != 0); break;
    case 2: u->ea = d ^ s; setz(u, u->ea != 0); break;
    case 3: u->ea = d | s; setz(u, u->ea != 0); break;
    case 4: case 8: case 10:
        r = d + s + (k == 10 ? (u->psw & CY) : 0);
        u->psw = (uint8_t)((u->psw & ~(Z | CY | HC)) | ((r & 0xffff) ? 0 : Z) | (r > 0xffff ? CY : 0) | (((d & 15) + (s & 15)) > 15 ? HC : 0));
        u->ea = (uint16_t)r; if (k == 4) skip_if(u, !(u->psw & CY)); break;
    case 5: case 6: case 7: case 12: case 13: case 14: case 15:
        r = (int32_t)d - s - (k == 14 ? (u->psw & CY) : 0) - (k == 5 ? 1 : 0);
        u->psw = (uint8_t)((u->psw & ~(Z | CY | HC)) | ((r & 0xffff) ? 0 : Z) | (r < 0 ? CY : 0) | (((d & 15) - (s & 15)) < 0 ? HC : 0));
        if (k == 6 || k == 12 || k == 14) u->ea = (uint16_t)r;
        if (k == 5 || k == 6) skip_if(u, !(u->psw & CY));
        if (k == 7) skip_if(u, u->psw & CY);
        if (k == 13) skip_if(u, !(u->psw & Z));
        if (k == 15) skip_if(u, u->psw & Z);
        break;
    case 9: setz(u, (d & s) != 0); skip_if(u, !(u->psw & Z)); break;
    case 11: setz(u, (d & s) != 0); skip_if(u, u->psw & Z); break;
    }
}

/* special registers by the 64-prefix slot (low half: PA PB PC PD - PF MKH MKL; high half: ANM SMH - EOM - TMM) */
static uint8_t sreg_r(UPD7810 *u, int hi, int s) {
    if (!hi) switch (s) {
        /* port pins: bits set in the mode register are inputs, the others read back the output latch */
        case 0: return (uint8_t)(((u->port_in ? u->port_in(u->ctx, 0) : 0xff) & u->ma) | (u->pa_out & ~u->ma));
        case 1: return (uint8_t)(((u->port_in ? u->port_in(u->ctx, 1) : 0xff) & u->mb) | (u->pb_out & ~u->mb));
        case 2: return (uint8_t)(((u->port_in ? u->port_in(u->ctx, 2) : 0xff) & u->mc) | (u->pc_out & ~u->mc));
        case 3: return u->port_in ? u->port_in(u->ctx, 3) : u->pd_out;
        case 5: return u->port_in ? u->port_in(u->ctx, 5) : u->pf_out;
        case 6: return u->mkh; case 7: return u->mkl;
    }
    else switch (s) { case 0: return u->anm; case 1: return u->smh; case 3: return u->eom; case 5: return u->tmm; }
    return 0xff;
}
static void sreg_w(UPD7810 *u, int hi, int s, uint8_t v) {
    if (!hi) switch (s) {
        case 0: u->pa_out = v; if (u->port_out) u->port_out(u->ctx, 0, v); break;
        case 1: u->pb_out = v; if (u->port_out) u->port_out(u->ctx, 1, v); break;
        case 2: u->pc_out = v; if (u->port_out) u->port_out(u->ctx, 2, v); break;
        case 3: u->pd_out = v; if (u->port_out) u->port_out(u->ctx, 3, v); break;
        case 5: u->pf_out = v; if (u->port_out) u->port_out(u->ctx, 5, v); break;
        case 6: u->mkh = v; break; case 7: u->mkl = v; break;
    }
    else switch (s) { case 0: u->anm = v; break; case 1: u->smh = v; break; case 3: u->eom = v; break; case 5: u->tmm = v; break; }
}
static uint8_t cr(UPD7810 *u, int n) {                 /* A/D result registers */
    int ch;
    if (!(u->anm & 1)) ch = ((u->anm & 0x08) ? 4 : 0) + n;  /* scan mode: AN0-3 or AN4-7 */
    else ch = (u->anm >> 1) & 7;                            /* select mode: one channel */
    return u->an_in ? u->an_in(u->ctx, ch) : 0xff;
}

/* length of the instruction at pc (for skipping) */
static int ilen(UPD7810 *u, uint16_t pc) {
    uint8_t op = RD(pc), o = RD((uint16_t)(pc + 1));
    switch (op) {
    case 0x01: case 0x20: case 0x30: case 0x63: case 0x07: case 0x16: case 0x17: case 0x26: case 0x27: case 0x36: case 0x37:
    case 0x46: case 0x47: case 0x56: case 0x57: case 0x66: case 0x67: case 0x76: case 0x77: case 0x49: case 0x4a: case 0x4b:
    case 0x4e: case 0x4f: case 0xab: case 0xaf: case 0xbb: case 0xbf: case 0x4c: case 0x4d: case 0x60:
        return 2;
    case 0x04: case 0x14: case 0x24: case 0x34: case 0x44: case 0x40: case 0x54: case 0x05: case 0x15: case 0x25: case 0x35:
    case 0x45: case 0x55: case 0x65: case 0x71: case 0x75: case 0x64:
        return 3;
    case 0x48: return (o == 0x8b || o == 0x8f || o == 0x9b || o == 0x9f) ? 3 : 2;
    case 0x70: return ((o & 0x0e) == 0x0e && o < 0x40) || (o >= 0x68 && o <= 0x7f) ? 4 : 2;
    case 0x74: return (o < 0x80 || (o & 7) == 0) ? 3 : 2;
    }
    if (op >= 0x58 && op <= 0x5f) return 2;
    if (op >= 0x68 && op <= 0x6f) return 2;
    if (op >= 0x78 && op <= 0x7f) return 2;
    return 1;
}

void upd7810_reset(UPD7810 *u) {
    void *ctx = u->ctx; uint8_t (*rd)(void *, uint16_t) = u->rd; void (*wr)(void *, uint16_t, uint8_t) = u->wr;
    uint8_t (*pin)(void *, int) = u->port_in; void (*pout)(void *, int, uint8_t) = u->port_out; uint8_t (*an)(void *, int) = u->an_in;
    memset(u, 0, sizeof *u);
    u->ctx = ctx; u->rd = rd; u->wr = wr; u->port_in = pin; u->port_out = pout; u->an_in = an;
    u->mkl = u->mkh = 0xff; u->ma = u->mb = u->mc = 0xff;
}
void upd7810_set_irq(UPD7810 *u, int which) { u->irr |= (uint16_t)(1u << which); }

static int take_irq(UPD7810 *u) {
    static const struct { int flag, vec; uint8_t *dummy; } order[1];
    (void)order;
    if (u->irr & (1u << UPD_IRQ_NMI)) { u->irr &= ~(1u << UPD_IRQ_NMI); goto go_nmi; }
    if (!u->iff) return 0;
    {
        /* sources in priority order: flag, mask (register, bit), vector */
        static const int src[][4] = {
            {UPD_IRQ_FT0, 0, 0, 0x08}, {UPD_IRQ_FT1, 0, 1, 0x08},
            {UPD_IRQ_F1, 0, 2, 0x10}, {UPD_IRQ_F2, 0, 3, 0x10},
            {UPD_IRQ_FE0, 0, 4, 0x18}, {UPD_IRQ_FE1, 0, 5, 0x18},
            {UPD_IRQ_FEIN, 0, 6, 0x20}, {UPD_IRQ_FAD, 0, 7, 0x20},
            {UPD_IRQ_FSR, 1, 0, 0x28}, {UPD_IRQ_FST, 1, 1, 0x28} };
        for (unsigned i = 0; i < sizeof src / sizeof src[0]; i++) {
            if (!(u->irr & (1u << src[i][0]))) continue;
            uint8_t mask = src[i][1] ? u->mkh : u->mkl;
            if (mask & (1 << src[i][2])) continue;
            u->irr &= ~(1u << src[i][0]);
            if (u->halted) { u->halted = 0; }
            u->sp--; WR(u->sp, u->psw); push16(u, u->pc);
            u->psw &= ~(SK | L0 | L1); u->iff = 0; u->pc = (uint16_t)src[i][3];
            return 1;
        }
    }
    return 0;
go_nmi:
    if (u->halted) u->halted = 0;
    u->sp--; WR(u->sp, u->psw); push16(u, u->pc);
    u->psw &= ~(SK | L0 | L1); u->iff = 0; u->pc = 0x0004;
    return 1;
}

static int exec(UPD7810 *u, uint8_t op);

int upd7810_step(UPD7810 *u) {
    if (take_irq(u)) { u->cycles += 19; return 19; }
    if (u->halted) { u->cycles += 4; return 4; }
    if (u->psw & SK) {                                 /* skip this instruction */
        u->pc = (uint16_t)(u->pc + ilen(u, u->pc));
        u->psw &= ~(SK | L0 | L1);
        u->cycles += 4; return 4;
    }
    uint8_t op = fetch(u);
    uint8_t before = u->psw;
    /* string effect: a run of MVI A / LXI HL executes only the first */
    if (op == 0x69 && (before & L1)) { u->pc++; u->cycles += 4; return 4; }
    if (op == 0x34 && (before & L0)) { u->pc += 2; u->cycles += 4; return 4; }
    int c = exec(u, op);
    u->psw &= ~(L0 | L1);
    if (op == 0x69) u->psw |= L1;
    if (op == 0x34) u->psw |= L0;
    u->cycles += c;
    return c;
}
void upd7810_run(UPD7810 *u, long states) { long end = u->cycles + states; while (u->cycles < end) upd7810_step(u); }

static int exec48(UPD7810 *u) {
    uint8_t o = fetch(u);
    uint8_t *r;
    switch (o) {
    case 0x01: case 0x02: case 0x03: r = reg8(u, o); { int c0 = *r & 1; *r >>= 1; u->psw = (uint8_t)((u->psw & ~CY) | c0); skip_if(u, c0); } return 8;   /* SLRC */
    case 0x05: case 0x06: case 0x07: r = reg8(u, o - 4); { int c0 = *r >> 7; *r = (uint8_t)(*r << 1); u->psw = (uint8_t)((u->psw & ~CY) | c0); skip_if(u, c0); } return 8;  /* SLLC */
    case 0x08: skip_if(u, 0); return 8;                            /* SK NV (overflow flag not kept) */
    case 0x0a: skip_if(u, u->psw & CY); return 8;
    case 0x0b: skip_if(u, u->psw & HC); return 8;
    case 0x0c: skip_if(u, u->psw & Z); return 8;
    case 0x18: skip_if(u, 1); return 8;
    case 0x1a: skip_if(u, !(u->psw & CY)); return 8;
    case 0x1b: skip_if(u, !(u->psw & HC)); return 8;
    case 0x1c: skip_if(u, !(u->psw & Z)); return 8;
    case 0x21: case 0x22: case 0x23: r = reg8(u, o - 0x20); { int c0 = *r & 1; *r >>= 1; u->psw = (uint8_t)((u->psw & ~CY) | c0); } return 8;   /* SLR */
    case 0x25: case 0x26: case 0x27: r = reg8(u, o - 0x24); { int c0 = *r >> 7; *r = (uint8_t)(*r << 1); u->psw = (uint8_t)((u->psw & ~CY) | c0); } return 8;  /* SLL */
    case 0x28: u->pc = u->ea; return 8;                            /* JEA */
    case 0x29: push16(u, u->pc); u->pc = BC; return 17;            /* CALB */
    case 0x2a: u->psw &= ~CY; return 8;
    case 0x2b: u->psw |= CY; return 8;
    case 0x2d: case 0x2e: case 0x2f: u->ea = (uint16_t)(u->a * *reg8(u, o - 0x2c)); return 32;     /* MUL */
    case 0x31: case 0x32: case 0x33: r = reg8(u, o - 0x30); { int c0 = *r & 1; *r = (uint8_t)(*r >> 1 | (u->psw & CY) << 7); u->psw = (uint8_t)((u->psw & ~CY) | c0); } return 8;   /* RLR */
    case 0x35: case 0x36: case 0x37: r = reg8(u, o - 0x34); { int c0 = *r >> 7; *r = (uint8_t)(*r << 1 | (u->psw & CY)); u->psw = (uint8_t)((u->psw & ~CY) | c0); } return 8;     /* RLL */
    case 0x38: { uint8_t m = RD(HL); WR(HL, (uint8_t)(m << 4 | (u->a & 15))); u->a = (uint8_t)((u->a & 0xf0) | m >> 4); } return 17;   /* RLD */
    case 0x39: { uint8_t m = RD(HL); WR(HL, (uint8_t)(u->a << 4 | m >> 4)); u->a = (uint8_t)((u->a & 0xf0) | (m & 15)); } return 17;    /* RRD */
    case 0x3a: u->a = sub8(u, 0, u->a, 0); return 8;               /* NEGA */
    case 0x3b: u->halted = 1; return 12;                            /* HLT */
    case 0x3d: case 0x3e: case 0x3f: {                              /* DIV */
        r = reg8(u, o - 0x3c);
        if (*r) { uint16_t q = (uint16_t)(u->ea / *r), m = (uint16_t)(u->ea % *r); u->ea = q; *r = (uint8_t)m; }
        else { u->ea = 0xffff; *r = 0xff; }
        return 59;
    }
    case 0xa0: { int c0 = u->ea & 1; u->ea >>= 1; u->psw = (uint8_t)((u->psw & ~CY) | c0); } return 8;                  /* DSLR */
    case 0xa4: { int c0 = u->ea >> 15; u->ea = (uint16_t)(u->ea << 1); u->psw = (uint8_t)((u->psw & ~CY) | c0); } return 8;
    case 0xb0: { int c0 = u->ea & 1; u->ea = (uint16_t)(u->ea >> 1 | (u->psw & CY) << 15); u->psw = (uint8_t)((u->psw & ~CY) | c0); } return 8;
    case 0xb4: { int c0 = u->ea >> 15; u->ea = (uint16_t)(u->ea << 1 | (u->psw & CY)); u->psw = (uint8_t)((u->psw & ~CY) | c0); } return 8;
    case 0xa8: { uint16_t a = (uint16_t)(u->pc + 1 + u->a); u->c = RD(a); u->b = RD((uint16_t)(a + 1)); } return 17;   /* TABLE */
    case 0xbb: u->halted = 1; return 12;                            /* STOP */
    case 0xc0: case 0xc1: u->ea = 0; return 8;                      /* DMOV EA,ECNT/ECPT (timer not emulated) */
    case 0xd2: case 0xd3: return 14;
    }
    if (o >= 0x40 && o <= 0x4c) { int f = o - 0x40; skip_if(u, u->irr & (1u << f)); u->irr &= ~(1u << f); return 8; }  /* SKIT */
    if (o >= 0x60 && o <= 0x6c) { int f = o - 0x60; skip_if(u, !(u->irr & (1u << f))); u->irr &= ~(1u << f); return 8; } /* SKNIT */
    if (o >= 0x50 && o <= 0x54) return 8;
    if (o >= 0x70 && o <= 0x74) { skip_if(u, 1); return 8; }
    if ((o >= 0x82 && o <= 0x85) || (o >= 0x92 && o <= 0x95)) {      /* LDEAX / STEAX (DE) (HL) (DE++) (HL++) */
        int k = o & 0xf; uint16_t a;
        switch (k) { case 2: a = DE; break; case 3: a = HL; break; case 4: a = DE; setde(u, (uint16_t)(a + 2)); break; default: a = HL; sethl(u, (uint16_t)(a + 2)); break; }
        if (o < 0x90) u->ea = rdw(u, a); else wrw(u, a, u->ea);
        return 14;
    }
    if (o == 0x8b || o == 0x8f || o == 0x9b || o == 0x9f || o == 0x8c || o == 0x8d || o == 0x8e || o == 0x9c || o == 0x9d || o == 0x9e) {
        uint16_t a;
        switch (o & 0xf) {
        case 0xb: a = (uint16_t)(DE + fetch(u)); break;
        case 0xf: a = (uint16_t)(HL + fetch(u)); break;
        case 0xc: a = (uint16_t)(HL + u->a); break;
        case 0xd: a = (uint16_t)(HL + u->b); break;
        default: a = (uint16_t)(HL + u->ea); break;
        }
        if (o < 0x90) u->ea = rdw(u, a); else wrw(u, a, u->ea);
        return 20;
    }
    return 8;
}

static int exec4c(UPD7810 *u) {
    uint8_t o = fetch(u);
    switch (o) {
    case 0xc0: u->a = sreg_r(u, 0, 0); break; case 0xc1: u->a = sreg_r(u, 0, 1); break;
    case 0xc2: u->a = sreg_r(u, 0, 2); break; case 0xc3: u->a = sreg_r(u, 0, 3); break;
    case 0xc5: u->a = sreg_r(u, 0, 5); break; case 0xc6: u->a = u->mkh; break; case 0xc7: u->a = u->mkl; break;
    case 0xc8: u->a = u->anm; break; case 0xc9: u->a = u->smh; break; case 0xcb: u->a = u->eom; break; case 0xcd: u->a = u->tmm; break;
    case 0xd9: u->a = 0; break;
    case 0xe0: case 0xe1: case 0xe2: case 0xe3: u->a = cr(u, o - 0xe0); break;
    }
    return 10;
}
static int exec4d(UPD7810 *u) {
    uint8_t o = fetch(u), v = u->a;
    switch (o) {
    case 0xc0: sreg_w(u, 0, 0, v); break; case 0xc1: sreg_w(u, 0, 1, v); break; case 0xc2: sreg_w(u, 0, 2, v); break;
    case 0xc3: sreg_w(u, 0, 3, v); break; case 0xc5: sreg_w(u, 0, 5, v); break;
    case 0xc6: u->mkh = v; break; case 0xc7: u->mkl = v; break; case 0xc8: u->anm = v; break;
    case 0xc9: u->smh = v; break; case 0xca: u->sml = v; break; case 0xcb: u->eom = v; break; case 0xcc: u->etmm = v; break;
    case 0xcd: u->tmm = v; break; case 0xd0: u->mm = v; break; case 0xd1: u->mcc = v; break; case 0xd2: u->ma = v; break;
    case 0xd3: u->mb = v; break; case 0xd4: u->mc = v; break; case 0xd7: u->mf = v; break; case 0xd8: u->txb = v; break;
    case 0xda: u->tm0 = v; break; case 0xdb: u->tm1 = v; break; case 0xe8: u->zcm = v; break;
    }
    return 10;
}

static int exec(UPD7810 *u, uint8_t op) {
    int st;
    uint8_t t;
    switch (op) {
    case 0x00: return 4;
    case 0x01: u->a = RD(wa(u, fetch(u))); return 10;                                  /* LDAW */
    case 0x02: u->sp++; return 7;
    case 0x03: u->sp--; return 7;
    case 0x04: u->sp = fetchw(u); return 10;
    case 0x05: case 0x15: case 0x25: case 0x35: case 0x45: case 0x55: case 0x65: case 0x71: case 0x75: {   /* xxIW wa,byte */
        uint16_t a = wa(u, fetch(u)); uint8_t im = fetch(u); int k;
        switch (op) { case 0x05: k = 1; break; case 0x15: k = 3; break; case 0x25: k = 5; break; case 0x35: k = 7; break;
                      case 0x45: k = 9; break; case 0x55: k = 11; break; case 0x65: k = 13; break; case 0x71: k = 0; break; default: k = 15; }
        uint8_t r = alu(u, k, RD(a), im, &st); if (st) WR(a, r);
        return 19;
    }
    case 0x07: case 0x16: case 0x17: case 0x26: case 0x27: case 0x36: case 0x37: case 0x46: case 0x47:
    case 0x56: case 0x57: case 0x66: case 0x67: case 0x76: case 0x77: {                 /* xxI A,byte */
        int k;
        switch (op) { case 0x07: k = 1; break; case 0x16: k = 2; break; case 0x17: k = 3; break; case 0x26: k = 4; break; case 0x27: k = 5; break;
                      case 0x36: k = 6; break; case 0x37: k = 7; break; case 0x46: k = 8; break; case 0x47: k = 9; break; case 0x56: k = 10; break;
                      case 0x57: k = 11; break; case 0x66: k = 12; break; case 0x67: k = 13; break; case 0x76: k = 14; break; default: k = 15; }
        uint8_t r = alu(u, k, u->a, fetch(u), &st); if (st) u->a = r;
        return 7;
    }
    case 0x08: u->a = (uint8_t)(u->ea >> 8); return 4;
    case 0x09: u->a = (uint8_t)u->ea; return 4;
    case 0x0a: case 0x0b: case 0x0c: case 0x0d: case 0x0e: case 0x0f: u->a = *reg8(u, op - 8); return 4;
    case 0x10: t = u->v; u->v = u->v2; u->v2 = t; t = u->a; u->a = u->a2; u->a2 = t; { uint16_t x = u->ea; u->ea = u->ea2; u->ea2 = x; } return 4;   /* EXA */
    case 0x11: t = u->b; u->b = u->b2; u->b2 = t; t = u->c; u->c = u->c2; u->c2 = t; t = u->d; u->d = u->d2; u->d2 = t;
               t = u->e; u->e = u->e2; u->e2 = t; t = u->h; u->h = u->h2; u->h2 = t; t = u->l; u->l = u->l2; u->l2 = t; return 4;  /* EXX */
    case 0x50: t = u->h; u->h = u->h2; u->h2 = t; t = u->l; u->l = u->l2; u->l2 = t; return 4;   /* EXH */
    case 0x12: setbc(u, (uint16_t)(BC + 1)); return 7;
    case 0x13: setbc(u, (uint16_t)(BC - 1)); return 7;
    case 0x14: setbc(u, fetchw(u)); return 10;
    case 0x18: u->ea = (uint16_t)((u->ea & 0xff) | u->a << 8); return 4;
    case 0x19: u->ea = (uint16_t)((u->ea & 0xff00) | u->a); return 4;
    case 0x1a: case 0x1b: case 0x1c: case 0x1d: case 0x1e: case 0x1f: *reg8(u, op - 0x18) = u->a; return 4;
    case 0x20: { uint16_t a = wa(u, fetch(u)); uint8_t v = RD(a); v++; WR(a, v); setz(u, v); skip_if(u, v == 0); } return 16;   /* INRW */
    case 0x30: { uint16_t a = wa(u, fetch(u)); uint8_t v = RD(a); v--; WR(a, v); setz(u, v); skip_if(u, v == 0xff); } return 16; /* DCRW */
    case 0x21: u->pc = BC; return 4;                                                   /* JB */
    case 0x22: setde(u, (uint16_t)(DE + 1)); return 7;
    case 0x23: setde(u, (uint16_t)(DE - 1)); return 7;
    case 0x24: setde(u, fetchw(u)); return 10;
    case 0x29: case 0x2a: case 0x2b: case 0x2c: case 0x2d: case 0x2e: case 0x2f: u->a = RD(rpx(u, op - 0x28)); return 7;   /* LDAX */
    case 0x31: {                                                                       /* BLOCK */
        WR(DE, RD(HL)); setde(u, (uint16_t)(DE + 1)); sethl(u, (uint16_t)(HL + 1));
        u->c--; if (u->c != 0xff) u->pc--;
        return 13;
    }
    case 0x32: sethl(u, (uint16_t)(HL + 1)); return 7;
    case 0x33: sethl(u, (uint16_t)(HL - 1)); return 7;
    case 0x34: sethl(u, fetchw(u)); return 10;
    case 0x39: case 0x3a: case 0x3b: case 0x3c: case 0x3d: case 0x3e: case 0x3f: WR(rpx(u, op - 0x38), u->a); return 7;   /* STAX */
    case 0x40: { uint16_t a = fetchw(u); push16(u, u->pc); u->pc = a; } return 16;   /* CALL */
    case 0x41: case 0x42: case 0x43: { uint8_t *r = reg8(u, op - 0x40); (*r)++; setz(u, *r); skip_if(u, *r == 0); } return 4;   /* INR */
    case 0x51: case 0x52: case 0x53: { uint8_t *r = reg8(u, op - 0x50); (*r)--; setz(u, *r); skip_if(u, *r == 0xff); } return 4; /* DCR */
    case 0x44: u->ea = fetchw(u); return 10;                                           /* LXI EA */
    case 0x48: return exec48(u);
    case 0x49: case 0x4a: case 0x4b: { uint16_t a = op == 0x49 ? BC : op == 0x4a ? DE : HL; WR(a, fetch(u)); } return 10;   /* MVIX */
    case 0x4c: return exec4c(u);
    case 0x4d: return exec4d(u);
    case 0x4e: { uint8_t d = fetch(u); u->pc = (uint16_t)(u->pc + d); } return 10;    /* JRE + */
    case 0x4f: { uint8_t d = fetch(u); u->pc = (uint16_t)(u->pc + d - 256); } return 10;
    case 0x54: u->pc = fetchw(u); return 10;                                           /* JMP */
    case 0x60: {                                                                       /* register ALU */
        uint8_t o = fetch(u); int k = (o >> 3) & 15; uint8_t *r = reg8(u, o & 7), res;
        if (o < 0x80) { res = alu(u, k, *r, u->a, &st); if (st) *r = res; }          /* op r,A */
        else { res = alu(u, k, u->a, *r, &st); if (st) u->a = res; }                  /* op A,r */
        return 8;
    }
    case 0x61: {                                                                       /* DAA */
        uint8_t a = u->a, adj = 0; int cyo = u->psw & CY;
        if ((u->psw & HC) || (a & 15) > 9) adj |= 0x06;
        if (cyo || a > 0x99) { adj |= 0x60; cyo = 1; }
        u->a = add8(u, a, adj, 0); if (cyo) u->psw |= CY;
        return 4;
    }
    case 0x62: u->pc = pop16(u); u->psw = RD(u->sp); u->sp++; return 13;              /* RETI */
    case 0x63: WR(wa(u, fetch(u)), u->a); return 10;                                   /* STAW */
    case 0x64: {                                                                       /* special register, immediate */
        uint8_t o = fetch(u), im = fetch(u); int k = (o >> 3) & 15, hi = o >= 0x80, s = o & 7;
        uint8_t res = alu(u, k, k ? sreg_r(u, hi, s) : 0, im, &st); if (st) sreg_w(u, hi, s, res);
        return 14;
    }
    case 0x68: case 0x69: case 0x6a: case 0x6b: case 0x6c: case 0x6d: case 0x6e: case 0x6f: *reg8(u, op - 0x68) = fetch(u); return 7;   /* MVI */
    case 0x70: {
        uint8_t o = fetch(u);
        switch (o) {
        case 0x0e: wrw(u, fetchw(u), u->sp); return 20;
        case 0x0f: u->sp = rdw(u, fetchw(u)); return 20;
        case 0x1e: wrw(u, fetchw(u), BC); return 20;
        case 0x1f: setbc(u, rdw(u, fetchw(u))); return 20;
        case 0x2e: wrw(u, fetchw(u), DE); return 20;
        case 0x2f: setde(u, rdw(u, fetchw(u))); return 20;
        case 0x3e: wrw(u, fetchw(u), HL); return 20;
        case 0x3f: sethl(u, rdw(u, fetchw(u))); return 20;
        }
        if (o >= 0x68 && o <= 0x6f) { *reg8(u, o - 0x68) = RD(fetchw(u)); return 17; }
        if (o >= 0x78 && o <= 0x7f) { WR(fetchw(u), *reg8(u, o - 0x78)); return 17; }
        if (o >= 0x40 && o <= 0x43) { uint16_t r = (uint16_t)(u->ea + *reg8(u, o - 0x40)); u->psw = (uint8_t)((u->psw & ~(Z | CY)) | (r ? 0 : Z) | (r < u->ea ? CY : 0)); u->ea = r; return 11; }
        if (o >= 0x60 && o <= 0x63) { uint8_t s = *reg8(u, o - 0x60); uint16_t r = (uint16_t)(u->ea - s); u->psw = (uint8_t)((u->psw & ~(Z | CY)) | (r ? 0 : Z) | (s > u->ea ? CY : 0)); u->ea = r; return 11; }
        if (o >= 0x89 && (o & 7)) { int k = (o >> 3) & 15; uint8_t res = alu(u, k, u->a, RD(rpx(u, o & 7)), &st); if (st) u->a = res; return 11; }
        return 8;
    }
    case 0x72: u->sp--; WR(u->sp, u->psw); push16(u, u->pc); u->pc = 0x0060; return 16;   /* SOFTI */
    case 0x74: {
        uint8_t o = fetch(u); int k = (o >> 3) & 15;
        if (o < 0x80) { uint8_t *r = reg8(u, o & 7); uint8_t res = alu(u, k, *r, fetch(u), &st); if (st) *r = res; return 11; }
        if ((o & 7) == 0) { uint8_t res = alu(u, k, u->a, RD(wa(u, fetch(u))), &st); if (st) u->a = res; return 14; }   /* xxAW wa */
        if ((o & 7) >= 5) { uint16_t s = (o & 7) == 5 ? BC : (o & 7) == 6 ? DE : HL; alu16(u, k, s); return 11; }
        return 8;
    }
    case 0xa0: { uint16_t x = pop16(u); u->v = (uint8_t)(x >> 8); u->a = (uint8_t)x; } return 10;
    case 0xa1: setbc(u, pop16(u)); return 10;
    case 0xa2: setde(u, pop16(u)); return 10;
    case 0xa3: sethl(u, pop16(u)); return 10;
    case 0xa4: u->ea = pop16(u); return 10;
    case 0xa5: u->ea = BC; return 4;
    case 0xa6: u->ea = DE; return 4;
    case 0xa7: u->ea = HL; return 4;
    case 0xb5: setbc(u, u->ea); return 4;
    case 0xb6: setde(u, u->ea); return 4;
    case 0xb7: sethl(u, u->ea); return 4;
    case 0xa8: u->ea++; return 7;
    case 0xa9: u->ea--; return 7;
    case 0xaa: u->iff = 1; return 4;
    case 0xba: u->iff = 0; return 4;
    case 0xab: u->a = RD((uint16_t)(DE + fetch(u))); return 13;
    case 0xac: u->a = RD((uint16_t)(HL + u->a)); return 13;
    case 0xad: u->a = RD((uint16_t)(HL + u->b)); return 13;
    case 0xae: u->a = RD((uint16_t)(HL + u->ea)); return 13;
    case 0xaf: u->a = RD((uint16_t)(HL + fetch(u))); return 13;
    case 0xbb: WR((uint16_t)(DE + fetch(u)), u->a); return 13;
    case 0xbc: WR((uint16_t)(HL + u->a), u->a); return 13;
    case 0xbd: WR((uint16_t)(HL + u->b), u->a); return 13;
    case 0xbe: WR((uint16_t)(HL + u->ea), u->a); return 13;
    case 0xbf: WR((uint16_t)(HL + fetch(u)), u->a); return 13;
    case 0xb0: push16(u, (uint16_t)(u->v << 8 | u->a)); return 13;
    case 0xb1: push16(u, BC); return 13;
    case 0xb2: push16(u, DE); return 13;
    case 0xb3: push16(u, HL); return 13;
    case 0xb4: push16(u, u->ea); return 13;
    case 0xb8: u->pc = pop16(u); return 10;                                           /* RET */
    case 0xb9: u->pc = pop16(u); u->psw |= SK; return 10;                             /* RETS */
    }
    if (op >= 0x58 && op <= 0x5f) { uint8_t m = RD(wa(u, fetch(u))); skip_if(u, m & (1 << (op - 0x58))); return 10; }   /* BIT */
    if (op >= 0x78 && op <= 0x7f) { uint16_t a = (uint16_t)(0x800 | (op & 7) << 8 | fetch(u)); push16(u, u->pc); u->pc = a; return 13; }   /* CALF */
    if (op >= 0x80 && op <= 0x9f) { uint16_t v = (uint16_t)(0x80 + 2 * (op & 0x1f)); push16(u, u->pc); u->pc = rdw(u, v); return 16; }   /* CALT */
    if (op >= 0xc0) { int d = op & 0x3f; if (d & 0x20) d -= 64; u->pc = (uint16_t)(u->pc + d); return 10; }   /* JR */
    return 4;                                                                          /* undefined: NOP */
}
