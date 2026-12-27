/*
 * Lava Agni 2 5G (LXX504 / MT6877) Goodix GT9916 BerlinD I2C0 touch driver.
 *
 * Verified from lxx504_dtb_0.dts / lxx504_dtbo_0.dts:
 *   - Controller: i2c0@11e00000 (mediatek,mt6877-i2c, 400 kHz)
 *   - Clock gate: imp_iic_wrap 0x11e01000 (sta=0xe00, clr=0xe04, set=0xe08)
 *   - Slave:      gt9916@5d (goodix,brl-d, 7-bit address 0x5d)
 *   - Power:      mt6360 LDO3/VMC (1.8V, 0x3a) & LDO2/VTP (3.3V, 0xd0) on I2C5
 *   - IRQ/Reset:  GPIO 14 (EINT 14) / GPIO 15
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

#define LXX_I2C0_PA             0x11e00000UL
#define LXX_IMP_CG_STA          0x1e00u /* 0x11e01e00 relative to 0x11e00000 */
#define LXX_IMP_CG_CLR          0x1e04u /* 0x11e01e04 relative to 0x11e00000 */
#define LXX_GPIO_PAGE_PA        0x10004000UL
#define LXX_GPIO_OFF            0x1000u /* 0x10005000 relative to 0x10004000 */

#define LXX_GT_ADDR             0x5du
#define LXX_GT_MAX_FINGERS      2
#define LXX_GT_POLL_MS          8u
#define LXX_GT_BAD_LIMIT        50u
#define LXX_GT_FIFO_CHUNK       8u

#define LXX_REG_CONFIRM         0x10000u
#define LXX_REG_VERSION         0x10014u
#define LXX_REG_TOUCH           0x10308u

/* MediaTek mt_i2c_regs_v2 / v3 offsets (mt6877-i2c) */
#define I2C_DATA_PORT           0x00u
#define I2C_SLAVE_ADDR_V2       0x04u
#define I2C_SLAVE_ADDR_V3       0x94u
#define I2C_INTR_MASK           0x08u
#define I2C_INTR_STAT           0x0cu
#define I2C_CONTROL             0x10u
#define I2C_TRANSFER_LEN        0x14u
#define I2C_TRANSAC_LEN         0x18u
#define I2C_TIMING              0x20u
#define I2C_START               0x24u
#define I2C_IO_CONFIG           0x28u
#define I2C_FIFO_STAT           0x30u
#define I2C_FIFO_ADDR_CLR       0x38u
#define I2C_SOFTRESET           0x50u
#define I2C_DCM_EN              0x54u
#define I2C_LTIMING             0x60u
#define I2C_TRANSFER_LEN_AUX    0x6cu
#define I2C_CLOCK_DIV           0x70u

#define I2C_INTR_COMP           (1u << 0)
#define I2C_INTR_ACKERR         (1u << 1)
#define I2C_INTR_HS_NACKERR     (1u << 2)
#define I2C_INTR_ERR            (I2C_INTR_ACKERR | I2C_INTR_HS_NACKERR)

#define I2C_CTRL_RS_STOP        (1u << 1)
#define I2C_CTRL_CLK_EXT_EN     (1u << 3)
#define I2C_CTRL_DIR_CHANGE     (1u << 4)
#define I2C_CTRL_ACKERR_DET_EN  (1u << 5)

/* MTK GPIO register offsets (relative to 0x10005000) */
#define GPIO_DIR(n)             (0x000u + ((n) * 0x10u))
#define GPIO_DO(n)              (0x100u + ((n) * 0x10u))
#define GPIO_DI(n)              (0x200u + ((n) * 0x10u))
#define GPIO_MODE(n)            (0x300u + ((n) * 0x10u))

/* I2C5 bit-bang for MT6360 LDO sub-address 0x64: GPIO132 SCL / GPIO133 SDA */
#define GT_SCL                  (1u << 4)
#define GT_SDA                  (1u << 5)
#define GT_I2C5_MODE            0x400u
#define GT_I2C5_DIR             GPIO_DIR(4)
#define GT_I2C5_DO              GPIO_DO(4)
#define GT_I2C5_DI              GPIO_DI(4)

/* Reset GPIO15 (bank 0), IOVDD switch GPIO110 (bank 3) */
#define GPIO_RESET_BIT          (1u << 15)
#define GPIO_IOVDD_BIT          (1u << 14)

