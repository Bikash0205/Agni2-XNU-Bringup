/*
 * Lava Agni 2 5G (LXX504, MT6877) — Freestanding SWEETXNU Loader
 *
 * Reads the embedded SWEETXNU payload appended at the first 4K boundary
 * after _end, copies XNU Mach-O segments into physical RAM (0x40000000+),
 * places the LXX504 ADT and boot_args (Revision/Version 2) behind kernel_end,
 * and jumps directly to XNU with MMU/caches off and x0 = boot_args_pa.
 *
 * Zero Qualcomm addresses; pure MT6877 + SWEETXNU ABI.
 */
typedef unsigned char uint8_t;
typedef unsigned short uint16_t;
typedef unsigned int uint32_t;
typedef unsigned long uint64_t;
typedef unsigned long uintptr_t;

#define BOOT_LINE_LENGTH	608
#define PAGE_16K		0x4000UL
#define FDT_MAGIC		0xd00dfeedU
#define FDT_MAX			0x200000U

/* MT6877 / LXX504 verified from live_fdt.dts, expdb.bin, and Test 8 photo */
#define FB_L0_BASE		0x7ba10000UL
#define FB_L0_STRIDE		4352U
#define FB_DEFAULT_BASE		0x7c406000UL
#define FB_DEFAULT_W		1080U
#define FB_DEFAULT_H		2400U
#define FB_DEFAULT_STRIDE	4320U
#define DISP_MUTEX0_EN		0x14001020UL
#define DSI0_START		0x14013000UL

struct payload_seg {
	uint64_t vmaddr, vmsize, file_off, file_size;
};

struct payload {
	char magic[8];
	uint32_t version, nsegs;
	uint64_t virt_base, entry_va, adt_off, adt_size, kernel_end;
	uint64_t phys_base, mem_size;
	char cmdline[BOOT_LINE_LENGTH];
	struct payload_seg segs[];
};

struct boot_video {
	uint64_t v_baseAddr, v_display, v_rowBytes, v_width, v_height, v_depth;
};

struct boot_args {
	uint16_t Revision, Version;
	uint64_t virtBase, physBase, memSize, topOfKernelData;
	struct boot_video Video;
	uint32_t machineType;
	uint64_t deviceTreeP;
	uint32_t deviceTreeLength;
	char CommandLine[BOOT_LINE_LENGTH];
	uint64_t bootFlags, memSizeActual;
};

_Static_assert(__builtin_offsetof(struct payload, segs) == 0x2a8, "payload header layout");
_Static_assert(__builtin_offsetof(struct boot_args, Video) == 40, "boot_args Video offset");
_Static_assert(__builtin_offsetof(struct boot_args, CommandLine) == 108, "boot_args CommandLine offset");
_Static_assert(sizeof(struct boot_args) == 736, "boot_args size");

extern char _end[];

