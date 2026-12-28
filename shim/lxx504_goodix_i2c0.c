/*
 * Lava Agni 2 5G (LXX504 / MT6877) Goodix GT9916 BerlinD touch driver.
 *
 * Hardware-verified on LXX504 (Test 118d):
 *   - Bus:        Open-drain GPIO bit-bang on GPIO 64 (SCL0) / GPIO 65 (SDA0)
 *   - Slave:      gt9916@5d (goodix,brl-d, 7-bit address 0x5d)
 *   - Power:      mt6360 LDO3/VMC (1.8V, 0x3a) & LDO2/VTP (3.3V, 0xd0) on I2C5 (132/133)
 *   - IRQ/Reset:  GPIO 14 (EINT 14) / GPIO 15 (RST pulse drops INT 1->0)
 *   - Range:      panel-max-x = 0x21c0 (8640), panel-max-y = 0x4b00 (19200)
 *                 -> divide by 8 for 1080x2400 canvas coordinates
 */
#if defined(ARM64_BOARD_CONFIG_SWEET)
#include <sys/param.h>
#include <sys/systm.h>
#include <kern/thread.h>
#include <kern/sched_prim.h>
#include <kern/clock.h>
#include <machine/machine_routines.h>
#include <pexpert/pexpert.h>
#include <libkern/libkern.h>

extern vm_offset_t ml_io_map(vm_offset_t, vm_size_t);
extern void sweet_hid_touch(int finger, int down, int x, int y);
extern void delay(int usec);

#define LXX_GPIO_PAGE_PA        0x10004000UL
#define LXX_GPIO_OFF            0x1000u /* 0x10005000 relative to 0x10004000 */

#define LXX_TP_SCL_PIN          64u
#define LXX_TP_SDA_PIN          65u
#define LXX_TP_ADDR             0x5du

#define LXX_GT_MAX_FINGERS      5
#define LXX_GT_POLL_MS          8u
#define LXX_GT_BAD_LIMIT        50u

#define LXX_REG_CONFIRM         0x10000u
#define LXX_REG_VERSION         0x10014u
#define LXX_REG_IC_INFO         0x10070u
#define LXX_REG_TOUCH_DEFAULT   0x10308u

/* MTK GPIO register offsets (relative to 0x10005000) */
#define GPIO_DIR(n)             (0x000u + ((n) * 0x10u))
#define GPIO_DO(n)              (0x100u + ((n) * 0x10u))
#define GPIO_DI(n)              (0x200u + ((n) * 0x10u))
#define GPIO_MODE(n)            (0x300u + ((n) * 0x10u))

#define GPIO_INT_BIT            (1u << 14)
#define GPIO_RESET_BIT          (1u << 15)

/* MT6360 LDO sub-address on I2C5 (GPIO132 SCL / GPIO133 SDA) */
#define GT_PMIC_ADDR            0x64u
#define GT_LDO3_EN              0x05u
#define GT_LDO3_VOUT            0x09u
#define GT_LDO2_EN              0x11u
#define GT_LDO2_VOUT            0x15u

struct lxx_bb_bus {
	uint32_t scl_dir, scl_do, scl_di, scl_bit;
	uint32_t sda_dir, sda_do, sda_di, sda_bit;
	int dly;
};

struct lxx_gt_state {
	vm_offset_t gpio;
	struct lxx_bb_bus tp_bus;
	uint32_t touch_addr;
	uint32_t active;
	uint32_t events;
	int x[LXX_GT_MAX_FINGERS];
	int y[LXX_GT_MAX_FINGERS];
};

static struct lxx_gt_state lxx_gt;
static int lxx_gt_sleep_chan;

static inline uint32_t
lxx_rd32(vm_offset_t base, uint32_t off)
{
	uint32_t v = *(volatile uint32_t *)(base + off);
	__asm__ volatile("dmb oshld" ::: "memory");
	return v;
}

static inline void
lxx_wr32(vm_offset_t base, uint32_t off, uint32_t val)
{
	__asm__ volatile("dmb oshst" ::: "memory");
	*(volatile uint32_t *)(base + off) = val;
	__asm__ volatile("dsb osh" ::: "memory");
}

