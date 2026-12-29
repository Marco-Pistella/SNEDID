/* SNEDID.C - SNEDID V10, SetNvidiaEDID: modifies the cached EDID of an Nvidia G80+ card.
 *
 * The VBIOS keeps a copy of each monitor's EDID in the "KDASHARE" heap, inside the card's
 * PRAMIN window (registers 700000h-7FFFFFh), and takes the native timing from it.
 * SNEDID rewrites the first detailed timing descriptor (DTD) of block 0 and of the CEA
 * extension. The change is lost at reboot; change the video mode to apply it.
 *
 * Usage:
 *   SNEDID show                          every monitor record and its backup
 *   SNEDID reset [#ID]                   restores all the backups, or only record #ID
 *   SNEDID set=[#ID,]X,Y,F[,B][,force]   record #ID, or the monitor on screen
 *   SNEDID raw=[#ID,]<36 hex digits>[,force]
 *   SNEDID cea=[#ID,]off|on             remove the CEA extension, or add a minimal one
 *
 *   #ID    KDASHARE record in hex, always with the #: #C0
 *   X,Y,F  resolution and refresh rate in Hz (F may have 3 decimals: 59.94)
 *   B      percentage of the original blanking times to keep (default 100)
 *   raw    the 18 bytes of the DTD, in memory order
 *   force  write without checking that the monitor supports the timing
 *
 * Without #ID, set, raw and cea work on the monitor on screen: the first record that a head
 * shows (the Screen line of show), or the first with an EDID if none is known to be. Heads
 * are matched to records by timing, so two monitors with the same timing cannot be told
 * apart: SNEDID says so, and #ID picks the other one.
 *
 * set keeps the blanking times of the monitor's own DTD and the proportions between
 * front porch, sync and back porch (centering). Before the first change of a record its
 * original EDID is saved, one backup for each monitor, in a record appended to KDASHARE
 * or, if it does not fit, in SNEDID.SAV in the folder of the program. reset restores it
 * and deletes the backup.
 *
 * Registers are reached through the indirect ports of BAR5 (+08h address, +0Ch data).
 * SNEDID checks the signature at +00h and, if the data port is off (+04h bit 0), turns
 * it on; it stays on until reboot, so that PRAMIN.COM run afterwards reads real data.
 *
 * Above a clock limit that depends on card and connector the VBIOS discards the DTD (often
 * for 1280x1024@60). show reads the timing each head is really generating (PDISPLAY,
 * register layout as in nouveau, G80 to Blackwell), prints it in the Used row of the
 * monitor shown by that head and says whether the DTD is used.
 * The VBIOS is named after its INT 10h entry point (C000:xxxx), also shown by show.
 *
 * KDASHARE header: +08h version, +0Ch used size, +10h first record, +1Ch record count.
 * The heap has 32768 bytes, or fewer if PRAMIN (ending at 800000h) ends first; the free
 * space is that size minus the used size. The record count is the low word of +1Ch.
 *
 * Build (Open Watcom, 16-bit DOS, 386 or later):  wcl -bt=dos snedid.c
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <conio.h>
#include <i86.h>

#define SIG_KDAS    0x5341444BUL    /* "KDAS" */
#define SIG_HARE    0x45524148UL    /* "HARE" */
#define PRAMIN      0x700000UL
#define PRAMIN_TOP  0x7E0000UL      /* searched first */
#define PRAMIN_END  0x800000UL
#define BAR5_SIG    0x2469FDB9UL    /* read at +00h of the G80+ indirect access ports */
#define H_VERSION   0x08            /* heap header: version */
#define H_USED      0x0C            /*              used size, header included */
#define H_SPACE     0x8000UL        /* bytes available to KDASHARE */
#define H_FIRST     0x10            /*              offset of the first record */
#define H_COUNT     0x1C            /*              number of records (low word) */
#define MAXREC      512             /* at most 512 records */
#define BK_ID       0x4B424E53UL    /* "SNBK": backup record added by SNEDID */
#define BK_SRC      0x08            /*   ID of the saved record, 0 = free slot */
#define BK_INFO     0x0C            /*   EDID offset (low word), EDID length (high word) */
#define BK_DATA     0x10            /*   original EDID, 256 bytes */
#define BK_SIZE     0x110UL
#define SAVNAME     "SNEDID.SAV"    /* "SNDB" followed by struct backup entries */
#define MAXSAV      8

typedef unsigned __int64 u64;

enum { OP_SHOW, OP_RESET, OP_SET, OP_RAW, OP_CEA };
enum { BK_NONE, BK_HEAP, BK_FILE };

struct command {
    int op, has_id, force, cea_on;
    unsigned long id, f;            /* f = refresh rate in mHz */
    unsigned x, y, pct;
    unsigned char raw[18];
};

struct record { unsigned long addr, id, size; };

struct target {                     /* the EDID being handled */
    unsigned long id, rec;          /* record ID and register address */
    unsigned off, len;              /* EDID offset in the record; 128 or 256 bytes */
};

struct backup { unsigned long id, info; unsigned char data[256]; };

struct dtd { unsigned pc, ha, hb, va, vb, hfp, hsw, vfp, vsw, flags; };   /* pc in 10 kHz */

static unsigned g_io;               /* I/O base of the register window */
static struct record recs[MAXREC];
static unsigned nrec;
static struct backup sav[MAXSAV];
static unsigned nsav;
static char savpath[160] = SAVNAME; /* in the folder of the program */

/* ---- 32-bit port I/O (386 instructions, 66h prefix) ---- */
void outpd32(unsigned port, unsigned long value);
#pragma aux outpd32 = \
    0x51 0x50 0x66 0x58 0x89 0xDA 0x66 0xEF \
    parm [bx] [cx ax] \
    modify exact [ax dx];

unsigned long inpd32(unsigned port);
#pragma aux inpd32 = \
    0x66 0xED 0x66 0x50 0x58 0x5A \
    parm [dx] \
    value [dx ax] \
    modify exact [ax dx];

/* ---- register window: out (base+8), register ; in/out (base+0Ch), data ---- */
static unsigned long rr(unsigned long reg)
{
    outpd32(g_io + 8, reg);
    return inpd32(g_io + 12);
}

static void wr(unsigned long reg, unsigned long val)
{
    outpd32(g_io + 8, reg);
    outpd32(g_io + 12, val);
}

/* BAR5 +00h enables all the ports, +04h bit 0 the data ports. The VBIOS normally leaves
 * them on; if not, they are turned on. Returns 0 if that is not possible. */
static int open_window(void)
{
    unsigned long sig = inpd32(g_io), en;
    int was_off = 0;

    if (sig != BAR5_SIG) {
        printf("BAR5:     no signature (%08lXh at +00h): +04h not checked\n", sig);
        return 1;
    }
    en = inpd32(g_io + 4);
    if (en == 0xFFFFFFFFUL) {           /* all off: the ports read FFFFFFFFh */
        outpd32(g_io, 1);
        en = inpd32(g_io + 4);
        was_off = 1;
    }
    if (!(en & 1)) {
        outpd32(g_io + 4, en | 1);
        en = inpd32(g_io + 4);
        was_off = 1;
    }
    if (en == 0xFFFFFFFFUL || !(en & 1)) {
        puts("BAR5:     cannot enable the data port");
        return 0;
    }
    if (was_off)
        puts("BAR5:     data port was off: turned on until reboot");
    return 1;
}

static void rd_bytes(unsigned long reg, unsigned char *b, unsigned n)    /* n: multiple of 4 */
{
    unsigned i;
    unsigned long v;

    for (i = 0; i < n; i += 4) {
        v = rr(reg + i);
        b[i] = (unsigned char)v;
        b[i + 1] = (unsigned char)(v >> 8);
        b[i + 2] = (unsigned char)(v >> 16);
        b[i + 3] = (unsigned char)(v >> 24);
    }
}

static void wr_bytes(unsigned long reg, const unsigned char *b, unsigned n)
{
    unsigned i;

    for (i = 0; i < n; i += 4)
        wr(reg + i, (unsigned long)b[i] | ((unsigned long)b[i + 1] << 8) |
                    ((unsigned long)b[i + 2] << 16) | ((unsigned long)b[i + 3] << 24));
}

/* ---- PCI configuration mechanism #1 ---- */
static unsigned long pci_addr(unsigned bus, unsigned dev, unsigned fn, unsigned reg)
{
    return 0x80000000UL | ((unsigned long)bus << 16) | ((unsigned long)dev << 11) |
           ((unsigned long)fn << 8) | (reg & 0xFCu);
}