static uint32_t be32(const uint8_t *p)
{
	return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
	       ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static void copy64(uintptr_t dst, uintptr_t src, uint64_t n)
{
	volatile uint64_t *d = (volatile uint64_t *)dst;
	volatile const uint64_t *s = (volatile const uint64_t *)src;
	for (uint64_t i = 0; i < (n + 7) / 8; i++)
		d[i] = s[i];
}

static void zero64(uintptr_t dst, uint64_t n)
{
	volatile uint64_t *d = (volatile uint64_t *)dst;
	for (uint64_t i = 0; i < n / 8; i++)
		d[i] = 0;
}

static int magic_ok(const char *m)
{
	static const char want[8] = {'S','W','E','E','T','X','N','U'};
	for (int i = 0; i < 8; i++)
		if (m[i] != want[i])
			return 0;
	return 1;
}

static int str_eq(const char *a, const char *b)
{
	while (*a && *b)
		if (*a++ != *b++)
			return 0;
	return *a == 0 && *b == 0;
}

static int str_contains(const char *a, const char *b)
{
	for (; *a; a++) {
		const char *x = a, *y = b;
		while (*x && *y && *x == *y) {
			x++;
			y++;
		}
		if (!*y)
			return 1;
	}
	return 0;
}

static void dsi_cmd_trigger(void)
{
	/* Flush one frame on rm692e5 command-mode AMOLED panel (MT6877 LK path) */
	volatile uint32_t *mutex_en = (volatile uint32_t *)DISP_MUTEX0_EN;
	volatile uint32_t *dsi_start = (volatile uint32_t *)DSI0_START;
	__asm__ volatile("dsb sy" ::: "memory");
	*mutex_en = 1U;
	uint32_t s = *dsi_start & ~1U;
	*dsi_start = s;
	__asm__ volatile("dsb sy" ::: "memory");
	*dsi_start = s | 1U;
	__asm__ volatile("dsb sy" ::: "memory");
	/* Let DSI0 DMA finish scanning out before CPU overwrites the next stage */
	for (volatile uint32_t i = 0; i < 0x100000U; i++)
		;
}

static void paint_color_strided(uint64_t base, uint64_t w, uint64_t h, uint32_t stride, uint32_t argb)
{
	volatile uint8_t *row = (volatile uint8_t *)base;
	for (uint64_t y = 0; y < h; y++) {
		volatile uint32_t *px = (volatile uint32_t *)(row + y * stride);
		for (uint64_t x = 0; x < w; x++)
			px[x] = argb;
	}
	dsi_cmd_trigger();
}

static void paint_color(uint64_t base, uint64_t w, uint64_t h, uint32_t argb)
{
	/* Clear background layer 0 (0x7ba10000) to black so no stale pixels bleed through */
	paint_color_strided(FB_L0_BASE, w, h, FB_L0_STRIDE, 0xff000000U);
	paint_color_strided(base, w, h, FB_DEFAULT_STRIDE, argb);
}

/* find_fb_in_fdt retained only when dynamic discovery is needed */
__attribute__((unused)) static uint64_t find_fb_in_fdt(uintptr_t dtb)
{
	if (!dtb || be32((const uint8_t *)dtb) != FDT_MAGIC)
		return 0;
	const uint8_t *base = (const uint8_t *)dtb;
	uint32_t totalsize = be32(base + 4);
	uint32_t off_struct = be32(base + 8);
	uint32_t off_strings = be32(base + 12);
	uint32_t size_strings = be32(base + 32);
	if (totalsize < 40 || totalsize > FDT_MAX || off_struct >= totalsize || off_strings >= totalsize)
		return 0;
	if (size_strings > totalsize - off_strings)
		size_strings = totalsize - off_strings;

	const uint8_t *p = base + off_struct;
	const uint8_t *end = base + totalsize;
	const char *strings = (const char *)(base + off_strings);
	char node[64];
	node[0] = 0;

	for (uint32_t g = 0; g < 250000U && p + 4 <= end; g++) {
		uint32_t tok = be32(p);
		p += 4;
		if (tok == 1U) {
			const char *name = (const char *)p;
			uint32_t len = 0;
			while (p + len < end && name[len])
				len++;
			if (p + len >= end)
				break;
			uint32_t cp = len < 63 ? len : 63;
			for (uint32_t i = 0; i < cp; i++)
				node[i] = name[i];
			node[cp] = 0;
			p += (len + 4U) & ~3U;
		} else if (tok == 2U) {
			node[0] = 0;
		} else if (tok == 3U) {
			if (p + 8 > end)
				break;
			uint32_t len = be32(p);
			uint32_t nameoff = be32(p + 4);
			p += 8;
			if (nameoff < size_strings && str_eq(strings + nameoff, "reg") && len >= 16 && p + 16 <= end) {
				if (str_contains(node, "framebuffer") || str_contains(node, "simple-fb")) {
					return ((uint64_t)be32(p) << 32) | be32(p + 4);
				}
			}
			p += (len + 3U) & ~3U;
		} else if (tok != 4U) {
			break;
		}
	}
	return 0;
}

typedef void (*xnu_entry_t)(uint64_t boot_args_pa);

void xnu_loader_main(uintptr_t dtb)
{
	(void)dtb;
	uint64_t fb_base = FB_DEFAULT_BASE;

	/* Stage 1 (asm already painted neon green #00E676); paint AMBER (#FFB300) = C entered */
	paint_color(fb_base, FB_DEFAULT_W, FB_DEFAULT_H, 0xffffb300U);

	uintptr_t emb = ((uintptr_t)_end + 0xfffUL) & ~0xfffUL;
	if (!magic_ok((const char *)emb)) {
		/* Red = SWEETXNU payload missing */
		paint_color(fb_base, FB_DEFAULT_W, FB_DEFAULT_H, 0xffb71c1cU);
		return;
	}

	const struct payload *p = (const struct payload *)emb;
	if (p->version != 1 || (p->adt_off & 7)) {
		/* Orange = bad payload header */
		paint_color(fb_base, FB_DEFAULT_W, FB_DEFAULT_H, 0xffe65100U);
		return;
	}

	uint64_t pa_of_va_base = p->phys_base - p->virt_base;

	/* Copy all XNU Mach-O segments into physical RAM */
	for (uint32_t i = 0; i < p->nsegs; i++) {
		const struct payload_seg *s = &p->segs[i];
		uintptr_t dst = s->vmaddr + pa_of_va_base;
		copy64(dst, emb + s->file_off, s->file_size);
		if (s->vmsize > s->file_size) {
			uint64_t off = (s->file_size + 7) & ~7UL;
			if (s->vmsize > off)
				zero64(dst + off, s->vmsize - off);
		}
	}

	/* Place ADT and boot_args behind kernel_end */
	uintptr_t adt_pa = p->kernel_end + pa_of_va_base;
	copy64(adt_pa, emb + p->adt_off, p->adt_size);

	uintptr_t ba_pa = (adt_pa + p->adt_size + PAGE_16K - 1) & ~(PAGE_16K - 1);
	uintptr_t top = ba_pa + PAGE_16K;
	zero64(ba_pa, PAGE_16K);

	volatile struct boot_args *ba = (volatile struct boot_args *)ba_pa;
	ba->Revision = 2;
	ba->Version = 2;
	ba->virtBase = p->virt_base;
	ba->physBase = p->phys_base;
	ba->memSize = p->mem_size;
	ba->topOfKernelData = top;
	ba->Video.v_baseAddr = fb_base;
	ba->Video.v_display = 1;
	ba->Video.v_rowBytes = FB_DEFAULT_STRIDE;
	ba->Video.v_width = FB_DEFAULT_W;
	ba->Video.v_height = FB_DEFAULT_H;
	ba->Video.v_depth = 32;
	ba->deviceTreeP = adt_pa - pa_of_va_base;
	ba->deviceTreeLength = (uint32_t)p->adt_size;
	for (int i = 0; i < BOOT_LINE_LENGTH; i++)
		ba->CommandLine[i] = p->cmdline[i];
	ba->memSizeActual = p->mem_size;

	/* Stage 2: bright ROYAL BLUE (#1565C0) = segments + ADT + boot_args ready, jumping into XNU */
	paint_color(fb_base, FB_DEFAULT_W, FB_DEFAULT_H, 0xff1565c0U);

	uintptr_t entry_pa = p->entry_va + pa_of_va_base;
	__asm__ volatile("dsb sy; ic iallu; dsb sy; isb" ::: "memory");
	((xnu_entry_t)entry_pa)(ba_pa);
}