static void
lxx_msleep(uint32_t ms)
{
	uint64_t deadline;
	clock_interval_to_deadline(ms, NSEC_PER_MSEC, &deadline);
	(void)assert_wait_deadline(&lxx_gt_sleep_chan, THREAD_UNINT, deadline);
	thread_block(THREAD_CONTINUE_NULL);
}

static void
bb_init_bus(struct lxx_bb_bus *b, uint32_t scl_pin, uint32_t sda_pin, int dly)
{
	b->scl_dir = GPIO_DIR(scl_pin / 32u);
	b->scl_do  = GPIO_DO(scl_pin / 32u);
	b->scl_di  = GPIO_DI(scl_pin / 32u);
	b->scl_bit = 1u << (scl_pin % 32u);
	b->sda_dir = GPIO_DIR(sda_pin / 32u);
	b->sda_do  = GPIO_DO(sda_pin / 32u);
	b->sda_di  = GPIO_DI(sda_pin / 32u);
	b->sda_bit = 1u << (sda_pin % 32u);
	b->dly = dly;
}

static void
bb_set_mode(uint32_t pin, uint32_t mode)
{
	uint32_t off = GPIO_MODE(pin / 8u);
	uint32_t sh = (pin % 8u) * 4u;
	uint32_t r = lxx_rd32(lxx_gt.gpio, off);
	lxx_wr32(lxx_gt.gpio, off, (r & ~(0xfu << sh)) | ((mode & 0xfu) << sh));
}

static inline void
bb_scl_rel(const struct lxx_bb_bus *b)
{
	lxx_wr32(lxx_gt.gpio, b->scl_dir, lxx_rd32(lxx_gt.gpio, b->scl_dir) & ~b->scl_bit);
}

static inline void
bb_scl_low(const struct lxx_bb_bus *b)
{
	lxx_wr32(lxx_gt.gpio, b->scl_do, lxx_rd32(lxx_gt.gpio, b->scl_do) & ~b->scl_bit);
	lxx_wr32(lxx_gt.gpio, b->scl_dir, lxx_rd32(lxx_gt.gpio, b->scl_dir) | b->scl_bit);
}

static inline void
bb_sda_rel(const struct lxx_bb_bus *b)
{
	lxx_wr32(lxx_gt.gpio, b->sda_dir, lxx_rd32(lxx_gt.gpio, b->sda_dir) & ~b->sda_bit);
}

static inline void
bb_sda_low(const struct lxx_bb_bus *b)
{
	lxx_wr32(lxx_gt.gpio, b->sda_do, lxx_rd32(lxx_gt.gpio, b->sda_do) & ~b->sda_bit);
	lxx_wr32(lxx_gt.gpio, b->sda_dir, lxx_rd32(lxx_gt.gpio, b->sda_dir) | b->sda_bit);
}

static inline bool
bb_sda_read(const struct lxx_bb_bus *b)
{
	bb_sda_rel(b);
	delay(2);
	return (lxx_rd32(lxx_gt.gpio, b->sda_di) & b->sda_bit) != 0;
}

static void
bb_start(const struct lxx_bb_bus *b)
{
	bb_sda_rel(b);
	bb_scl_rel(b);
	delay(b->dly);
	bb_sda_low(b);
	delay(b->dly);
	bb_scl_low(b);
	delay(b->dly);
}

static void
bb_stop(const struct lxx_bb_bus *b)
{
	bb_sda_low(b);
	delay(b->dly);
	bb_scl_rel(b);
	delay(b->dly);
	bb_sda_rel(b);
	delay(b->dly);
}

static bool
bb_write_byte(const struct lxx_bb_bus *b, uint8_t byte)
{
	int i;
	bool ack;

	for (i = 7; i >= 0; i--) {
		if ((byte >> i) & 1) bb_sda_rel(b); else bb_sda_low(b);
		delay(b->dly);
		bb_scl_rel(b);
		delay(b->dly);
		bb_scl_low(b);
		delay(b->dly);
	}
	bb_sda_rel(b);
	delay(b->dly);
	bb_scl_rel(b);
	delay(b->dly);
	ack = !bb_sda_read(b);
	bb_scl_low(b);
	delay(b->dly);
	return ack;
}