static unsigned long pci_rd(unsigned bus, unsigned dev, unsigned fn, unsigned reg)
{
    outpd32(0xCF8, pci_addr(bus, dev, fn, reg));
    return inpd32(0xCFC);
}

/* 16-bit write: the command register only, not the write-1-to-clear status bits */
static void pci_command(unsigned bus, unsigned dev, unsigned fn, unsigned value)
{
    outpd32(0xCF8, pci_addr(bus, dev, fn, 4));
    outpw(0xCFC, value);
}

static int pci_present(void)
{
    unsigned long v;

    outpd32(0xCF8, 0x80000000UL);
    v = inpd32(0xCF8);
    outpd32(0xCF8, 0);
    return v == 0x80000000UL;
}

/* With the card's I/O space disabled, the VGA PEL mask (3C6h) can still be written only
 * if another card answers: then this card is not the primary one. */
static int is_primary(unsigned bus, unsigned dev, unsigned fn)
{
    unsigned cmd = (unsigned)(pci_rd(bus, dev, fn, 4) & 0xFFFFUL);
    unsigned aa, bb;

    _disable();
    pci_command(bus, dev, fn, cmd & ~1u);
    aa = inp(0x3C6) & 0xFF;
    outp(0x3C6, aa ^ 0xFF);
    bb = inp(0x3C6) & 0xFF;
    if (bb != aa)
        outp(0x3C6, aa);                /* restore the other card's mask */
    pci_command(bus, dev, fn, cmd);
    _enable();
    return aa == bb;
}

/* 1 = primary Nvidia card found, 0 = none of the Nvidia cards is primary, -1 = none */
static int find_gpu(unsigned *bus, unsigned *dev, unsigned *fn, unsigned *devid)
{
    unsigned b, d, f, nf;
    unsigned long id;
    int result = -1;

    if (!pci_present())
        return -1;
    for (b = 0; b < 256; b++)
        for (d = 0; d < 32; d++) {
            if ((pci_rd(b, d, 0, 0) & 0xFFFFUL) == 0xFFFFUL)
                continue;
            nf = (pci_rd(b, d, 0, 0x0C) & 0x00800000UL) ? 8 : 1;     /* multifunction */
            for (f = 0; f < nf; f++) {
                id = pci_rd(b, d, f, 0);
                if ((id & 0xFFFFUL) != 0x10DE || (pci_rd(b, d, f, 8) >> 24) != 3)
                    continue;                                       /* not a display card */
                if (is_primary(b, d, f)) {
                    *bus = b;
                    *dev = d;
                    *fn = f;
                    *devid = (unsigned)(id >> 16);
                    return 1;
                }
                result = 0;
            }
        }
    return result;
}

/* first I/O BAR with an address: BAR5, then BAR0..BAR4. Returns its number, or -1 */
static int find_io_bar(unsigned bus, unsigned dev, unsigned fn, unsigned *io)
{
    static const unsigned order[6] = { 5, 0, 1, 2, 3, 4 };
    unsigned i, b, upper = 0;
    unsigned long v;

    for (b = 0; b < 5; b++)             /* skip the upper halves of 64-bit memory BARs */
        if (!(upper & (1u << b)) && (pci_rd(bus, dev, fn, 0x10 + 4 * b) & 7) == 4)
            upper |= 1u << (b + 1);
    for (i = 0; i < 6; i++) {
        b = order[i];
        if (upper & (1u << b))
            continue;
        v = pci_rd(bus, dev, fn, 0x10 + 4 * b);
        if ((v & 1) && (v & 0xFFFCUL)) {
            *io = (unsigned)(v & 0xFFFCUL);
            return (int)b;
        }
    }
    return -1;
}

/* I/O base used by the VBIOS itself: looks for "mov dx,cs:[var] / add dx,8 / out dx,eax"
 * in the C000h shadow and reads var */
static int vbios_io(unsigned *var, unsigned *io)
{
    const unsigned char far *p = (const unsigned char far *)MK_FP(0xC000, 0);
    unsigned i;

    if (p[0] != 0x55 || p[1] != 0xAA)
        return 0;
    for (i = 0; i < 0xE000u; i++)
        if (p[i] == 0x2E && p[i + 1] == 0x8B && p[i + 2] == 0x16 &&
            p[i + 5] == 0x83 && p[i + 6] == 0xC2 && p[i + 7] == 0x08 &&
            p[i + 8] == 0x66 && p[i + 9] == 0xEF) {
            *var = p[i + 3] | ((unsigned)p[i + 4] << 8);
            *io = *(const unsigned far *)MK_FP(0xC000, *var);
            return 1;
        }
    return 0;
}

/* offset of the VBIOS INT 10h handler: INT 10h, or INT 6Dh (set to the same entry by the
 * VBIOS) if something else hooked INT 10h */
static int vbios_entry(unsigned *off)
{
    static const unsigned vec[2] = { 0x10, 0x6D };
    const unsigned far *ivt;
    unsigned i;

    for (i = 0; i < 2; i++) {
        ivt = (const unsigned far *)MK_FP(0, vec[i] * 4);
        if (ivt[1] == 0xC000) {
            *off = ivt[0];
            return 1;
        }
    }
    return 0;
}

/* ---- KDASHARE heap ---- */

/* bytes the heap at h can use: 32768, or fewer if PRAMIN ends first */
static unsigned long heap_space(unsigned long h)
{
    return PRAMIN_END - h < H_SPACE ? PRAMIN_END - h : H_SPACE;
}
static unsigned long find_heap(void)
{
    unsigned long a;

    for (a = PRAMIN_TOP; a <= PRAMIN_END - 0x40; a += 16)
        if (rr(a) == SIG_KDAS && rr(a + 4) == SIG_HARE)
            return a;
    for (a = PRAMIN; a < PRAMIN_TOP; a += 16)
        if (rr(a) == SIG_KDAS && rr(a + 4) == SIG_HARE)
            return a;
    return 0;
}

/* validates the heap and reads its records into recs[]. Every record must be a multiple
 * of 4, 10h..10000h bytes long, and first offset + all sizes must equal the used size */
static int load_heap(unsigned long h)
{
    unsigned long count = rr(h + H_COUNT) & 0xFFFFUL;
    unsigned long used = rr(h + H_USED), off = rr(h + H_FIRST), sz;

    nrec = 0;
    if (count == 0 || count > MAXREC || (used & 3) || used > PRAMIN_END - h || off < 0x20 ||
        (off & 3) || off > used)
        return 0;
    while (nrec < (unsigned)count) {
        if (used - off < 0x10)
            return 0;
        sz = rr(h + off + 4);
        if (sz < 0x10 || sz > 0x10000UL || (sz & 3) || sz > used - off)
            return 0;
        recs[nrec].addr = h + off;
        recs[nrec].id = rr(h + off);
        recs[nrec].size = sz;
        nrec++;
        off += sz;
    }
    return off == used;
}

/* index of the first record from 'start' on (only the one with the given ID, if has_id)
 * with an EDID header at +8, +0Ch, ...; -1 if there is none */
static int find_edid(unsigned start, int has_id, unsigned long id, struct target *t)
{
    unsigned i;
    unsigned long off;

    for (i = start; i < nrec; i++) {
        if (recs[i].id == BK_ID || (has_id && recs[i].id != id) || recs[i].size < 136)
            continue;
        for (off = 8; off + 128 <= recs[i].size; off += 4)
            if (rr(recs[i].addr + off) == 0xFFFFFF00UL &&
                rr(recs[i].addr + off + 4) == 0x00FFFFFFUL) {
                t->id = recs[i].id;
                t->rec = recs[i].addr;
                t->off = (unsigned)off;
                t->len = off + 256 <= recs[i].size ? 256 : 128;
                return (int)i;
            }
    }
    return -1;
}

static void read_edid(const struct target *t, unsigned char *e)      /* e[256] */
{
    memset(e, 0, 256);
    rd_bytes(t->rec + t->off, e, t->len);
}

static int write_edid(const struct target *t, const unsigned char *e, unsigned len)
{
    static unsigned char check[256];

    wr_bytes(t->rec + t->off, e, len);
    rd_bytes(t->rec + t->off, check, len);
    return memcmp(check, e, len) == 0;
}

/* ---- EDID blocks ---- */
static unsigned sum8(const unsigned char *b, unsigned n)
{
    unsigned i, s = 0;

    for (i = 0; i < n; i++)
        s += b[i];
    return s & 0xFF;
}

static int has_cea(const unsigned char *e, unsigned len)
{
    return len == 256 && e[126] >= 1 && e[128] == 0x02;
}

