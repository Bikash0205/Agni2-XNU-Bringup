/*
 * Lava Agni 2 5G (LXX504, MT6877) — Read-only Early FDT & Framebuffer Probe Shim
 *
 * Adapted from ruby-ios-bringup/src/bringup/shim.c.
 * Key difference: Does NOT hardcode ruby's FB_BASE (0x7ba10000).
 * Instead, parses the live LK FDT passed in x0 (expected 0x47c80000),
 * logs exact hex values over UART0 (0x11002000), and only paints the
 * framebuffer if a valid framebuffer/simple-fb node is found in the FDT.
 */

typedef unsigned char u8;
typedef unsigned int u32;
typedef unsigned long u64;

#define FDT_MAGIC       0xd00dfeedU
#define FDT_MAX         0x200000U
#define UART0_BASE      0x11002000UL
#define UART_THR        0x00UL
#define UART_LSR        0x14UL
#define UART_LSR_THRE   (1U << 5)
#define WDT_REBOOT_KEY  0x10007008UL

volatile u32 fault_stage = 0xFFFFFFFFU;

static u32 be32(const u8 *p)
{
    return ((u32)p[0] << 24) | ((u32)p[1] << 16) | ((u32)p[2] << 8) | (u32)p[3];
}

static void uart_putc(char c)
{
    volatile u32 *lsr = (volatile u32 *)(UART0_BASE + UART_LSR);
    volatile u32 *thr = (volatile u32 *)(UART0_BASE + UART_THR);
    u32 guard = 0;
    while (((*lsr & UART_LSR_THRE) == 0U) && guard++ < 100000U)
        ;
    *thr = (u32)(u8)c;
}

static void uart_puts(const char *s)
{
    while (*s) {
        if (*s == '\n')
            uart_putc('\r');
        uart_putc(*s++);
    }
}

static void uart_hex64(u64 v)
{
    static const char hex[] = "0123456789abcdef";
    uart_puts("0x");
    for (int i = 60; i >= 0; i -= 4)
        uart_putc(hex[(v >> i) & 0xfU]);
}

static void fb_fill(u64 base, u64 bytes, u32 color)
{
    if (!base || bytes < 4 || bytes > 0x04000000UL)
        return;
    volatile u32 *p = (volatile u32 *)base;
    u32 n = (u32)(bytes / 4);
    for (u32 i = 0; i < n; i++)
        p[i] = color;
    __asm__ volatile("dsb sy" ::: "memory");
}

static int str_eq(const char *a, const char *b)
{
    while (*a && *b) {
        if (*a++ != *b++)
            return 0;
    }
    return *a == 0 && *b == 0;
}

static int str_starts(const char *a, const char *b)
{
    while (*b) {
        if (*a++ != *b++)
            return 0;
    }
    return 1;
}

static int str_contains(const char *a, const char *b)
{
    for (; *a; a++) {
        const char *x = a;
        const char *y = b;
        while (*x && *y && *x == *y) {
            x++;
            y++;
        }
        if (!*y)
            return 1;
    }
    return 0;
}

static u32 align4(u32 n)
{
    return (n + 3U) & ~3U;
}

static int in_bounds(const u8 *p, u32 n, const u8 *end)
{
    return p <= end && (u64)(end - p) >= (u64)n;
}

static int cstr_ok(const char *s, const char *end)
{
    while (s < end) {
        if (!*s)
            return 1;
        s++;
    }
    return 0;
}

static void spin(void)
{
    volatile u32 *wdt = (volatile u32 *)WDT_REBOOT_KEY;
    for (;;) {
        *wdt = 1;
        for (volatile u32 i = 0; i < 0x200000U; i++)
            ;
    }
}

typedef struct {
    int have_mem;
    u64 mem_base;
    u64 mem_size;
    int have_fb;
    u64 fb_base;
    u64 fb_size;
} fdt_info_t;