static uint8_t
bb_read_byte(const struct lxx_bb_bus *b, bool ack)
{
	uint8_t byte = 0;
	int i;

	for (i = 7; i >= 0; i--) {
		bb_sda_rel(b);
		delay(b->dly);
		bb_scl_rel(b);
		delay(b->dly);
		if (bb_sda_read(b)) byte |= (uint8_t)(1u << i);
		bb_scl_low(b);
		delay(b->dly);
	}
	bb_sda_rel(b);
	delay(b->dly);
	if (ack) bb_sda_low(b);
	delay(b->dly);
	bb_scl_rel(b);
	delay(b->dly);
	bb_scl_low(b);
	delay(b->dly);
	bb_sda_rel(b);
	return byte;
}

/* ---- MT6360 LDO2/LDO3 power rails on I2C5 (GPIO132/133) ---- */

static uint8_t
lxx_crc8(const uint8_t *p, int n)
{
	uint8_t crc = 0;
	int i, b;

	for (i = 0; i < n; i++) {
		crc ^= p[i];
		for (b = 0; b < 8; b++) {
			crc = (crc & 0x80) ? (uint8_t)((crc << 1) ^ 0x07) : (uint8_t)(crc << 1);
		}
	}
	return crc;
}

static bool
pmic_read(const struct lxx_bb_bus *b, uint8_t reg, uint8_t *val)
{
	uint8_t d[2], c[3];

	bb_start(b);
	if (!bb_write_byte(b, GT_PMIC_ADDR << 1) ||
	    !bb_write_byte(b, reg & 0x3fu)) {
		bb_stop(b);
		return false;
	}
	bb_start(b);
	if (!bb_write_byte(b, (GT_PMIC_ADDR << 1) | 1u)) {
		bb_stop(b);
		return false;
	}
	d[0] = bb_read_byte(b, true);
	d[1] = bb_read_byte(b, false);
	bb_stop(b);
	c[0] = (GT_PMIC_ADDR << 1) | 1u;
	c[1] = reg & 0x3fu;
	c[2] = d[0];
	if (lxx_crc8(c, 3) != d[1]) return false;
	*val = d[0];
	return true;
}

static bool
pmic_write(const struct lxx_bb_bus *b, uint8_t reg, uint8_t val)
{
	uint8_t c[3];

	c[0] = GT_PMIC_ADDR << 1;
	c[1] = reg & 0x3fu;
	c[2] = val;
	bb_start(b);
	if (!bb_write_byte(b, GT_PMIC_ADDR << 1) ||
	    !bb_write_byte(b, reg & 0x3fu) ||
	    !bb_write_byte(b, val) ||
	    !bb_write_byte(b, lxx_crc8(c, 3)) ||
	    !bb_write_byte(b, 0)) {
		bb_stop(b);
		return false;
	}
	bb_stop(b);
	return true;
}

static bool
lxx_gt_power_on(void)
{
	struct lxx_bb_bus i2c5;
	uint8_t en3 = 0, en2 = 0, v3 = 0, v2 = 0;

	bb_init_bus(&i2c5, 132u, 133u, 5);
	bb_set_mode(132u, 0u);
	bb_set_mode(133u, 0u);
	bb_scl_rel(&i2c5);
	bb_sda_rel(&i2c5);
	delay(20);
	if (!pmic_read(&i2c5, GT_LDO3_EN, &en3) || !pmic_read(&i2c5, GT_LDO2_EN, &en2) ||
	    !pmic_read(&i2c5, GT_LDO3_VOUT, &v3) || !pmic_read(&i2c5, GT_LDO2_VOUT, &v2)) {
		printf("LXX504 GT: MT6360 read failed\n");
		return false;
	}
	if (!pmic_write(&i2c5, GT_LDO3_EN, en3 & ~0x40u) ||
	    !pmic_write(&i2c5, GT_LDO2_EN, en2 & ~0x40u)) {
		return false;
	}
	lxx_msleep(20u);
	if (v3 < 0x3au || v3 > 0x40u) (void)pmic_write(&i2c5, GT_LDO3_VOUT, 0x3au);
	if (v2 < 0xd0u || v2 > 0xd9u) (void)pmic_write(&i2c5, GT_LDO2_VOUT, 0xd0u);
	(void)pmic_read(&i2c5, GT_LDO3_VOUT, &v3);
	(void)pmic_read(&i2c5, GT_LDO2_VOUT, &v2);
	if (!pmic_read(&i2c5, GT_LDO3_EN, &en3) || !pmic_write(&i2c5, GT_LDO3_EN, en3 | 0x40u)) return false;
	lxx_msleep(30u);
	if (!pmic_read(&i2c5, GT_LDO2_EN, &en2) || !pmic_write(&i2c5, GT_LDO2_EN, en2 | 0x40u)) return false;
	(void)pmic_read(&i2c5, GT_LDO3_EN, &en3);
	(void)pmic_read(&i2c5, GT_LDO2_EN, &en2);
	printf("LXX504 GT: rails on LDO3=%02x/%02x LDO2=%02x/%02x\n", en3, v3, en2, v2);
	lxx_msleep(25u);
	return true;
}

