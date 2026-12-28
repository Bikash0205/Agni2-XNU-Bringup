/*
 * Lava Agni 2 5G (LXX504 / MT6877) Goodix GT9916 BerlinD I2C0 touch driver.
 *
 * Verified from lxx504_dtb_0.dts / lxx504_dtbo_0.dts:
 *   - Controller: i2c0@11e00000 (mediatek,mt6877-i2c, 400 kHz)
 *   - Slave:      gt9916@5d (goodix,brl-d, 7-bit address 0x5d)
 *   - Power:      mt6360 LDO3/VMC (1.8V, 0x3a) & LDO2/VTP (3.3V, 0xd0) on I2C5
 *   - IRQ/Reset:  GPIO 14 (EINT 14) / GPIO 15, IOVDD switch: GPIO 110
 *   - Range:      panel-max-x = 0x21c0 (8640), panel-max-y = 0x4b00 (19200)
 *                 -> divide by 8 for 1080x2400 canvas coordinates
 *
 * Uses proven open-drain GPIO bit-bang I2C (same engine that brought up MT6360
 * on I2C5 GPIO132/133 on the first try) to auto-detect the MT6877 I2C0 pad pair
 * and bypass MT6877 hardware I2C controller timing/reset quirks.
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

#define LXX_GT_MAX_FINGERS      2
#define LXX_GT_POLL_MS          8u
#define LXX_GT_BAD_LIMIT        50u

#define LXX_REG_CONFIRM         0x10000u
#define LXX_REG_VERSION         0x10014u
#define LXX_REG_TOUCH           0x10308u

/* MTK GPIO register offsets (relative to 0x10005000) */
#define GPIO_DIR(n)             (0x000u + ((n) * 0x10u))
#define GPIO_DO(n)              (0x100u + ((n) * 0x10u))
#define GPIO_DI(n)              (0x200u + ((n) * 0x10u))
#define GPIO_MODE(n)            (0x300u + ((n) * 0x10u))

/* Reset GPIO15 (bank 0), INT GPIO14 (bank 0), IOVDD switch GPIO110 (bank 3) */
#define GPIO_INT_BIT            (1u << 14)
#define GPIO_RESET_BIT          (1u << 15)
#define GPIO_IOVDD_BIT          (1u << 14)

/* MT6360 LDO sub-address on I2C5 (GPIO132 SCL / GPIO133 SDA) */
#define GT_PMIC_ADDR            0x64u
#define GT_LDO3_EN              0x05u
#define GT_LDO3_VOUT            0x09u
#define GT_LDO5_EN              0x0bu
#define GT_LDO5_VOUT            0x0fu
#define GT_LDO2_EN              0x11u
#define GT_LDO2_VOUT            0x15u
#define GT_LDO1_EN              0x17u
#define GT_LDO1_VOUT            0x1bu

struct lxx_bb_bus {
	uint32_t scl_dir, scl_do, scl_di, scl_bit;
	uint32_t sda_dir, sda_do, sda_di, sda_bit;
	uint32_t scl_pin, sda_pin;
	int dly;
};