static void parse_fdt(u64 dtb, fdt_info_t *out)
{
    const u8 *base = (const u8 *)dtb;
    u32 totalsize = be32(base + 4);
    u32 off_struct = be32(base + 8);
    u32 off_strings = be32(base + 12);
    u32 size_strings = be32(base + 32);

    if (totalsize < 40U || totalsize > FDT_MAX)
        return;
    if (off_struct >= totalsize || off_strings >= totalsize)
        return;

    const u8 *end = base + totalsize;
    const u8 *p = base + off_struct;
    const char *strings = (const char *)(base + off_strings);
    const char *strings_end = (const char *)end;
    if (size_strings > totalsize - off_strings)
        size_strings = totalsize - off_strings;
    if (size_strings == 0U)
        return;

    char node[64];
    node[0] = 0;
    u32 guard = 0;

    fault_stage = 24;
    while (guard++ < 250000U) {
        if (!in_bounds(p, 4U, end))
            break;
        u32 tok = be32(p);
        p += 4;

        if (tok == 1U) {
            const char *name = (const char *)p;
            u32 max = (u32)(end - p);
            u32 len = 0;
            while (len < max && name[len])
                len++;
            if (len >= max)
                break;

            u32 copy = len < 63U ? len : 63U;
            for (u32 i = 0; i < copy; i++)
                node[i] = name[i];
            node[copy] = 0;

            u32 adv = align4(len + 1U);
            if (!in_bounds(p, adv, end))
                break;
            p += adv;
        } else if (tok == 2U) {
            node[0] = 0;
        } else if (tok == 3U) {
            if (!in_bounds(p, 8U, end))
                break;
            u32 len = be32(p);
            u32 nameoff = be32(p + 4);
            p += 8;

            if (nameoff >= size_strings)
                break;
            const char *pname = strings + nameoff;
            if (!cstr_ok(pname, strings_end))
                break;

            if (str_eq(pname, "reg") && len >= 16U && in_bounds(p, 16U, end)) {
                u64 rbase = ((u64)be32(p) << 32) | be32(p + 4);
                u64 rsize = ((u64)be32(p + 8) << 32) | be32(p + 12);
                if (!out->have_fb && (str_contains(node, "framebuffer") || str_contains(node, "simple-fb"))) {
                    out->fb_base = rbase;
                    out->fb_size = rsize;
                    out->have_fb = 1;
                } else if (!out->have_mem && (str_eq(node, "memory") || str_starts(node, "memory@"))) {
                    out->mem_base = rbase;
                    out->mem_size = rsize;
                    out->have_mem = 1;
                }
            }

            u32 adv = align4(len);
            if (!in_bounds(p, adv, end))
                break;
            p += adv;
        } else if (tok == 4U) {
            continue;
        } else {
            break;
        }
    }
}

void shim_main(u64 dtb)
{
    fdt_info_t info = {0};

    fault_stage = 1;
    uart_puts("\n[LXX504-PROBE] dtb=");
    uart_hex64(dtb);
    uart_puts("\n");

    if (!dtb || be32((const u8 *)dtb) != FDT_MAGIC) {
        uart_puts("[LXX504-PROBE] bad FDT magic\n");
        spin();
    }

    fault_stage = 22;
    parse_fdt(dtb, &info);

    uart_puts("[LXX504-PROBE] mem_ok=");
    uart_putc(info.have_mem ? '1' : '0');
    uart_puts(" base=");
    uart_hex64(info.mem_base);
    uart_puts(" size=");
    uart_hex64(info.mem_size);
    uart_puts("\n");

    uart_puts("[LXX504-PROBE] fb_ok=");
    uart_putc(info.have_fb ? '1' : '0');
    uart_puts(" base=");
    uart_hex64(info.fb_base);
    uart_puts(" size=");
    uart_hex64(info.fb_size);
    uart_puts("\n");

    if (info.have_fb) {
        fault_stage = 4;
        /* Brief solid green confirmation once real fb_base is discovered */
        fb_fill(info.fb_base, info.fb_size, 0xff00c853U);
        uart_puts("[LXX504-PROBE] fb filled green\n");
    } else {
        uart_puts("[LXX504-PROBE] no fb node found; UART only\n");
    }

    spin();
}