/* ---- Goodix GT9916 register ops over GPIO 64/65 ---- */

static int
lxx_gt_write(uint32_t reg, const uint8_t *data, uint32_t len)
{
	const struct lxx_bb_bus *b = &lxx_gt.tp_bus;
	uint32_t i;

	bb_start(b);
	if (!bb_write_byte(b, (uint8_t)(LXX_TP_ADDR << 1)) ||
	    !bb_write_byte(b, (uint8_t)((reg >> 24) & 0xffu)) ||
	    !bb_write_byte(b, (uint8_t)((reg >> 16) & 0xffu)) ||
	    !bb_write_byte(b, (uint8_t)((reg >> 8) & 0xffu)) ||
	    !bb_write_byte(b, (uint8_t)(reg & 0xffu))) {
		bb_stop(b);
		return -1;
	}
	for (i = 0; i < len; i++) {
		if (!bb_write_byte(b, data[i])) {
			bb_stop(b);
			return -2;
		}
	}
	bb_stop(b);
	return 0;
}

static int
lxx_gt_read(uint32_t reg, uint8_t *out, uint32_t len)
{
	const struct lxx_bb_bus *b = &lxx_gt.tp_bus;
	uint32_t i;

	bb_start(b);
	if (!bb_write_byte(b, (uint8_t)(LXX_TP_ADDR << 1)) ||
	    !bb_write_byte(b, (uint8_t)((reg >> 24) & 0xffu)) ||
	    !bb_write_byte(b, (uint8_t)((reg >> 16) & 0xffu)) ||
	    !bb_write_byte(b, (uint8_t)((reg >> 8) & 0xffu)) ||
	    !bb_write_byte(b, (uint8_t)(reg & 0xffu))) {
		bb_stop(b);
		return -1;
	}
	bb_start(b);
	if (!bb_write_byte(b, (uint8_t)((LXX_TP_ADDR << 1) | 1u))) {
		bb_stop(b);
		return -2;
	}
	for (i = 0; i < len; i++) {
		out[i] = bb_read_byte(b, (i + 1u) < len);
	}
	bb_stop(b);
	return 0;
}

static int
lxx_gt_dev_confirm(void)
{
	static const uint8_t aa[8] = { 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa };
	uint8_t rx[8];
	int i, tries, rc = -1;

	for (tries = 0; tries < 5; tries++) {
		rc = lxx_gt_write(LXX_REG_CONFIRM, aa, 8u);
		if (rc == 0) rc = lxx_gt_read(LXX_REG_CONFIRM, rx, 8u);
		if (rc == 0) {
			bool ok = true;
			for (i = 0; i < 8; i++) {
				if (rx[i] != 0xaa) { ok = false; break; }
			}
			if (ok) return 0;
			rc = -3;
		}
		lxx_msleep(10u);
	}
	return rc;
}

static uint32_t
rd_le32(const uint8_t *p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
	       ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint32_t
rd_le16(const uint8_t *p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8);
}