static int checksums_ok(const unsigned char *e, unsigned len)
{
    return sum8(e, 128) == 0 && (!has_cea(e, len) || sum8(e + 128, 128) == 0);
}

static int dtd_present(const unsigned char *b)
{
    return (b[0] | b[1]) != 0;
}

/* offset of the first DTD in the CEA extension block c, 0 if there is none */
static unsigned cea_dtd(const unsigned char *c)
{
    unsigned d = c[2];

    return (d >= 4 && d <= 109 && dtd_present(c + d)) ? d : 0;
}

/* ---- detailed timing descriptors ---- */
static void decode(const unsigned char *b, struct dtd *t)
{
    t->pc = b[0] | ((unsigned)b[1] << 8);
    t->ha = b[2] | ((unsigned)(b[4] >> 4) << 8);
    t->hb = b[3] | ((unsigned)(b[4] & 15) << 8);
    t->va = b[5] | ((unsigned)(b[7] >> 4) << 8);
    t->vb = b[6] | ((unsigned)(b[7] & 15) << 8);
    t->hfp = b[8] | ((unsigned)((b[11] >> 6) & 3) << 8);
    t->hsw = b[9] | ((unsigned)((b[11] >> 4) & 3) << 8);
    t->vfp = (b[10] >> 4) | ((unsigned)((b[11] >> 2) & 3) << 4);
    t->vsw = (b[10] & 15) | ((unsigned)(b[11] & 3) << 4);
    t->flags = b[17];
}

static void encode(const struct dtd *t, unsigned char *b)   /* leaves bytes 12-16 alone */
{
    b[0] = (unsigned char)t->pc;
    b[1] = (unsigned char)(t->pc >> 8);
    b[2] = (unsigned char)t->ha;
    b[3] = (unsigned char)t->hb;
    b[4] = (unsigned char)(((t->ha >> 8) << 4) | (t->hb >> 8));
    b[5] = (unsigned char)t->va;
    b[6] = (unsigned char)t->vb;
    b[7] = (unsigned char)(((t->va >> 8) << 4) | (t->vb >> 8));
    b[8] = (unsigned char)t->hfp;
    b[9] = (unsigned char)t->hsw;
    b[10] = (unsigned char)(((t->vfp & 15) << 4) | (t->vsw & 15));
    b[11] = (unsigned char)(((t->hfp >> 8) << 6) | ((t->hsw >> 8) << 4) |
                            ((t->vfp >> 4) << 2) | (t->vsw >> 4));
    b[17] = (unsigned char)t->flags;
}

static unsigned long hfreq(const struct dtd *t)                 /* Hz */
{
    unsigned long ht = (unsigned long)t->ha + t->hb;

    return ht ? ((unsigned long)t->pc * 10000UL + ht / 2) / ht : 0;
}

static unsigned long vfreq(const struct dtd *t)                 /* mHz (field rate) */
{
    u64 num = (u64)t->pc * 10000000UL;
    u64 den = (u64)(t->ha + t->hb) * (t->va + t->vb);

    if (t->flags & 0x80) {                                      /* interlaced */
        num *= 2;
        den = (u64)(t->ha + t->hb) * (2 * (t->va + t->vb) + 1);
    }
    return den ? (unsigned long)((num + den / 2) / den) : 0;
}

/* monitor name (descriptor FCh) or, without it, maker and product code */
static void monitor_name(const unsigned char *e, char *name)        /* name[16] */
{
    unsigned i, k, id;

    for (i = 54; i <= 108; i += 18) {
        if (e[i] || e[i + 1] || e[i + 2] || e[i + 3] != 0xFC)
            continue;
        for (k = 0; k < 13 && e[i + 5 + k] != 0x0A; k++)
            name[k] = (e[i + 5 + k] >= 32 && e[i + 5 + k] < 127) ? e[i + 5 + k] : '?';
        while (k && name[k - 1] == ' ')
            k--;
        name[k] = 0;
        if (k)
            return;
    }
    id = ((unsigned)e[8] << 8) | e[9];
    sprintf(name, "%c%c%c %02X%02X", '@' + ((id >> 10) & 31), '@' + ((id >> 5) & 31),
            '@' + (id & 31), e[11], e[10]);
}

static void dtd_row(const char *label, const unsigned char *b, int present)
{
    struct dtd t;
    char res[12], tot[12], hs[12], vs[12];
    unsigned y, yt;
    unsigned long hf, vf;

    if (!present) {
        printf("%-4s|not present\n", label);
        return;
    }
    decode(b, &t);
    hf = hfreq(&t);
    vf = vfreq(&t);
    y = t.va;
    yt = t.va + t.vb;
    if (t.flags & 0x80) {
        y *= 2;
        yt = 2 * yt + 1;
    }
    sprintf(res, "%ux%u", t.ha, y);
    sprintf(tot, "%ux%u", t.ha + t.hb, yt);
    sprintf(hs, "+%u/%u", t.hfp, t.hsw);
    sprintf(vs, "+%u/%u", t.vfp, t.vsw);
    printf("%-4s|%3u.%02u MHz|%-9s|%-9s|%8s|%5s|%3lu.%03lu kHz|%3lu.%03lu Hz|%02X\n",
           label, t.pc / 100, t.pc % 100, res, tot, hs, vs,
           hf / 1000, hf % 1000, vf / 1000, vf % 1000, t.flags);
}

/* the DTDs of the EDID e: block 0 and, if present, CEA extension */
static void dtd_table(const unsigned char *e, unsigned len)
{
    unsigned d;

    puts("DTD |Bandwidth |Res      |Total_res| HSync  |VSync|HFreq      |VFreq     |Flags");
    puts("----+----------+---------+---------+--------+-----+-----------+----------+-----");
    dtd_row("Blk0", e + 0x36, dtd_present(e + 0x36));
    if (has_cea(e, len)) {
        d = cea_dtd(e + 128);
        dtd_row("CEA", e + 128 + d, d != 0);
    }
}

/* ---- new timing ---- */

/* num/den rounded up, ignoring fractions below 0.05 (rounding noise of the input rate) */
static unsigned long round_up(u64 num, u64 den)
{
    return (unsigned long)((num * 20 + den * 19) / (den * 20));
}

/* front porch and sync in the same proportions as in the reference blanking */
static void split(unsigned blank, unsigned fp0, unsigned sw0, unsigned blank0,
                  unsigned *fp, unsigned *sw)
{
    unsigned f = (unsigned)(((unsigned long)blank * fp0 + blank0 / 2) / blank0);
    unsigned s = (unsigned)(((unsigned long)blank * sw0 + blank0 / 2) / blank0);

    if (f == 0)
        f = 1;
    if (s == 0)
        s = 1;
    while (f + s >= blank) {            /* keep at least 1 of back porch */
        if (s > f)
            s--;
        else
            f--;
    }
    *fp = f;
    *sw = s;
}

/* DTD nd for x*y at f mHz, keeping pct% of the blanking times of the reference DTD.
 * Returns NULL, or the reason why it cannot be built. */
static const char *make_dtd(const unsigned char *ref, unsigned x, unsigned y,
                            unsigned long f, unsigned pct, unsigned char *nd)
{
    struct dtd r, t;
    u64 den, a, b;
    unsigned long ht, vt, g;

    decode(ref, &r);
    if (r.flags & 0x80)
        return "the original timing is interlaced";
    if (!r.pc || !r.ha || !r.va || !r.hb || !r.vb || r.hfp + r.hsw > r.hb ||
        r.vfp + r.vsw > r.vb)
        return "the original timing is not valid";

    /* vertical blanking time / frame time = a / den */
    den = (u64)r.pc * 1000000000UL;
    a = (u64)r.vb * (r.ha + r.hb) * pct * f;
    if (a >= den)
        return "refresh rate too high for the original blanking time";
    if ((u64)y * a > (u64)4095 * (den - a))     /* check before narrowing to 32 bits */
        return "vertical blanking out of the DTD limits";
    vt = y + round_up((u64)y * a, den - a);
    if (vt < y + 3UL)
        vt = y + 3UL;

    /* horizontal blanking time / line time = b / den */
    b = (u64)r.hb * pct * f * vt;
    if (b >= den)
        return "resolution too high for the original blanking time";
    if ((u64)x * b > (u64)4095 * (den - b))
        return "horizontal blanking out of the DTD limits";
    g = r.ha + r.hb;                    /* same granularity as the original total */
    g = (g % 8 == 0) ? 8 : (g % 4 == 0) ? 4 : (g % 2 == 0) ? 2 : 1;
    ht = g * round_up((u64)x * den, (den - b) * g);
    while (ht < x + 3UL)
        ht += g;
    if (ht - x > 4095)
        return "horizontal blanking out of the DTD limits";

    a = ((u64)ht * vt * f + 5000000UL) / 10000000UL;        /* pixel clock, 10 kHz */
    if (a == 0 || a > 65535UL)
        return "pixel clock out of the DTD limits (0.01-655.35 MHz)";

    t.pc = (unsigned)a;
    t.ha = x;
    t.va = y;
    t.hb = (unsigned)(ht - x);
    t.vb = (unsigned)(vt - y);
    split(t.hb, r.hfp, r.hsw, r.hb, &t.hfp, &t.hsw);
    split(t.vb, r.vfp, r.vsw, r.vb, &t.vfp, &t.vsw);
    if (t.hfp > 1023 || t.hsw > 1023 || t.vfp > 63 || t.vsw > 63)
        return "porches or sync out of the DTD limits";
    t.flags = r.flags;
    memcpy(nd, ref, 18);                /* image size and borders */
    encode(&t, nd);
    return NULL;
}