/* MT6360 LDO sub-address on I2C5 */
#define GT_PMIC_ADDR            0x64u
#define GT_LDO3_EN              0x05u
#define GT_LDO3_VOUT            0x09u
#define GT_LDO2_EN              0x11u
#define GT_LDO2_VOUT            0x15u

struct lxx_gt_state {
	vm_offset_t i2c;
	vm_offset_t gpio;
	uint32_t sa_off;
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

/* ---- I2C5 bit-bang for MT6360 LDO2/LDO3 power rails ---- */

static void
lxx_gpio_set_do(uint32_t off, uint32_t mask, bool high)
{
	uint32_t v = lxx_rd32(lxx_gt.gpio, off);
	lxx_wr32(lxx_gt.gpio, off, high ? (v | mask) : (v & ~mask));
}

static void
bb_scl_rel(void)
{
	lxx_wr32(lxx_gt.gpio, GT_I2C5_DIR, lxx_rd32(lxx_gt.gpio, GT_I2C5_DIR) & ~GT_SCL);
}

static void
bb_scl_low(void)
{
	lxx_gpio_set_do(GT_I2C5_DO, GT_SCL, false);
	lxx_wr32(lxx_gt.gpio, GT_I2C5_DIR, lxx_rd32(lxx_gt.gpio, GT_I2C5_DIR) | GT_SCL);
}

static void
bb_sda_rel(void)
{
	lxx_wr32(lxx_gt.gpio, GT_I2C5_DIR, lxx_rd32(lxx_gt.gpio, GT_I2C5_DIR) & ~GT_SDA);
}

static void
bb_sda_low(void)
{
	lxx_gpio_set_do(GT_I2C5_DO, GT_SDA, false);
	lxx_wr32(lxx_gt.gpio, GT_I2C5_DIR, lxx_rd32(lxx_gt.gpio, GT_I2C5_DIR) | GT_SDA);
}

static bool
bb_sda_read(void)
{
	bb_sda_rel();
	delay(2);
	return (lxx_rd32(lxx_gt.gpio, GT_I2C5_DI) & GT_SDA) != 0;
}

static void
bb_start(void)
{
	bb_sda_rel();
	bb_scl_rel();
	delay(5);
	bb_sda_low();
	delay(5);
	bb_scl_low();
	delay(5);
}

static void
bb_stop(void)
{
	bb_sda_low();
	delay(5);
	bb_scl_rel();
	delay(5);
	bb_sda_rel();
	delay(5);
}

static bool
bb_write_byte(uint8_t b)
{
	int i;
	bool ack;

	for (i = 7; i >= 0; i--) {
		if ((b >> i) & 1) bb_sda_rel(); else bb_sda_low();
		delay(5);
		bb_scl_rel();
		delay(5);
		bb_scl_low();
		delay(5);
	}
	bb_sda_rel();
	delay(5);
	bb_scl_rel();
	delay(5);
	ack = !bb_sda_read();
	bb_scl_low();
	delay(5);
	return ack;
}

static uint8_t
bb_read_byte(bool ack)
{
	uint8_t b = 0;
	int i;

	for (i = 7; i >= 0; i--) {
		bb_sda_rel();
		delay(5);
		bb_scl_rel();
		delay(5);
		if (bb_sda_read()) b |= (uint8_t)(1u << i);
		bb_scl_low();
		delay(5);
	}
	bb_sda_rel();
	delay(5);
	if (ack) bb_sda_low();
	delay(5);
	bb_scl_rel();
	delay(5);
	bb_scl_low();
	delay(5);
	bb_sda_rel();
	return b;
}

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
pmic_read(uint8_t reg, uint8_t *val)
{
	uint8_t d[2], c[3];

	bb_start();
	if (!bb_write_byte(GT_PMIC_ADDR << 1) ||
	    !bb_write_byte(reg & 0x3fu)) {
		bb_stop();
		return false;
	}
	bb_start();
	if (!bb_write_byte((GT_PMIC_ADDR << 1) | 1u)) {
		bb_stop();
		return false;
	}
	d[0] = bb_read_byte(true);
	d[1] = bb_read_byte(false);
	bb_stop();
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
pmic_write(uint8_t reg, uint8_t val)
{
	uint8_t c[3];

	c[0] = GT_PMIC_ADDR << 1;
	c[1] = reg & 0x3fu;
	c[2] = val;
	bb_start();
	if (!bb_write_byte(GT_PMIC_ADDR << 1) ||
	    !bb_write_byte(reg & 0x3fu) ||
	    !bb_write_byte(val) ||
	    !bb_write_byte(lxx_crc8(c, 3)) ||
	    !bb_write_byte(0)) {
		bb_stop();
		return false;
	}
	bb_stop();
	return true;
}

static bool
lxx_gt_power_on(void)
{
	uint8_t en3 = 0, en2 = 0, v3 = 0, v2 = 0;
	uint32_t v;

	if (!lxx_gt.gpio) {
		return false;
	}
	/* I2C5 pins 132/133 to GPIO, released */
	v = lxx_rd32(lxx_gt.gpio, GT_I2C5_MODE);
	lxx_wr32(lxx_gt.gpio, GT_I2C5_MODE, v & ~(0xffu << 16));
	lxx_wr32(lxx_gt.gpio, GT_I2C5_DIR, lxx_rd32(lxx_gt.gpio, GT_I2C5_DIR) & ~(GT_SCL | GT_SDA));
	lxx_wr32(lxx_gt.gpio, GT_I2C5_DO, lxx_rd32(lxx_gt.gpio, GT_I2C5_DO) & ~(GT_SCL | GT_SDA));
	delay(20);
	if ((lxx_rd32(lxx_gt.gpio, GT_I2C5_DI) & (GT_SCL | GT_SDA)) != (GT_SCL | GT_SDA)) {
		printf("LXX504 GT: I2C5 idle low; skip rail init\n");
		return false;
	}
	if (!pmic_read(GT_LDO3_EN, &en3) || !pmic_read(GT_LDO2_EN, &en2) ||
	    !pmic_read(GT_LDO3_VOUT, &v3) || !pmic_read(GT_LDO2_VOUT, &v2)) {
		printf("LXX504 GT: MT6360 read failed\n");
		return false;
	}
	printf("LXX504 GT: pre LDO3 en=%02x v=%02x LDO2 en=%02x v=%02x\n", en3, v3, en2, v2);
	if (!pmic_write(GT_LDO3_EN, en3 & ~0x40u) ||
	    !pmic_write(GT_LDO2_EN, en2 & ~0x40u)) {
		return false;
	}
	lxx_msleep(20u);
	if (v3 < 0x3au || v3 > 0x40u) {
		if (!pmic_write(GT_LDO3_VOUT, 0x3au)) return false;
	}
	if (v2 < 0xd0u || v2 > 0xd9u) {
		if (!pmic_write(GT_LDO2_VOUT, 0xd0u)) return false;
	}
	if (!pmic_read(GT_LDO3_VOUT, &v3) || !pmic_read(GT_LDO2_VOUT, &v2)) {
		return false;
	}
	/* IOVDD switch GPIO110 high, then VMC 1.8V and VTP 3.3V */
	v = lxx_rd32(lxx_gt.gpio, GPIO_MODE(13));
	lxx_wr32(lxx_gt.gpio, GPIO_MODE(13), v & ~(0xfu << 24));
	lxx_wr32(lxx_gt.gpio, GPIO_DIR(3), lxx_rd32(lxx_gt.gpio, GPIO_DIR(3)) | GPIO_IOVDD_BIT);
	lxx_wr32(lxx_gt.gpio, GPIO_DO(3), lxx_rd32(lxx_gt.gpio, GPIO_DO(3)) | GPIO_IOVDD_BIT);
	lxx_msleep(3u);

	if (!pmic_read(GT_LDO3_EN, &en3) || !pmic_write(GT_LDO3_EN, en3 | 0x40u)) return false;
	lxx_msleep(30u);
	if (!pmic_read(GT_LDO2_EN, &en2) || !pmic_write(GT_LDO2_EN, en2 | 0x40u)) return false;
	(void)pmic_read(GT_LDO3_EN, &en3);
	(void)pmic_read(GT_LDO2_EN, &en2);
	printf("LXX504 GT: rails on LDO3=%02x/%02x LDO2=%02x/%02x\n", en3, v3, en2, v2);
	lxx_msleep(15u);
	return true;
}

/* ---- MT6877 I2C0 hardware PIO controller ---- */

static void
lxx_i2c_reset(void)
{
	lxx_wr32(lxx_gt.i2c, I2C_SOFTRESET, 1u);
	delay(20);
	lxx_wr32(lxx_gt.i2c, I2C_INTR_MASK, 0u);
	lxx_wr32(lxx_gt.i2c, I2C_INTR_STAT, 0xffffu);
	lxx_wr32(lxx_gt.i2c, I2C_FIFO_ADDR_CLR, 1u);
	lxx_wr32(lxx_gt.i2c, I2C_DCM_EN, 0u);
	/* Open-drain + standard divider (clock-div=<1> -> 0) + safe timing */
	lxx_wr32(lxx_gt.i2c, I2C_IO_CONFIG, 0x0003u);
	lxx_wr32(lxx_gt.i2c, I2C_CLOCK_DIV, 0u);
	lxx_wr32(lxx_gt.i2c, I2C_TIMING, 0x1020u);
	lxx_wr32(lxx_gt.i2c, I2C_LTIMING, 0x1020u);
}

static int
lxx_i2c_wait_comp(uint32_t timeout_us)
{
	uint32_t i;

	for (i = 0; i < timeout_us; i += 10u) {
		uint32_t st = lxx_rd32(lxx_gt.i2c, I2C_INTR_STAT);
		if (st & I2C_INTR_ERR) {
			lxx_wr32(lxx_gt.i2c, I2C_INTR_STAT, st);
			return (int)st;
		}
		if (st & I2C_INTR_COMP) {
			lxx_wr32(lxx_gt.i2c, I2C_INTR_STAT, st);
			return 0;
		}
		delay(10);
	}
	lxx_i2c_reset();
	return -2;
}

static int
lxx_gt_write(uint32_t reg, const uint8_t *data, uint32_t len)
{
	uint32_t i;

	if (len > 4u) return -1;
	lxx_wr32(lxx_gt.i2c, I2C_FIFO_ADDR_CLR, 1u);
	lxx_wr32(lxx_gt.i2c, I2C_INTR_STAT, 0xffffu);
	lxx_wr32(lxx_gt.i2c, lxx_gt.sa_off, ((uint32_t)lxx_gt.addr << 1) | 0u);
	lxx_wr32(lxx_gt.i2c, I2C_CONTROL, I2C_CTRL_ACKERR_DET_EN | I2C_CTRL_CLK_EXT_EN);
	lxx_wr32(lxx_gt.i2c, I2C_TRANSFER_LEN, 4u + len);
	lxx_wr32(lxx_gt.i2c, I2C_TRANSAC_LEN, 1u);

	lxx_wr32(lxx_gt.i2c, I2C_DATA_PORT, (reg >> 24) & 0xffu);
	lxx_wr32(lxx_gt.i2c, I2C_DATA_PORT, (reg >> 16) & 0xffu);
	lxx_wr32(lxx_gt.i2c, I2C_DATA_PORT, (reg >> 8) & 0xffu);
	lxx_wr32(lxx_gt.i2c, I2C_DATA_PORT, reg & 0xffu);
	for (i = 0; i < len; i++) {
		lxx_wr32(lxx_gt.i2c, I2C_DATA_PORT, data[i]);
	}
	lxx_wr32(lxx_gt.i2c, I2C_START, 1u);
	return lxx_i2c_wait_comp(20000u);
}

static int
lxx_gt_read_chunk(uint32_t reg, uint8_t *out, uint32_t len)
{
	uint32_t i;
	int rc;

	if (len == 0u || len > LXX_GT_FIFO_CHUNK) return -1;
	lxx_wr32(lxx_gt.i2c, I2C_FIFO_ADDR_CLR, 1u);
	lxx_wr32(lxx_gt.i2c, I2C_INTR_STAT, 0xffffu);
	lxx_wr32(lxx_gt.i2c, lxx_gt.sa_off, ((uint32_t)lxx_gt.addr << 1) | 0u);
	lxx_wr32(lxx_gt.i2c, I2C_CONTROL,
	    I2C_CTRL_RS_STOP | I2C_CTRL_DIR_CHANGE |
	    I2C_CTRL_ACKERR_DET_EN | I2C_CTRL_CLK_EXT_EN);
	lxx_wr32(lxx_gt.i2c, I2C_TRANSFER_LEN, 4u);
	lxx_wr32(lxx_gt.i2c, I2C_TRANSFER_LEN_AUX, len);
	lxx_wr32(lxx_gt.i2c, I2C_TRANSAC_LEN, 2u);

	lxx_wr32(lxx_gt.i2c, I2C_DATA_PORT, (reg >> 24) & 0xffu);
	lxx_wr32(lxx_gt.i2c, I2C_DATA_PORT, (reg >> 16) & 0xffu);
	lxx_wr32(lxx_gt.i2c, I2C_DATA_PORT, (reg >> 8) & 0xffu);
	lxx_wr32(lxx_gt.i2c, I2C_DATA_PORT, reg & 0xffu);
	lxx_wr32(lxx_gt.i2c, I2C_START, 1u);

	rc = lxx_i2c_wait_comp(20000u);
	if (rc) return rc;
	for (i = 0; i < len; i++) {
		out[i] = (uint8_t)(lxx_rd32(lxx_gt.i2c, I2C_DATA_PORT) & 0xffu);
	}
	return 0;
}

static int
lxx_gt_read(uint32_t reg, uint8_t *out, uint32_t len)
{
	uint32_t off = 0u;

	while (off < len) {
		uint32_t n = len - off;
		if (n > LXX_GT_FIFO_CHUNK) n = LXX_GT_FIFO_CHUNK;
		if (lxx_gt_read_chunk(reg + off, out + off, n)) return -1;
		off += n;
	}
	return 0;
}

static void
lxx_gt_reset_pin(void)
{
	uint32_t m;

	if (!lxx_gt.gpio) return;
	/* Goodix BerlinD address strap: drive INT (GPIO14) LOW during RST rising edge -> 0x5d */
	m = lxx_rd32(lxx_gt.gpio, GPIO_MODE(1));
	lxx_wr32(lxx_gt.gpio, GPIO_MODE(1), m & ~(0xffu << 24));
	lxx_wr32(lxx_gt.gpio, GPIO_DIR(0), lxx_rd32(lxx_gt.gpio, GPIO_DIR(0)) | (1u << 14) | GPIO_RESET_BIT);
	lxx_wr32(lxx_gt.gpio, GPIO_DO(0), lxx_rd32(lxx_gt.gpio, GPIO_DO(0)) & ~((1u << 14) | GPIO_RESET_BIT));
	lxx_msleep(12u);
	lxx_wr32(lxx_gt.gpio, GPIO_DO(0), lxx_rd32(lxx_gt.gpio, GPIO_DO(0)) | GPIO_RESET_BIT);
	lxx_msleep(55u);
	/* Release INT (GPIO14) back to input */
	lxx_wr32(lxx_gt.gpio, GPIO_DIR(0), lxx_rd32(lxx_gt.gpio, GPIO_DIR(0)) & ~(1u << 14));
	lxx_msleep(50u);
}

static int
lxx_gt_probe_addr(uint8_t addr)
{
	uint8_t b = 0;
	lxx_wr32(lxx_gt.i2c, I2C_FIFO_ADDR_CLR, 1u);
	lxx_wr32(lxx_gt.i2c, I2C_INTR_STAT, 0xffffu);
	lxx_wr32(lxx_gt.i2c, lxx_gt.sa_off, ((uint32_t)addr << 1) | 0u);
	lxx_wr32(lxx_gt.i2c, I2C_CONTROL, I2C_CTRL_ACKERR_DET_EN | I2C_CTRL_CLK_EXT_EN);
	lxx_wr32(lxx_gt.i2c, I2C_TRANSFER_LEN, 1u);
	lxx_wr32(lxx_gt.i2c, I2C_TRANSAC_LEN, 1u);
	lxx_wr32(lxx_gt.i2c, I2C_DATA_PORT, b);
	lxx_wr32(lxx_gt.i2c, I2C_START, 1u);
	return lxx_i2c_wait_comp(5000u);
}

static int
lxx_gt_dev_confirm(void)
{
	uint8_t aa[4] = { 0xaa, 0xaa, 0xaa, 0xaa };
	uint8_t rx[8];
	int i, tries, rc = -1;

	for (tries = 0; tries < 3; tries++) {
		rc = lxx_gt_write(LXX_REG_CONFIRM, aa, 4u);
		if (rc == 0) rc = lxx_gt_write(LXX_REG_CONFIRM + 4u, aa, 4u);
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

static void
lxx_gt_thread(void *arg, wait_result_t wr)
{
	uint32_t bad = 0, cg_pre, cg_post;
	int rc;
	(void)arg;
	(void)wr;

	/* 1. Ungate imp_iic_wrap clock gate for i2c0 (0x11e01e00 / 0x11e01e04) */
	cg_pre = lxx_rd32(lxx_gt.i2c, LXX_IMP_CG_STA);
	lxx_wr32(lxx_gt.i2c, LXX_IMP_CG_CLR, 1u);
	delay(20);
	cg_post = lxx_rd32(lxx_gt.i2c, LXX_IMP_CG_STA);
	printf("LXX504 GT: cg pre=%08x post=%08x tim=%04x ltim=%04x div=%04x\n",
	    cg_pre, cg_post,
	    lxx_rd32(lxx_gt.i2c, I2C_TIMING),
	    lxx_rd32(lxx_gt.i2c, I2C_LTIMING),
	    lxx_rd32(lxx_gt.i2c, I2C_CLOCK_DIV));

	/* 2. Power up MT6360 LDO3 (1.8V) & LDO2 (3.3V) via I2C5 CRC8 */
	(void)lxx_gt_power_on();

	/* 3. Reset GT9916 with INT=LOW strap, detect addr on i2c0, and confirm */
	lxx_gt.addr = LXX_GT_ADDR;
	lxx_i2c_reset();
	lxx_wr32(lxx_gt.i2c, I2C_SLAVE_ADDR_V3, ((uint32_t)LXX_GT_ADDR << 1) | 0u);
	lxx_wr32(lxx_gt.i2c, I2C_SLAVE_ADDR_V2, ((uint32_t)LXX_GT_ADDR << 1) | 0u);
	{
		uint32_t sa94 = lxx_rd32(lxx_gt.i2c, I2C_SLAVE_ADDR_V3);
		lxx_gt.sa_off = (sa94 == ((uint32_t)LXX_GT_ADDR << 1)) ? I2C_SLAVE_ADDR_V3 : I2C_SLAVE_ADDR_V2;
	}
	lxx_gt_reset_pin();
	{
		uint8_t a, found = 0;
		for (a = 0x08u; a < 0x78u; a++) {
			if (lxx_gt_probe_addr(a) == 0) {
				printf("LXX504 GT: i2c0 ACK at 0x%02x\n", a);
				if (!found || a == 0x5du || a == 0x14u) found = a;
			}
		}
		if (found) lxx_gt.addr = found;
		else printf("LXX504 GT: i2c0 scan found 0 ACKs\n");
	}
	rc = lxx_gt_dev_confirm();
	if (rc != 0) {
		printf("LXX504 GT: confirm(0x%02x) failed rc=%d st=%04x fifo=%04x tim=%04x; exiting\n",
		    lxx_gt.addr, rc, lxx_rd32(lxx_gt.i2c, I2C_INTR_STAT),
		    lxx_rd32(lxx_gt.i2c, I2C_FIFO_STAT),
		    lxx_rd32(lxx_gt.i2c, I2C_TIMING));
		return;
	}
	if (!lxx_gt_version_ok()) {
		printf("LXX504 GT: BERLIN version check failed at 0x%02x; exiting\n", lxx_gt.addr);
		return;
	}
	printf("LXX504 GT: GT9916 ready on i2c0 0x%02x (1080x2400, /8 scale)\n", lxx_gt.addr);

	for (;;) {
		int prc = lxx_gt_poll_once();
		if (prc < 0) {
			bad++;
			if (bad >= LXX_GT_BAD_LIMIT) {
				lxx_gt_release_all();
				lxx_i2c_reset();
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
	lxx_gt.i2c = ml_io_map(LXX_I2C0_PA, 0x4000UL);
	if (!lxx_gt.i2c) {
		printf("LXX504 GT: ml_io_map(i2c0) failed\n");
		return;
	}
	gpio_page = ml_io_map(LXX_GPIO_PAGE_PA, 0x4000UL);
	lxx_gt.gpio = gpio_page ? (gpio_page + LXX_GPIO_OFF) : 0;

	if (kernel_thread_start(lxx_gt_thread, NULL, &th) != KERN_SUCCESS) {
		printf("LXX504 GT: kernel_thread_start failed\n");
		return;
	}
	printf("LXX504 GT: poll thread started\n");
	thread_deallocate(th);
}
#endif /* ARM64_BOARD_CONFIG_SWEET */