struct lxx_gt_state {
	vm_offset_t gpio;
	struct lxx_bb_bus tp_bus;
	uint8_t addr;
	uint32_t active;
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

/* ---- Generic open-drain GPIO bit-bang I2C ---- */

static void
bb_init_bus(struct lxx_bb_bus *b, uint32_t scl_pin, uint32_t sda_pin, int dly)
{
	b->scl_pin = scl_pin;
	b->sda_pin = sda_pin;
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

static uint32_t
bb_get_mode(uint32_t pin)
{
	uint32_t r = lxx_rd32(lxx_gt.gpio, GPIO_MODE(pin / 8u));
	return (r >> ((pin % 8u) * 4u)) & 0xfu;
}

static uint32_t
bb_set_mode(uint32_t pin, uint32_t mode)
{
	uint32_t off = GPIO_MODE(pin / 8u);
	uint32_t sh = (pin % 8u) * 4u;
	uint32_t r = lxx_rd32(lxx_gt.gpio, off);
	uint32_t old = (r >> sh) & 0xfu;
	lxx_wr32(lxx_gt.gpio, off, (r & ~(0xfu << sh)) | ((mode & 0xfu) << sh));
	return old;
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

static inline bool
bb_scl_is_high(const struct lxx_bb_bus *b)
{
	return (lxx_rd32(lxx_gt.gpio, b->scl_di) & b->scl_bit) != 0;
}

static inline bool
bb_sda_is_high(const struct lxx_bb_bus *b)
{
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

static bool
bb_ping(const struct lxx_bb_bus *b, uint8_t addr)
{
	bool ack;
	bb_start(b);
	ack = bb_write_byte(b, (uint8_t)(addr << 1));
	bb_stop(b);
	return ack;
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
	if (lxx_crc8(c, 3) != d[1]) {
		return false;
	}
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

	if (!lxx_gt.gpio) {
		return false;
	}
	bb_init_bus(&i2c5, 132u, 133u, 5);
	(void)bb_set_mode(132u, 0u);
	(void)bb_set_mode(133u, 0u);
	bb_scl_rel(&i2c5);
	bb_sda_rel(&i2c5);
	delay(20);
	if (!bb_scl_is_high(&i2c5) || !bb_sda_is_high(&i2c5)) {
		printf("LXX504 GT: I2C5 idle low; skip rail init\n");
		return false;
	}
	if (!pmic_read(&i2c5, GT_LDO3_EN, &en3) || !pmic_read(&i2c5, GT_LDO2_EN, &en2) ||
	    !pmic_read(&i2c5, GT_LDO3_VOUT, &v3) || !pmic_read(&i2c5, GT_LDO2_VOUT, &v2)) {
		printf("LXX504 GT: MT6360 read failed\n");
		return false;
	}
	{
		uint8_t en1 = 0, v1 = 0, en5 = 0, v5 = 0;
		(void)pmic_read(&i2c5, GT_LDO1_EN, &en1);
		(void)pmic_read(&i2c5, GT_LDO1_VOUT, &v1);
		(void)pmic_read(&i2c5, GT_LDO5_EN, &en5);
		(void)pmic_read(&i2c5, GT_LDO5_VOUT, &v5);
		printf("LXX504 GT: LDO1=%02x/%02x LDO2=%02x/%02x LDO3=%02x/%02x LDO5=%02x/%02x\n",
		    en1, v1, en2, v2, en3, v3, en5, v5);
	}
	if (!pmic_write(&i2c5, GT_LDO3_EN, en3 & ~0x40u) ||
	    !pmic_write(&i2c5, GT_LDO2_EN, en2 & ~0x40u)) {
		return false;
	}
	lxx_msleep(20u);
	if (v3 < 0x3au || v3 > 0x40u) {
		if (!pmic_write(&i2c5, GT_LDO3_VOUT, 0x3au)) return false;
	}
	if (v2 < 0xd0u || v2 > 0xd9u) {
		if (!pmic_write(&i2c5, GT_LDO2_VOUT, 0xd0u)) return false;
	}
	if (!pmic_read(&i2c5, GT_LDO3_VOUT, &v3) || !pmic_read(&i2c5, GT_LDO2_VOUT, &v2)) {
		return false;
	}
	if (!pmic_read(&i2c5, GT_LDO3_EN, &en3) || !pmic_write(&i2c5, GT_LDO3_EN, en3 | 0x40u)) return false;
	lxx_msleep(30u);
	if (!pmic_read(&i2c5, GT_LDO2_EN, &en2) || !pmic_write(&i2c5, GT_LDO2_EN, en2 | 0x40u)) return false;
	(void)pmic_read(&i2c5, GT_LDO3_EN, &en3);
	(void)pmic_read(&i2c5, GT_LDO2_EN, &en2);
	printf("LXX504 GT: rails on LDO3=%02x/%02x LDO2=%02x/%02x (g110=%u)\n",
	    en3, v3, en2, v2,
	    (lxx_rd32(lxx_gt.gpio, GPIO_DI(3)) & GPIO_IOVDD_BIT) ? 1u : 0u);
	lxx_msleep(25u);
	return true;
}

/* ---- Goodix GT9916 register ops over bit-bang I2C ---- */

static int
lxx_gt_write(uint32_t reg, const uint8_t *data, uint32_t len)
{
	const struct lxx_bb_bus *b = &lxx_gt.tp_bus;
	uint32_t i;

	bb_start(b);
	if (!bb_write_byte(b, (uint8_t)(lxx_gt.addr << 1)) ||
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
	if (!bb_write_byte(b, (uint8_t)(lxx_gt.addr << 1)) ||
	    !bb_write_byte(b, (uint8_t)((reg >> 24) & 0xffu)) ||
	    !bb_write_byte(b, (uint8_t)((reg >> 16) & 0xffu)) ||
	    !bb_write_byte(b, (uint8_t)((reg >> 8) & 0xffu)) ||
	    !bb_write_byte(b, (uint8_t)(reg & 0xffu))) {
		bb_stop(b);
		return -1;
	}
	bb_start(b);
	if (!bb_write_byte(b, (uint8_t)((lxx_gt.addr << 1) | 1u))) {
		bb_stop(b);
		return -2;
	}
	for (i = 0; i < len; i++) {
		out[i] = bb_read_byte(b, (i + 1u) < len);
	}
	bb_stop(b);
	return 0;
}

static void __attribute__((unused))
lxx_gt_reset_strap(int strap_mode, int g110)
{
	if (!lxx_gt.gpio) return;
	if (g110 >= 0) {
		(void)bb_set_mode(110u, 0u);
		lxx_wr32(lxx_gt.gpio, GPIO_DIR(3), lxx_rd32(lxx_gt.gpio, GPIO_DIR(3)) | GPIO_IOVDD_BIT);
		if (g110)
			lxx_wr32(lxx_gt.gpio, GPIO_DO(3), lxx_rd32(lxx_gt.gpio, GPIO_DO(3)) | GPIO_IOVDD_BIT);
		else
			lxx_wr32(lxx_gt.gpio, GPIO_DO(3), lxx_rd32(lxx_gt.gpio, GPIO_DO(3)) & ~GPIO_IOVDD_BIT);
		lxx_msleep(5u);
	}
	(void)bb_set_mode(14u, 0u);
	(void)bb_set_mode(15u, 0u);
	if (strap_mode == 0) {
		/* INT=LOW during RST rising edge -> 0x5d */
		lxx_wr32(lxx_gt.gpio, GPIO_DIR(0), lxx_rd32(lxx_gt.gpio, GPIO_DIR(0)) | GPIO_INT_BIT | GPIO_RESET_BIT);
		lxx_wr32(lxx_gt.gpio, GPIO_DO(0), lxx_rd32(lxx_gt.gpio, GPIO_DO(0)) & ~(GPIO_INT_BIT | GPIO_RESET_BIT));
	} else {
		/* INT=HIGH during RST rising edge -> 0x14 */
		lxx_wr32(lxx_gt.gpio, GPIO_DIR(0), lxx_rd32(lxx_gt.gpio, GPIO_DIR(0)) | GPIO_INT_BIT | GPIO_RESET_BIT);
		lxx_wr32(lxx_gt.gpio, GPIO_DO(0), (lxx_rd32(lxx_gt.gpio, GPIO_DO(0)) & ~GPIO_RESET_BIT) | GPIO_INT_BIT);
	}
	lxx_msleep(15u);
	lxx_wr32(lxx_gt.gpio, GPIO_DO(0), lxx_rd32(lxx_gt.gpio, GPIO_DO(0)) | GPIO_RESET_BIT);
	lxx_msleep(65u);
	/* Release INT (GPIO14) back to input */
	lxx_wr32(lxx_gt.gpio, GPIO_DIR(0), lxx_rd32(lxx_gt.gpio, GPIO_DIR(0)) & ~GPIO_INT_BIT);
	lxx_msleep(60u);
}

static int
lxx_gt_dev_confirm(void)
{
	static const uint8_t aa[8] = { 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa };
	uint8_t rx[8];
	int i, tries, rc = -1;

	for (tries = 0; tries < 3; tries++) {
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
		lxx_msleep(5u);
	}
	return rc;
}

static bool
lxx_gt_version_ok(void)
{
	uint8_t v[28];
	uint32_t sum = 0, nz = 0;
	int i;

	if (lxx_gt_read(LXX_REG_VERSION, v, 28u) != 0) return false;
	for (i = 0; i < 26; i++) { sum += v[i]; nz |= v[i]; }
	if (!nz) return false;
	if ((sum & 0xffffu) != (uint32_t)(v[26] | (v[27] << 8))) {
		printf("LXX504 GT: version checksum mismatch\n");
		return false;
	}
	return v[0] == 'B' && v[1] == 'E' && v[2] == 'R' &&
	       v[3] == 'L' && v[4] == 'I' && v[5] == 'N';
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
		}
	}
	lxx_gt.active = 0;
}

static int
lxx_gt_poll_once(void)
{
	uint8_t d[26];
	uint8_t zero = 0;
	uint32_t n, mask = 0, sum = 0;
	int i;

	if (lxx_gt_read(LXX_REG_TOUCH, d, 8u) != 0) return -1;
	if (!(d[0] & 0x80u) || !lxx_gt_head_ok(d)) return 0;
	n = d[2] & 0x0fu;
	if (n == 0u) {
		lxx_gt_release_all();
		(void)lxx_gt_write(LXX_REG_TOUCH, &zero, 1u);
		return 0;
	}
	if (n > LXX_GT_MAX_FINGERS) {
		(void)lxx_gt_write(LXX_REG_TOUCH, &zero, 1u);
		return 0;
	}
	if (lxx_gt_read(LXX_REG_TOUCH + 8u, d + 8, n * 8u + 2u) != 0) return -1;
	for (i = 0; i < (int)(n * 8u); i++) sum += d[8 + i];
	if ((sum & 0xffffu) != (uint32_t)(d[8 + n * 8u] | (d[9 + n * 8u] << 8))) {
		(void)lxx_gt_write(LXX_REG_TOUCH, &zero, 1u);
		return 0;
	}
	for (i = 0; i < (int)n; i++) {
		const uint8_t *p = &d[8 + i * 8];
		int id = (p[0] >> 4) & 0x0f;
		int x = (int)(((uint32_t)p[2] | ((uint32_t)p[3] << 8)) / 8u);
		int y = (int)(((uint32_t)p[4] | ((uint32_t)p[5] << 8)) / 8u);

		if (id >= LXX_GT_MAX_FINGERS) continue;
		if (x < 0) x = 0;
		if (x > 1079) x = 1079;
		if (y < 0) y = 0;
		if (y > 2399) y = 2399;
		lxx_gt.x[id] = x;
		lxx_gt.y[id] = y;
		mask |= (1u << id);
		sweet_hid_touch(id, 1, x, y);
	}
	for (i = 0; i < LXX_GT_MAX_FINGERS; i++) {
		if ((lxx_gt.active & (1u << i)) && !(mask & (1u << i))) {
			sweet_hid_touch(i, 0, lxx_gt.x[i], lxx_gt.y[i]);
		}
	}
	lxx_gt.active = mask;
	(void)lxx_gt_write(LXX_REG_TOUCH, &zero, 1u);
	return 1;
}

static bool
probe_all_pairs_after_rst(void)
{
	/* Test 118: Test 117 eliminated 126..191 (except 175/176, 176/177).
	 * Now sweep EVERY remaining mode=1 pull=1/1/1 pair in gpio_init_default
	 * (plus 136/137, 143/144, 145/146, 180/181) using BOTH write and read pings. */
	static const uint32_t pairs[][2] = {
		{ 175u, 176u }, { 176u, 177u },
		{ 28u, 29u }, { 30u, 31u }, { 32u, 33u },
		{ 36u, 37u }, { 64u, 65u },
		{ 136u, 137u }, { 143u, 144u }, { 145u, 146u }, { 180u, 181u },
	};
	static const uint8_t addrs[] = { 0x5du, 0x14u };
	uint32_t pi;

	for (pi = 0; pi < (sizeof(pairs) / sizeof(pairs[0])); pi++) {
		uint32_t scl = pairs[pi][0], sda = pairs[pi][1];
		uint32_t old_scl = bb_get_mode(scl), old_sda = bb_get_mode(sda);
		struct lxx_bb_bus bus;
		uint8_t a, list[6];
		uint32_t cnt = 0;
		int ai;

		bb_init_bus(&bus, scl, sda, 10);
		(void)bb_set_mode(scl, 0u);
		(void)bb_set_mode(sda, 0u);
		bb_scl_rel(&bus);
		bb_sda_rel(&bus);
		delay(30);

		if (!bb_scl_is_high(&bus) || !bb_sda_is_high(&bus)) {
			(void)bb_set_mode(scl, old_scl);
			(void)bb_set_mode(sda, old_sda);
			continue;
		}
		for (ai = 0; ai < 2; ai++) {
			bool ack_w = bb_ping(&bus, addrs[ai]);
			bool ack_r = false;
			if (!ack_w) {
				bb_start(&bus);
				ack_r = bb_write_byte(&bus, (uint8_t)((addrs[ai] << 1) | 1u));
				bb_stop(&bus);
			}
			if (ack_w || ack_r) {
				lxx_gt.tp_bus = bus;
				lxx_gt.addr = addrs[ai];
				if (lxx_gt_dev_confirm() == 0) {
					printf("LXX504 GT: FOUND %u/%u addr=0x%02x (w=%d r=%d)\n",
					    scl, sda, addrs[ai], ack_w, ack_r);
					return true;
				}
				printf("LXX504 GT: ACK %u/%u 0x%02x (w=%d r=%d) confirm fail\n",
				    scl, sda, addrs[ai], ack_w, ack_r);
			}
		}
		for (a = 0x08u; a <= 0x77u; a++) {
			if (bb_ping(&bus, a)) {
				if (cnt < 6u) list[cnt] = a;
				cnt++;
			}
		}
		if (cnt) {
			printf("LXX504 GT: %u/%u n=%u [%02x %02x %02x %02x]\n",
			    scl, sda, cnt,
			    cnt > 0 ? list[0] : 0, cnt > 1 ? list[1] : 0,
			    cnt > 2 ? list[2] : 0, cnt > 3 ? list[3] : 0);
		}
		(void)bb_set_mode(scl, old_scl);
		(void)bb_set_mode(sda, old_sda);
	}
	return false;
}

static void
lxx_gt_thread(void *arg, wait_result_t wr)
{
	/* Test 117: Test 116 proved int raw=1 -> ldo=1 -> rst=0!
	 * GT9916 is alive and responds to GPIO15 (RST). Now sweep EVERY
	 * candidate MT6877 I2C pair (126..191) right after RST pulse. */
	uint32_t bad = 0;
	uint32_t int_pre, int_ldo, int_rst;
	bool found = false;
	(void)arg;
	(void)wr;

	int_pre = (lxx_rd32(lxx_gt.gpio, GPIO_DI(0)) & GPIO_INT_BIT) ? 1u : 0u;
	(void)lxx_gt_power_on();
	lxx_msleep(30u);
	int_ldo = (lxx_rd32(lxx_gt.gpio, GPIO_DI(0)) & GPIO_INT_BIT) ? 1u : 0u;

	/* Pulse RST (GPIO15) 0->1 while leaving INT (GPIO14) as pure input */
	(void)bb_set_mode(15u, 0u);
	lxx_wr32(lxx_gt.gpio, GPIO_DIR(0), lxx_rd32(lxx_gt.gpio, GPIO_DIR(0)) | GPIO_RESET_BIT);
	lxx_wr32(lxx_gt.gpio, GPIO_DO(0), lxx_rd32(lxx_gt.gpio, GPIO_DO(0)) & ~GPIO_RESET_BIT);
	lxx_msleep(15u);
	lxx_wr32(lxx_gt.gpio, GPIO_DO(0), lxx_rd32(lxx_gt.gpio, GPIO_DO(0)) | GPIO_RESET_BIT);
	lxx_msleep(100u);
	int_rst = (lxx_rd32(lxx_gt.gpio, GPIO_DI(0)) & GPIO_INT_BIT) ? 1u : 0u;

	found = probe_all_pairs_after_rst();

	if (!found) {
		printf("LXX504 GT: none found int raw=%u ldo=%u rst=%u\n",
		    int_pre, int_ldo, int_rst);
		return;
	}

	if (!lxx_gt_version_ok()) {
		printf("LXX504 GT: BERLIN version check failed at 0x%02x; exiting\n", lxx_gt.addr);
		return;
	}
	lxx_gt.tp_bus.dly = 4; /* ~80-100 kHz for responsive polling */
	printf("LXX504 GT: GT9916 ready pair=%u/%u addr=0x%02x (1080x2400 /8)\n",
	    lxx_gt.tp_bus.scl_pin, lxx_gt.tp_bus.sda_pin, lxx_gt.addr);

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