/* ---- what the monitor supports, according to its EDID ---- */
struct limits {
    unsigned x, y;                      /* requested resolution */
    int fits, has_range;
    unsigned bx, by;                    /* largest listed resolution */
    unsigned long vmin, vmax;           /* range limits descriptor, mHz */
    unsigned long hmin, hmax;           /* Hz */
    unsigned long pmax, tmds;           /* 10 kHz, 0 = not declared */
    unsigned long lvmin, lvmax;         /* envelope of the listed timings */
    unsigned long lhmax, lpmax;
};

static void add_mode(struct limits *l, unsigned x, unsigned y, unsigned long vf)
{
    if (x >= l->x && y >= l->y)
        l->fits = 1;
    if ((unsigned long)x * y > (unsigned long)l->bx * l->by) {
        l->bx = x;
        l->by = y;
    }
    if (vf && (l->lvmin == 0 || vf < l->lvmin))
        l->lvmin = vf;
    if (vf > l->lvmax)
        l->lvmax = vf;
}

static void add_dtd(struct limits *l, const unsigned char *b)
{
    struct dtd t;

    decode(b, &t);
    add_mode(l, t.ha, (t.flags & 0x80) ? 2 * t.va : t.va, vfreq(&t));
    if (hfreq(&t) > l->lhmax)
        l->lhmax = hfreq(&t);
    if (t.pc > l->lpmax)
        l->lpmax = t.pc;
}

static void add_vic(struct limits *l, unsigned v)      /* CEA short video descriptor */
{
    if (v >= 129 && v <= 192)
        v &= 0x7F;                                      /* "native" flag */
    if (v == 4 || v == 19 || v == 41 || v == 47 || (v >= 60 && v <= 62))
        add_mode(l, 1280, 720, 0);
    else if (v == 16 || (v >= 31 && v <= 34) || v == 63 || v == 64)
        add_mode(l, 1920, 1080, 0);
    else if ((v >= 93 && v <= 97) || (v >= 103 && v <= 107))
        add_mode(l, 3840, 2160, 0);
    else if (v >= 98 && v <= 102)
        add_mode(l, 4096, 2160, 0);
}

static void add_cea(struct limits *l, const unsigned char *c)
{
    unsigned d = c[2], i, k, n, tag;
    unsigned long oui, clk;

    if (d < 4 || d > 127)
        return;
    for (i = 4; i < d; i += n + 1) {                    /* data block collection */
        tag = c[i] >> 5;
        n = c[i] & 31;
        if (i + n >= d)
            break;
        if (tag == 2)
            for (k = 1; k <= n; k++)
                add_vic(l, c[i + k]);
        if (tag != 3 || n < 5)
            continue;
        oui = c[i + 1] | ((unsigned long)c[i + 2] << 8) | ((unsigned long)c[i + 3] << 16);
        clk = 0;
        if (oui == 0x000C03UL && n >= 7)                /* HDMI: max TMDS clock */
            clk = c[i + 7] * 500UL;
        else if (oui == 0xC45DD8UL)                     /* HDMI Forum */
            clk = c[i + 5] * 500UL;
        if (clk > l->tmds)
            l->tmds = clk;
    }
    for (i = d; i + 18 <= 127 && dtd_present(c + i); i += 18)
        add_dtd(l, c + i);
}

static void read_limits(struct limits *l, const unsigned char *e, unsigned len)
{
    static const unsigned est[17][3] = {                /* established timings */
        {720, 400, 70}, {720, 400, 88}, {640, 480, 60}, {640, 480, 67}, {640, 480, 72},
        {640, 480, 75}, {800, 600, 56}, {800, 600, 60}, {800, 600, 72}, {800, 600, 75},
        {832, 624, 75}, {1024, 768, 87}, {1024, 768, 60}, {1024, 768, 70},
        {1024, 768, 75}, {1280, 1024, 75}, {1152, 870, 75}
    };
    const unsigned char *d;
    unsigned i, x, y;

    for (i = 0; i < 17; i++)
        if (e[35 + i / 8] & (0x80 >> (i % 8)))
            add_mode(l, est[i][0], est[i][1], est[i][2] * 1000UL);

    for (i = 38; i < 54; i += 2) {                      /* standard timings */
        if (e[i] == 0 || (e[i] == 1 && e[i + 1] == 1))
            continue;
        x = (e[i] + 31) * 8;
        switch (e[i + 1] >> 6) {
        case 0:  y = e[19] >= 3 ? x * 10 / 16 : x; break;
        case 1:  y = x * 3 / 4; break;
        case 2:  y = x * 4 / 5; break;
        default: y = x * 9 / 16; break;
        }
        add_mode(l, x, y, (60 + (e[i + 1] & 63)) * 1000UL);
    }

    for (i = 54; i <= 108; i += 18) {                   /* four 18-byte descriptors */
        d = e + i;
        if (dtd_present(d)) {
            add_dtd(l, d);
        } else if (d[2] == 0 && d[3] == 0xFD) {         /* monitor range limits */
            l->has_range = 1;
            l->vmin = (d[5] + ((d[4] & 3) == 3 ? 255u : 0u)) * 1000UL;
            l->vmax = (d[6] + ((d[4] & 2) ? 255u : 0u)) * 1000UL;
            l->hmin = (d[7] + ((d[4] & 12) == 12 ? 255u : 0u)) * 1000UL;
            l->hmax = (d[8] + ((d[4] & 8) ? 255u : 0u)) * 1000UL;
            l->pmax = d[9] * 1000UL;
            if (d[9] && d[10] == 4 && e[19] >= 4)       /* CVT: 0.25 MHz precision */
                l->pmax -= (d[12] >> 2) * 25UL;
        }
    }

    if (has_cea(e, len))
        add_cea(l, e + 128);
}

static int in_range(const char *name, unsigned long v, unsigned long lo, unsigned long hi,
                    const char *unit)                   /* v, lo, hi in thousandths */
{
    if (v + 500 >= lo && v <= hi + 500)                 /* EDID limits are integers */
        return 1;
    printf("Not supported: %s %lu.%03lu %s (monitor: %lu-%lu %s)\n",
           name, v / 1000, v % 1000, unit, lo / 1000, hi / 1000, unit);
    return 0;
}

static int max_clock(const char *name, unsigned long pc, unsigned long max)
{
    if (!max || pc <= max)
        return 1;
    printf("Not supported: pixel clock %lu.%02lu MHz (%s: %lu.%02lu MHz)\n",
           pc / 100, pc % 100, name, max / 100, max % 100);
    return 0;
}

/* 1 if the monitor described by the EDID e supports the DTD nd; prints why not */
static int monitor_supports(const unsigned char *e, unsigned len, const unsigned char *nd)
{
    static struct limits l;
    struct dtd t;
    int ok = 1;

    decode(nd, &t);
    if (!t.pc || !t.ha || !t.va || !t.hsw || !t.vsw || t.hfp + t.hsw > t.hb ||
        t.vfp + t.vsw > t.vb) {
        puts("Not a valid timing: zero values or sync outside the blanking");
        return 0;
    }
    memset(&l, 0, sizeof l);
    l.x = t.ha;
    l.y = (t.flags & 0x80) ? 2 * t.va : t.va;
    read_limits(&l, e, len);

    if (l.bx && !l.fits) {
        printf("Not supported: %ux%u (largest monitor mode: %ux%u)\n", l.x, l.y, l.bx, l.by);
        ok = 0;
    }
    if (l.has_range) {
        ok &= in_range("VFreq", vfreq(&t), l.vmin, l.vmax, "Hz");
        ok &= in_range("HFreq", hfreq(&t), l.hmin, l.hmax, "kHz");
        ok &= max_clock("monitor max", t.pc, l.pmax);
    } else {                            /* no range limits: stay within the listed timings */
        if (l.lvmax)
            ok &= in_range("VFreq", vfreq(&t), l.lvmin, l.lvmax, "Hz");
        if (l.lhmax)
            ok &= in_range("HFreq", hfreq(&t), 0, l.lhmax, "kHz");
        ok &= max_clock("fastest listed", t.pc, l.lpmax);
    }
    ok &= max_clock("HDMI max", t.pc, l.tmds);
    return ok;
}