static void
lxx_gt_load_ic_info(void)
{
	uint8_t buf[160];
	uint32_t len, pos, cmd_addr, touch_addr;

	lxx_gt.touch_addr = LXX_REG_TOUCH_DEFAULT;
	if (lxx_gt_read(LXX_REG_IC_INFO, buf, 4u) != 0) {
		printf("LXX504 GT: ic_info hdr read failed\n");
		return;
	}
	len = rd_le16(buf);
	if (len < 16u || len > sizeof(buf)) {
		printf("LXX504 GT: ic_info len=%u, using 0x%x\n", len, lxx_gt.touch_addr);
		return;
	}
	if (lxx_gt_read(LXX_REG_IC_INFO, buf, len) != 0) {
		return;
	}
	/* Locate misc block: after version (offset 2 + len) -> param -> feature -> misc */
	pos = 4u; /* len(2) + checksum(2) */
	if (pos + 2u <= len) {
		/* Scan for touch_data_addr pattern: valid BerlinD RAM addr 0x10000..0x1ffff */
		uint32_t off;
		for (off = 64u; off + 24u <= len; off++) {
			cmd_addr = rd_le32(&buf[off]);
			if (cmd_addr >= 0x10100u && cmd_addr <= 0x10200u) {
				/* In goodix_ic_info_misc, touch_data_addr is ~18 bytes after cmd_addr */
				uint32_t k;
				for (k = 12u; k <= 36u && (off + k + 4u) <= len; k += 2u) {
					touch_addr = rd_le32(&buf[off + k]);
					if (touch_addr >= 0x10200u && touch_addr <= 0x11000u) {
						printf("LXX504 GT: ic_info len=%u cmd=0x%x touch=0x%x (+%u)\n",
						    len, cmd_addr, touch_addr, k);
						lxx_gt.touch_addr = touch_addr;
						return;
					}
				}
			}
		}
	}
	printf("LXX504 GT: ic_info len=%u using default touch=0x%x\n", len, lxx_gt.touch_addr);
}

static bool
lxx_gt_head_ok(const uint8_t *d)
{
	uint32_t sum = 0, nz = 0;
	int i;

	for (i = 0; i < 6; i++) { sum += d[i]; nz |= d[i]; }
	if (!nz) return false;
	return (sum & 0xffffu) == (uint32_t)(d[6] | (d[7] << 8));
}

static void
lxx_gt_release_all(void)
{
	int i;

	for (i = 0; i < LXX_GT_MAX_FINGERS; i++) {
		if (lxx_gt.active & (1u << i)) {
			sweet_hid_touch(i, 0, lxx_gt.x[i], lxx_gt.y[i]);
			if (lxx_gt.events < 20u) {
				printf("LXX504 GT: UP id=%d (%d,%d)\n", i, lxx_gt.x[i], lxx_gt.y[i]);
				lxx_gt.events++;
			}
		}
	}
	lxx_gt.active = 0;
}

static int
lxx_gt_poll_once(void)
{
	uint8_t d[64];
	uint8_t zero = 0;
	uint32_t n, mask = 0, sum = 0;
	int i;

	if (lxx_gt_read(lxx_gt.touch_addr, d, 8u) != 0) return -1;
	if (!(d[0] & 0x80u) || !lxx_gt_head_ok(d)) return 0;
	n = d[2] & 0x0fu;
	if (n == 0u) {
		lxx_gt_release_all();
		(void)lxx_gt_write(lxx_gt.touch_addr, &zero, 1u);
		return 0;
	}
	if (n > LXX_GT_MAX_FINGERS) {
		(void)lxx_gt_write(lxx_gt.touch_addr, &zero, 1u);
		return 0;
	}
	if (lxx_gt_read(lxx_gt.touch_addr + 8u, d + 8, n * 8u + 2u) != 0) return -1;
	for (i = 0; i < (int)(n * 8u); i++) sum += d[8 + i];
	if ((sum & 0xffffu) != (uint32_t)(d[8 + n * 8u] | (d[9 + n * 8u] << 8))) {
		(void)lxx_gt_write(lxx_gt.touch_addr, &zero, 1u);
		return 0;
	}
	for (i = 0; i < (int)n; i++) {
		const uint8_t *p = &d[8 + i * 8];
		int id = (p[0] >> 4) & 0x0f;
		int rx = (int)((uint32_t)p[2] | ((uint32_t)p[3] << 8));
		int ry = (int)((uint32_t)p[4] | ((uint32_t)p[5] << 8));
		int x = rx / 8;
		int y = ry / 8;

		if (id >= LXX_GT_MAX_FINGERS) continue;
		if (x < 0) x = 0;
		if (x > 1079) x = 1079;
		if (y < 0) y = 0;
		if (y > 2399) y = 2399;
		lxx_gt.x[id] = x;
		lxx_gt.y[id] = y;
		if (!(lxx_gt.active & (1u << id)) && lxx_gt.events < 20u) {
			printf("LXX504 GT: DN id=%d raw=(%d,%d) xy=(%d,%d)\n", id, rx, ry, x, y);
			lxx_gt.events++;
		}
		mask |= (1u << id);
		sweet_hid_touch(id, 1, x, y);
	}
	for (i = 0; i < LXX_GT_MAX_FINGERS; i++) {
		if ((lxx_gt.active & (1u << i)) && !(mask & (1u << i))) {
			sweet_hid_touch(i, 0, lxx_gt.x[i], lxx_gt.y[i]);
		}
	}
	lxx_gt.active = mask;
	(void)lxx_gt_write(lxx_gt.touch_addr, &zero, 1u);
	return 1;
}