/* ---- backup: a "SNBK" record in KDASHARE, or an entry in SNEDID.SAV ---- */
/* SNEDID.SAV goes in the folder of the program, not in the current one */
static void set_sav_path(const char *prog)
{
    const char *p = prog + strlen(prog);
    size_t n;

    while (p > prog && p[-1] != '\\' && p[-1] != '/' && p[-1] != ':')
        p--;
    n = (size_t)(p - prog);
    if (n + sizeof SAVNAME <= sizeof savpath) {
        memcpy(savpath, prog, n);
        strcpy(savpath + n, SAVNAME);
    }
}

static void sav_load(void)
{
    char magic[4];
    FILE *f = fopen(savpath, "rb");

    nsav = 0;
    if (f == NULL)
        return;
    if (fread(magic, 1, 4, f) == 4 && memcmp(magic, "SNDB", 4) == 0)
        while (nsav < MAXSAV && fread(&sav[nsav], sizeof sav[0], 1, f) == 1)
            nsav++;
    fclose(f);
}

static int sav_store(void)              /* deletes the file when it has no entries left */
{
    FILE *f;
    int ok;

    if (nsav == 0)
        return remove(savpath) == 0;
    f = fopen(savpath, "wb");
    if (f == NULL)
        return 0;
    ok = fwrite("SNDB", 1, 4, f) == 4 && fwrite(sav, sizeof sav[0], nsav, f) == nsav;
    if (fclose(f) != 0)
        ok = 0;
    return ok;
}

static void sav_delete(unsigned long id)
{
    unsigned i, n = 0;

    for (i = 0; i < nsav; i++)
        if (sav[i].id != id)
            sav[n++] = sav[i];
    if (n != nsav) {
        nsav = n;
        if (!sav_store())
            puts("Warning: cannot update " SAVNAME);
    }
}

static unsigned long edid_info(const struct target *t)
{
    return t->off | ((unsigned long)t->len << 16);
}

/* a backup is used only for the same record layout and monitor (header, maker,
 * product, serial number: first 16 bytes) */
static int matches(unsigned long info, const unsigned char *data, const struct target *t,
                   const unsigned char *cur)
{
    return info == edid_info(t) && memcmp(data, cur, 16) == 0;
}

/* index in recs[] of the backup record of src (0 = a free one), -1 if none */
static int bk_slot(unsigned long src)
{
    unsigned i;

    for (i = 0; i < nrec; i++)
        if (recs[i].id == BK_ID && recs[i].size == BK_SIZE && rr(recs[i].addr + BK_SRC) == src)
            return (int)i;
    return -1;
}

/* copies the backup of target t into data[256] and tells where it was found */
static int get_backup(const struct target *t, const unsigned char *cur, unsigned char *data)
{
    int i = bk_slot(t->id);
    unsigned k;

    if (i >= 0) {
        rd_bytes(recs[i].addr + BK_DATA, data, 256);
        if (matches(rr(recs[i].addr + BK_INFO), data, t, cur))
            return BK_HEAP;
    }
    for (k = 0; k < nsav; k++)
        if (sav[k].id == t->id && matches(sav[k].info, sav[k].data, t, cur)) {
            memcpy(data, sav[k].data, 256);
            return BK_FILE;
        }
    return BK_NONE;
}

/* appends an empty backup record; 0 if there is no room: in the heap (32768 bytes, never
 * beyond PRAMIN) or in the count of 512 records */
static unsigned long heap_append(unsigned long h)
{
    unsigned long used = rr(h + H_USED), count = rr(h + H_COUNT), space = heap_space(h);
    unsigned long r = h + used, k;

    if ((count & 0xFFFFUL) >= MAXREC || used > space || space - used < BK_SIZE)
        return 0;
    for (k = 0; k < BK_SIZE; k += 4)
        wr(r + k, 0);
    wr(r, BK_ID);
    wr(r + 4, BK_SIZE);
    wr(h + H_USED, used + BK_SIZE);
    wr(h + H_COUNT, count + 1);
    if (load_heap(h))
        return r;
    wr(h + H_USED, used);               /* the writes did not take: undo */
    wr(h + H_COUNT, count);
    load_heap(h);
    return 0;
}

/* saves cur[256] in KDASHARE, or else in SNEDID.SAV */
static int save_backup(unsigned long h, const struct target *t, const unsigned char *cur)
{
    static unsigned char check[256];
    unsigned long r;
    unsigned k;
    int i;

    i = bk_slot(t->id);                 /* old copy of another monitor: overwrite it */
    if (i < 0)
        i = bk_slot(0);                 /* slot freed by a previous reset */
    r = i >= 0 ? recs[i].addr : heap_append(h);
    if (r) {
        wr(r + BK_SRC, 0);
        wr_bytes(r + BK_DATA, cur, 256);
        wr(r + BK_INFO, edid_info(t));
        wr(r + BK_SRC, t->id);          /* last: now the backup is valid */
        rd_bytes(r + BK_DATA, check, 256);
        if (memcmp(check, cur, 256) == 0 && rr(r + BK_SRC) == t->id)
            return BK_HEAP;
        wr(r + BK_SRC, 0);
    }
    for (k = 0; k < nsav && sav[k].id != t->id; k++)
        ;
    if (k == MAXSAV)
        return BK_NONE;
    sav[k].id = t->id;
    sav[k].info = edid_info(t);
    memcpy(sav[k].data, cur, 256);
    if (k == nsav)
        nsav++;
    return sav_store() ? BK_FILE : BK_NONE;
}

/* deletes the backup record recs[i]: the last backup record takes its place and the heap
 * shrinks. If the last record is not a backup, the slot is only marked free, because
 * records that belong to the BIOS are never moved. */
static void delete_backup(unsigned long h, int i)
{
    unsigned long dst = recs[i].addr, last = recs[nrec - 1].addr, k;

    wr(dst + BK_SRC, 0);
    if (recs[nrec - 1].id != BK_ID || recs[nrec - 1].size != BK_SIZE)
        return;
    if (last != dst)
        for (k = 0; k < BK_SIZE; k += 4)
            wr(dst + k, rr(last + k));
    for (;;) {
        for (k = 0; k < BK_SIZE; k += 4)
            wr(last + k, 0);
        wr(h + H_USED, rr(h + H_USED) - BK_SIZE);
        wr(h + H_COUNT, rr(h + H_COUNT) - 1);
        if (!load_heap(h))
            return;
        last = recs[nrec - 1].addr;     /* drop free slots left at the end too */
        if (recs[nrec - 1].id != BK_ID || recs[nrec - 1].size != BK_SIZE ||
            rr(last + BK_SRC) != 0)
            return;
    }
}

/* ---- commands ---- */
static void print_heap(unsigned long h)
{
    unsigned long used = rr(h + H_USED), space = heap_space(h);

    printf("KDASHARE: found at %06lXh - records: %u - first at +%lXh\n",
           h, nrec, rr(h + H_FIRST));
    printf("          Version: %lXh\n", rr(h + H_VERSION));
    printf("          Size:    %lXh (%lu bytes)\n", space, space);
    printf("          Used:    %lXh (%lu bytes)\n", used, used);
    if (used <= space)
        printf("          Free:    %lXh (%lu bytes)\n", space - used, space - used);
    else
        printf("          Free:    overflow -%lXh (-%lu bytes)\n", used - space, used - space);
}

/* ---- timing on screen: armed state of the display heads ---- */
struct head { unsigned long khz; unsigned ha, va, ht, vt, hfp, hsw, vfp, vsw; };
enum { H_FREE, H_CURRENT, H_ORIGINAL, H_FALLBACK };

static struct head heads[4];            /* active heads only */
static unsigned nheads, hnum[4];
static unsigned long hrec[4];           /* record shown by the head */
static int hstate[4], heads_readable;