static void
lxx_gt_thread(void *arg, wait_result_t wr)
{
	uint8_t d0[8];
	uint32_t bad = 0;
	int rc;
	(void)arg;
	(void)wr;

	/* 1. Power up MT6360 LDO3 (1.8V) & LDO2 (3.3V) */
	(void)lxx_gt_power_on();
	lxx_msleep(30u);

	/* 2. Pulse RST (GPIO15) 0->1 while leaving INT (GPIO14) as pure input */
	bb_set_mode(15u, 0u);
	lxx_wr32(lxx_gt.gpio, GPIO_DIR(0), lxx_rd32(lxx_gt.gpio, GPIO_DIR(0)) | GPIO_RESET_BIT);
	lxx_wr32(lxx_gt.gpio, GPIO_DO(0), lxx_rd32(lxx_gt.gpio, GPIO_DO(0)) & ~GPIO_RESET_BIT);
	lxx_msleep(15u);
	lxx_wr32(lxx_gt.gpio, GPIO_DO(0), lxx_rd32(lxx_gt.gpio, GPIO_DO(0)) | GPIO_RESET_BIT);
	lxx_msleep(100u);

	/* 3. Direct attach on verified GPIO 64/65 @ 0x5d */
	bb_init_bus(&lxx_gt.tp_bus, LXX_TP_SCL_PIN, LXX_TP_SDA_PIN, 5);
	bb_set_mode(LXX_TP_SCL_PIN, 0u);
	bb_set_mode(LXX_TP_SDA_PIN, 0u);
	bb_scl_rel(&lxx_gt.tp_bus);
	bb_sda_rel(&lxx_gt.tp_bus);
	delay(30);

	rc = lxx_gt_dev_confirm();
	if (rc != 0) {
		printf("LXX504 GT: confirm failed rc=%d on 64/65@0x5d\n", rc);
		return;
	}
	lxx_gt_load_ic_info();
	memset(d0, 0, sizeof(d0));
	(void)lxx_gt_read(lxx_gt.touch_addr, d0, 8u);
	printf("LXX504 GT: ready 64/65@0x5d taddr=0x%x d0=[%02x %02x %02x %02x %02x %02x]\n",
	    lxx_gt.touch_addr, d0[0], d0[1], d0[2], d0[3], d0[4], d0[5]);

	for (;;) {
		int prc = lxx_gt_poll_once();
		if (prc < 0) {
			bad++;
			if (bad >= LXX_GT_BAD_LIMIT) {
				lxx_gt_release_all();
				bad = 0;
			}
		} else {
			bad = 0;
		}
		lxx_msleep(LXX_GT_POLL_MS);
	}
}

void lxx504_goodix_i2c0_init(void);
void
lxx504_goodix_i2c0_init(void)
{
	int enabled = 1;
	thread_t th;
	vm_offset_t gpio_page;

	if (PE_parse_boot_argn("sweetgt", &enabled, sizeof(enabled)) && !enabled) {
		printf("LXX504 GT: disabled (sweetgt=0)\n");
		return;
	}
	gpio_page = ml_io_map(LXX_GPIO_PAGE_PA, 0x4000UL);
	if (!gpio_page) {
		printf("LXX504 GT: ml_io_map(gpio) failed\n");
		return;
	}
	lxx_gt.gpio = gpio_page + LXX_GPIO_OFF;

	if (kernel_thread_start(lxx_gt_thread, NULL, &th) != KERN_SUCCESS) {
		printf("LXX504 GT: kernel_thread_start failed\n");
		return;
	}
	printf("LXX504 GT: poll thread started\n");
	thread_deallocate(th);
}
#endif /* ARM64_BOARD_CONFIG_SWEET */