static int read_head(unsigned chip, unsigned n, struct head *m)     /* 0 = head off */
{
    unsigned long tot, syn, blke, blks, o;

    if (chip < 0xD0) {                          /* G80 to GF11x */
        o = n * 0x540UL + 4;
        blke = rr(0x610AE8UL + o);
        blks = rr(0x610AF0UL + o);
        tot = rr(0x610AF8UL + o);
        syn = rr(0x610B00UL + o);
        m->khz = rr(0x610AD0UL + o) & 0x3FFFFFUL;
    } else if (chip < 0x140) {                  /* GF119, Kepler, Maxwell, Pascal */
        o = n * 0x300UL;
        tot = rr(0x640414UL + o);
        syn = rr(0x640418UL + o);
        blke = rr(0x64041CUL + o);
        blks = rr(0x640420UL + o);
        m->khz = rr(0x640450UL + o) / 1000;
    } else {                                    /* Volta to Ada, Blackwell */
        o = 0x8000UL + n * (chip < 0x1B0 ? 0x400UL : 0x800UL);
        tot = rr(0x682064UL + o);
        syn = rr(0x682068UL + o);
        blke = rr(0x68206CUL + o);
        blks = rr(0x682070UL + o);
        m->khz = (rr(0x68200CUL + o) & 0x7FFFFFFFUL) / 1000;
    }
    m->ht = (unsigned)(tot & 0xFFFF);
    m->vt = (unsigned)(tot >> 16);
    if (m->khz < 1000 || m->khz > 1200000UL || m->ht >= 0x4000 || m->vt >= 0x4000 ||
        (blks & 0xFFFF) >= m->ht || (blks >> 16) >= m->vt ||
        (blks & 0xFFFF) <= (blke & 0xFFFF) || (blks >> 16) <= (blke >> 16))
        return 0;
    m->ha = (unsigned)((blks & 0xFFFF) - (blke & 0xFFFF));      /* active = blank start - end */
    m->va = (unsigned)((blks >> 16) - (blke >> 16));
    m->hsw = (unsigned)(syn & 0xFFFF) + 1;                      /* sync end + 1 */
    m->vsw = (unsigned)(syn >> 16) + 1;
    m->hfp = m->ht - (unsigned)(blks & 0xFFFF) - 1;
    m->vfp = m->vt - (unsigned)(blks >> 16) - 1;
    return 1;
}

/* same raster and clock (within 0.5%) as the DTD b */
static int dtd_is(const struct head *m, const unsigned char *b)
{
    struct dtd t;
    unsigned long khz;

    if (!dtd_present(b))
        return 0;
    decode(b, &t);
    khz = t.pc * 10UL;
    return m->ha == t.ha && m->va == t.va && m->ht == t.ha + t.hb && m->vt == t.va + t.vb &&
           m->khz >= khz - khz / 200 && m->khz <= khz + khz / 200;
}

static int edid_has(const struct head *m, const unsigned char *e, unsigned len)
{
    unsigned d;

    if (dtd_is(m, e + 0x36))
        return 1;
    d = has_cea(e, len) ? cea_dtd(e + 128) : 0;
    return d && dtd_is(m, e + 128 + d);
}

/* index of the head given to record id, -1 if none */
static int head_of(unsigned long id)
{
    unsigned k;

    for (k = 0; k < nheads; k++)
        if (hstate[k] != H_FREE && hrec[k] == id)
            return (int)k;
    return -1;
}

/* the cached EDID of t differs from the original one in its backup: changed by SNEDID */
static int changed(const struct target *t)
{
    static unsigned char e[256], o[256];

    read_edid(t, e);
    return get_backup(t, e, o) != BK_NONE && memcmp(e, o, t->len) != 0;
}

/* gives the heads to the records: first the ones showing a cached DTD, then an original
 * one (backup); a head showing something else (fallback) goes to a record changed by
 * SNEDID, whose new DTD is the likely cause, or else to the first one left without */
static void scan_heads(void)
{
    static unsigned char e[256], o[256];
    unsigned chip = (unsigned)(rr(0) >> 20) & 0x1FF, n, k;
    struct target t;
    int i, pass, ok;

    nheads = 0;
    heads_readable = chip < 0x1C0;
    for (n = 0; heads_readable && n < (chip < 0xD0 ? 2u : 4u); n++)
        if (read_head(chip, n, &heads[nheads])) {
            hnum[nheads] = n;
            hstate[nheads] = H_FREE;
            nheads++;
        }
    for (pass = 0; pass < 4; pass++)    /* cached DTD, original DTD, fallback: changed, any */
        for (i = find_edid(0, 0, 0, &t); i >= 0; i = find_edid(i + 1, 0, 0, &t)) {
            if (head_of(t.id) >= 0)
                continue;
            read_edid(&t, e);
            if (pass == 1 && get_backup(&t, e, o) == BK_NONE)
                continue;
            if (pass == 2 && !changed(&t))
                continue;
            for (k = 0; k < nheads; k++) {
                if (hstate[k] != H_FREE)
                    continue;
                ok = pass == 0 ? edid_has(&heads[k], e, t.len) :
                     pass == 1 ? edid_has(&heads[k], o, t.len) : 1;
                if (ok) {
                    hstate[k] = pass == 0 ? H_CURRENT : pass == 1 ? H_ORIGINAL : H_FALLBACK;
                    hrec[k] = t.id;
                    break;
                }
            }
        }
}

/* a head timing as a row of the DTD table */
static void head_row(const char *label, const struct head *m)
{
    char res[12], tot[12], hs[12], vs[12];
    unsigned long hf, vf;

    hf = (m->khz * 1000UL + m->ht / 2) / m->ht;
    vf = (unsigned long)(((u64)m->khz * 1000000UL + (u64)m->ht * m->vt / 2) /
                         ((u64)m->ht * m->vt));
    sprintf(res, "%ux%u", m->ha, m->va);
    sprintf(tot, "%ux%u", m->ht, m->vt);
    sprintf(hs, "+%u/%u", m->hfp, m->hsw);
    sprintf(vs, "+%u/%u", m->vfp, m->vsw);
    printf("%-4s|%3lu.%02lu MHz|%-9s|%-9s|%8s|%5s|%3lu.%03lu kHz|%3lu.%03lu Hz|--\n",
           label, m->khz / 1000, m->khz % 1000 / 10, res, tot, hs, vs,
           hf / 1000, hf % 1000, vf / 1000, vf % 1000);
}

/* where the backup of t is; one made for another monitor is never used */
static void print_backup(const struct target *t, const unsigned char *cur)
{
    static const char other[] = " (other monitor: ignored)";
    unsigned char head[16];
    unsigned k;
    int i = bk_slot(t->id), found = 0;

    if (i >= 0) {
        rd_bytes(recs[i].addr + BK_DATA, head, 16);
        printf("Backup: in KDASHARE, record @ %06lXh%s\n", recs[i].addr,
               matches(rr(recs[i].addr + BK_INFO), head, t, cur) ? "" : other);
        found = 1;
    }
    for (k = 0; k < nsav; k++)
        if (sav[k].id == t->id) {
            printf("Backup: in %s%s\n", SAVNAME,
                   matches(sav[k].info, sav[k].data, t, cur) ? "" : other);
            found = 1;
        }
    if (!found)
        puts("Backup: none");
}

/* native or changed by SNEDID (orig = the EDID in the backup, if there is one) */
static const char *cea_state(const unsigned char *cur, const unsigned char *orig, unsigned len)
{
    int now = has_cea(cur, len), was = orig ? has_cea(orig, len) : now;

    if (now)
        return was ? "present" : "added by SNEDID";
    return was ? "removed by SNEDID" : "not present";
}

/* one monitor: name, addresses, backup, screen, DTDs and, if a head shows it, the timing
 * in use; cur[256] receives its EDID */
static void print_record(const struct target *t, unsigned char *cur)
{
    static unsigned char orig[256];
    char name[16], line[80];
    unsigned n;
    int k, backup;

    read_edid(t, cur);
    backup = get_backup(t, cur, orig) != BK_NONE;
    monitor_name(cur, name);
    sprintf(line, "==[ #%02lX  %s ]", t->id, name);
    for (n = strlen(line); n < 79; n++)
        line[n] = '=';
    line[79] = 0;
    puts(line);
    printf("Record %06lXh  EDID %06lXh  Checksum %s  CEA: %s\n", t->rec, t->rec + t->off,
           checksums_ok(cur, t->len) ? "Ok" : "Fail",
           cea_state(cur, backup ? orig : NULL, t->len));
    print_backup(t, cur);
    k = head_of(t->id);
    if (!heads_readable)
        puts("Screen: head timing not readable on this GPU");
    else if (nheads == 0)
        puts("Screen: no active head found");
    else if (k < 0)
        puts("Screen: not shown on any head");
    else if (hstate[k] == H_CURRENT)
        printf("Screen: head %u uses this DTD\n", hnum[k]);
    else if (hstate[k] == H_ORIGINAL)
        printf("Screen: head %u still uses the original DTD (change mode, or rejected)\n",
               hnum[k]);
    else
        printf("Screen: VBIOS fallback, the DTD is not used: head %u runs Used\n", hnum[k]);
    dtd_table(cur, t->len);
    if (k >= 0)
        head_row("Used", &heads[k]);
}

/* every record with an EDID */
static int show_all(unsigned char *cur)
{
    struct target t;
    int i, n = 0;

    for (i = find_edid(0, 0, 0, &t); i >= 0; i = find_edid(i + 1, 0, 0, &t), n++) {
        puts("");
        print_record(&t, cur);
    }
    if (n == 0)
        puts("EDID record: Not found");
    return n ? 0 : 1;
}

/* the record set, raw and cea work on: #ID if given; otherwise the first one whose monitor
 * is on screen, or the first with an EDID if none is known to be; < 0 if not found */
static int find_target(const struct command *c, struct target *t)
{
    int i;

    if (!c->has_id)
        for (i = find_edid(0, 0, 0, t); i >= 0; i = find_edid(i + 1, 0, 0, t))
            if (head_of(t->id) >= 0)
                return i;
    return find_edid(0, c->has_id, c->id, t);
}

/* without #ID: warns if the monitor on screen may be another one than t, that is one with
 * no head of its own that is changed by SNEDID or cannot be told apart from t */
static void warn_guess(const struct target *t)
{
    static unsigned char e[256], o[256];
    struct target s;
    int i, k = head_of(t->id), t_changed = changed(t);

    for (i = find_edid(0, 0, 0, &s); i >= 0; i = find_edid(i + 1, 0, 0, &s)) {
        if (s.id == t->id || head_of(s.id) >= 0)
            continue;
        read_edid(&s, e);
        if (k < 0 || (hstate[k] == H_FALLBACK && !t_changed) || changed(&s) ||
            edid_has(&heads[k], e, s.len) ||
            (get_backup(&s, e, o) != BK_NONE && edid_has(&heads[k], o, s.len))) {
            printf("Note: the monitor on screen may be #%02lX, not #%02lX (to choose, add #ID)\n",
                   s.id, t->id);
            return;
        }
    }
}

/* creates the backup of cur unless there is one already; 0 if it cannot */
static int ensure_backup(unsigned long h, const struct target *t, const unsigned char *cur,
                         int where)
{
    if (where != BK_NONE) {
        puts("Backup already present: not recreated");
        return 1;
    }
    where = save_backup(h, t, cur);
    if (where == BK_NONE) {
        puts("Error: cannot save the backup, nothing written");
        return 0;
    }
    if (where == BK_HEAP)
        printf("Backup saved in KDASHARE, record @ %06lXh\n", recs[bk_slot(t->id)].addr);
    else
        puts("Backup saved in " SAVNAME " (no room in KDASHARE)");
    return 1;
}

/* set and raw */
static int change(unsigned long h, const struct command *c, const struct target *t,
                  unsigned char *cur)
{
    static unsigned char orig[256];
    unsigned char nd[18];
    const char *err;
    unsigned d;
    int where;

    puts("");
    where = get_backup(t, cur, orig);   /* timing and limits come from the original EDID */
    if (where == BK_NONE)
        memcpy(orig, cur, 256);

    if (c->op == OP_RAW) {
        memcpy(nd, c->raw, 18);
    } else {
        if (!dtd_present(orig + 0x36)) {
            puts("Error: block 0 has no DTD to take the blanking times from");
            return 1;
        }
        err = make_dtd(orig + 0x36, c->x, c->y, c->f, c->pct, nd);
        if (err) {
            printf("Error: %s\n", err);
            return 1;
        }
    }
    if (!c->force) {
        if (!checksums_ok(orig, t->len)) {
            puts("Not written: bad EDID checksum (add ,force to write anyway)");
            return 1;
        }
        if (!monitor_supports(orig, t->len, nd)) {
            puts("Not written: add ,force to write it anyway");
            return 1;
        }
    }
    if (!ensure_backup(h, t, cur, where))
        return 1;

    memcpy(cur + 0x36, nd, 18);
    cur[127] = (unsigned char)(0 - sum8(cur, 127));
    d = has_cea(cur, t->len) ? cea_dtd(cur + 128) : 0;
    if (!d && has_cea(cur, t->len) && has_cea(orig, t->len))
        d = cea_dtd(orig + 128);
    if (d) {
        memcpy(cur + 128 + d, nd, 18);
        cur[255] = (unsigned char)(0 - sum8(cur + 128, 127));
    }
    if (!write_edid(t, cur, d ? 256 : 128)) {
        puts("Error: write verification failed (use reset)");
        return 1;
    }
    printf("New timing of #%02lX, written and verified:\n", t->id);
    dtd_table(cur, t->len);
    puts("Change the video mode, then SNEDID show: the Screen line says if it is in use.");
    if ((nd[0] | ((unsigned)nd[1] << 8)) >= 16500)
        puts("Note: 165 MHz or more, some cards/connectors reject it and fall back.");
    return 0;
}

/* cea=off removes the CEA extension of the cached EDID; cea=on adds a minimal CEA-861
 * revision 3 one, with the preferred timing of block 0 as its only DTD */
static int change_cea(unsigned long h, const struct command *c, const struct target *t,
                      unsigned char *cur)
{
    static unsigned char orig[256];
    int now = has_cea(cur, t->len);

    puts("");
    if (c->cea_on == now) {
        printf("CEA extension %s: nothing to do\n", now ? "already present" : "not present");
        return 0;
    }
    if (c->cea_on && t->len < 256) {
        puts("Error: no room for a CEA extension in this EDID record");
        return 1;
    }
    if (!ensure_backup(h, t, cur, get_backup(t, cur, orig)))
        return 1;
    if (c->cea_on) {
        if (cur[126])
            printf("Note: replaces the block with tag %02Xh\n", cur[128]);
        memset(cur + 128, 0, 128);
        cur[128] = 0x02;
        cur[129] = 0x03;
        cur[130] = 4;                   /* no data blocks */
        if (dtd_present(cur + 0x36)) {
            cur[131] = 1;               /* one native DTD */
            memcpy(cur + 132, cur + 0x36, 18);
        }
        cur[255] = (unsigned char)(0 - sum8(cur + 128, 127));
        cur[126] = 1;
        if (cur[18] == 1 && cur[19] < 3) {
            cur[19] = 3;
            puts("Note: EDID revision raised to 1.3, needed for CEA");
        }
    } else {
        cur[126] = 0;
        if (t->len == 256)
            memset(cur + 128, 0, 128);
    }
    cur[127] = (unsigned char)(0 - sum8(cur, 127));
    if (!write_edid(t, cur, t->len)) {
        puts("Error: write verification failed (use reset)");
        return 1;
    }
    printf("CEA extension of #%02lX %s, written and verified:\n", t->id,
           c->cea_on ? "added" : "removed");
    dtd_table(cur, t->len);
    puts("Change the video mode, then SNEDID show: the Screen line says if it is in use.");
    return 0;
}

static int reset_record(unsigned long h, unsigned long id)
{
    static unsigned char cur[256], orig[256];
    struct target t;
    char name[16];
    int where;

    if (find_edid(0, 1, id, &t) < 0) {
        printf("EDID record #%02lX: Not found\n", id);
        return 0;
    }
    read_edid(&t, cur);
    where = get_backup(&t, cur, orig);
    if (where == BK_NONE) {
        printf("Error: no backup of this monitor for record #%02lX\n", id);
        return 0;
    }
    if (!write_edid(&t, orig, t.len)) {
        printf("Error: record #%02lX not restored, backup kept\n", id);
        return 0;
    }
    if (bk_slot(id) >= 0)
        delete_backup(h, bk_slot(id));
    sav_delete(id);
    monitor_name(orig, name);
    printf("#%02lX  %s: restored from %s, backup deleted\n",
           id, name, where == BK_HEAP ? "KDASHARE" : SAVNAME);
    dtd_table(orig, t.len);
    return 1;
}

static void add_id(unsigned long *ids, unsigned *n, unsigned long id)
{
    unsigned i;

    for (i = 0; i < *n; i++)
        if (ids[i] == id)
            return;
    if (id && *n < 16)
        ids[(*n)++] = id;
}

/* without an ID, restores every record that has a backup */
static int reset(unsigned long h, const struct command *c)
{
    unsigned long ids[16];
    unsigned i, n = 0;
    int done = 0;

    if (c->has_id) {
        if (bk_slot(c->id) < 0) {
            for (i = 0; i < nsav && sav[i].id != c->id; i++)
                ;
            if (i == nsav) {
                printf("Error: no backup for record #%02lX, nothing to reset\n", c->id);
                return 1;
            }
        }
        return reset_record(h, c->id) ? 0 : 1;
    }
    for (i = 0; i < nrec; i++)
        if (recs[i].id == BK_ID && recs[i].size == BK_SIZE)
            add_id(ids, &n, rr(recs[i].addr + BK_SRC));
    for (i = 0; i < nsav; i++)
        add_id(ids, &n, sav[i].id);
    if (n == 0) {
        puts("Error: no backup found, nothing to reset");
        return 1;
    }
    for (i = 0; i < n; i++)
        done |= reset_record(h, ids[i]);
    return done ? 0 : 1;
}

/* ---- command line ---- */
static int parse_id(const char *s, unsigned long *id)
{
    char *end;

    if (*s++ != '#' || !isxdigit((unsigned char)*s) || strlen(s) > 8)
        return 0;
    *id = strtoul(s, &end, 16);
    return *end == 0 && *id != 0;
}

/* decimal number with at most dec decimals, scaled by 10^dec, within lo..hi */
static int parse_num(const char *s, int dec, unsigned long lo, unsigned long hi,
                     unsigned long *v)
{
    unsigned long n = 0;
    int digits = 0, frac = -1;

    for (; *s; s++) {
        if (*s == '.' && frac < 0 && dec) {
            frac = 0;
            continue;
        }
        if (!isdigit((unsigned char)*s) || n > 100000UL || (frac >= 0 && ++frac > dec))
            return 0;
        n = n * 10 + (*s - '0');
        digits++;
    }
    for (frac = frac < 0 ? 0 : frac; frac < dec; frac++)
        n *= 10;
    *v = n;
    return digits && n >= lo && n <= hi;
}

/* "cea=" argument: [#ID,]off|on */
static int parse_cea(char *s, struct command *c)
{
    char *tok = strtok(s, ",");

    if (tok && tok[0] == '#') {
        if (!parse_id(tok, &c->id))
            return 0;
        c->has_id = 1;
        tok = strtok(NULL, ",");
    }
    if (!tok || strtok(NULL, ","))
        return 0;
    c->cea_on = stricmp(tok, "on") == 0;
    return c->cea_on || stricmp(tok, "off") == 0;
}

/* "set=" and "raw=" arguments; s is modified */
static int parse_values(char *s, struct command *c)
{
    char *tok[6], *p;
    unsigned n = 0, i = 0, k;
    unsigned long x, y, pct = 100;
    char byte[3];

    for (p = strtok(s, ","); p; p = strtok(NULL, ",")) {
        if (n == 6)
            return 0;
        tok[n++] = p;
    }
    if (n && stricmp(tok[n - 1], "force") == 0) {
        c->force = 1;
        n--;
    }
    if (n == 0)
        return 0;
    if (c->op == OP_RAW) {
        if (tok[0][0] == '#') {
            if (!parse_id(tok[0], &c->id))
                return 0;
            c->has_id = 1;
            i = 1;
        }
        if (n - i != 1 || strlen(tok[i]) != 36 ||
            strspn(tok[i], "0123456789abcdefABCDEF") != 36)
            return 0;
        byte[2] = 0;
        for (k = 0; k < 18; k++) {
            byte[0] = tok[i][2 * k];
            byte[1] = tok[i][2 * k + 1];
            c->raw[k] = (unsigned char)strtoul(byte, NULL, 16);
        }
        return 1;
    }
    if (tok[0][0] == '#') {
        if (!parse_id(tok[0], &c->id))
            return 0;
        c->has_id = 1;
        i = 1;
    }
    if (n - i < 3 || n - i > 4 ||
        !parse_num(tok[i], 0, 8, 4095, &x) || !parse_num(tok[i + 1], 0, 8, 4095, &y) ||
        !parse_num(tok[i + 2], 3, 1000, 500000UL, &c->f) ||
        (n - i == 4 && !parse_num(tok[i + 3], 0, 10, 400, &pct)))
        return 0;
    c->x = (unsigned)x;
    c->y = (unsigned)y;
    c->pct = (unsigned)pct;
    return 1;
}

static int parse_args(int argc, char **argv, struct command *c)
{
    memset(c, 0, sizeof *c);
    if (argc < 2)
        return 0;
    if (stricmp(argv[1], "show") == 0)
        return argc == 2;
    if (stricmp(argv[1], "reset") == 0) {
        c->op = OP_RESET;
        if (argc == 2)
            return 1;
        c->has_id = 1;
        return argc == 3 && parse_id(argv[2], &c->id);
    }
    if (argc != 2)
        return 0;
    if (strnicmp(argv[1], "cea=", 4) == 0) {
        c->op = OP_CEA;
        return parse_cea(argv[1] + 4, c);
    }
    if (strnicmp(argv[1], "set=", 4) == 0)
        c->op = OP_SET;
    else if (strnicmp(argv[1], "raw=", 4) == 0)
        c->op = OP_RAW;
    else
        return 0;
    return parse_values(argv[1] + 4, c);
}

int main(int argc, char **argv)
{
    static unsigned char cur[256];
    struct command c;
    struct target t;
    unsigned bus, dev, fn, devid, var, vio, ent;
    unsigned long h;
    int r, bar;

    set_sav_path(argv[0]);
    puts("SNEDID V10 - SetNvidiaEDID: modifies the cached EDID of Nvidia G80+ cards");
    if (!parse_args(argc, argv, &c)) {
        puts("Usage: SNEDID show\n"
             "       SNEDID reset [#ID]\n"
             "       SNEDID set=[#ID,]X,Y,F[,B][,force]\n"
             "       SNEDID raw=[#ID,]<36 hex digits>[,force]\n"
             "       SNEDID cea=[#ID,]off|on  (remove or add the CEA extension)\n"
             "  #ID    record of a monitor, always with the # (e.g. #C0): see show\n"
             "  X,Y,F  resolution and refresh rate in Hz (e.g. 1440,900,59.94)\n"
             "  B      % of the original blanking times to keep (default 100)\n"
             "  force  write without checking the monitor limits\n"
             "Without #ID, set/raw/cea use the monitor on screen; reset restores all backups\n"
             "SNEDID.SAV (backup when KDASHARE is full) stays in the program's folder");
        return 1;
    }
    puts("");

    r = find_gpu(&bus, &dev, &fn, &devid);
    if (r != 1) {
        puts(r < 0 ? "GPU: Not present" : "GPU: Not primary");
        return 1;
    }
    bar = find_io_bar(bus, dev, fn, &g_io);
    if (bar < 0) {
        printf("GPU:      10DE:%04X - PCI: %02X:%02X:%X - I/O Base: Not detected\n",
               devid, bus, dev, fn);
        return 1;
    }
    if (c.op != OP_RESET) {
        printf("GPU:      10DE:%04X - PCI: %02X:%02X:%X - I/O Base: %04X BAR%d(%02Xh)\n",
               devid, bus, dev, fn, g_io, bar, 0x10 + 4 * bar);
    }
    if (!open_window())
        return 1;
    if (c.op != OP_RESET) {
        if (vbios_entry(&ent))
            printf("VBIOS:    entry point %04X", ent);
        else
            printf("VBIOS:    entry point not found");
        if (vbios_io(&var, &vio))
            printf(" - I/O Base at C000:%04X -> %04X (%s)\n",
                   var, vio, vio == g_io ? "match" : "mismatch");
        else
            puts(" - I/O Base not found");
    }

    h = find_heap();
    if (h == 0) {
        puts("Heap KDASHARE: not found");
        return 1;
    }
    if (!load_heap(h)) {
        puts("Heap KDASHARE: Not validated");
        return 1;
    }
    sav_load();
    if (c.op == OP_RESET)
        return reset(h, &c);
    print_heap(h);
    scan_heads();
    if (c.op == OP_SHOW)
        return show_all(cur);
    puts("");
    if (find_target(&c, &t) < 0) {
        puts("EDID record: Not found");
        return 1;
    }
    print_record(&t, cur);
    if (!c.has_id)
        warn_guess(&t);
    return c.op == OP_CEA ? change_cea(h, &c, &t, cur) : change(h, &c, &t, cur);
}
