/*
 * Lava Agni 2 5G (LXX504 / MT6877) Goodix GT9916 BerlinD I2C0 touch driver.
 *
 * Verified from lxx504_dtb_0.dts / lxx504_dtbo_0.dts:
 *   - Controller: i2c0@11e00000 (mediatek,mt6877-i2c, 400 kHz)
 *   - Slave:      gt9916@5d (goodix,brl-d, 7-bit address 0x5d)
 *   - IRQ/Reset:  GPIO 14 (EINT 14) / GPIO 15
 *   - Range:      panel-max-x = 0x21c0 (8640), panel-max-y = 0x4b00 (19200)
 *                 -> divide by 8 for 1080x2400 canvas coordinates
 *
 * Uses MTK I2C hardware PIO transfers (<= 8 bytes per FIFO phase, no DMA)
 * and reports contacts via the existing SweetHIDTouch API.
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

/* MediaTek mt_i2c_regs_v2 offsets (mt6877-i2c) */
#define I2C_DATA_PORT           0x00u
#define I2C_SLAVE_ADDR          0x04u
#define I2C_INTR_MASK           0x08u
#define I2C_INTR_STAT           0x0cu
#define I2C_CONTROL             0x10u
#define I2C_TRANSFER_LEN        0x14u
#define I2C_TRANSAC_LEN         0x18u
#define I2C_START               0x24u
#define I2C_FIFO_ADDR_CLR       0x38u
#define I2C_SOFTRESET           0x50u
#define I2C_TRANSFER_LEN_AUX    0x6cu

#define I2C_INTR_COMP           (1u << 0)
#define I2C_INTR_ACKERR         (1u << 1)
#define I2C_INTR_HS_NACKERR     (1u << 2)
#define I2C_INTR_ERR            (I2C_INTR_ACKERR | I2C_INTR_HS_NACKERR)

#define I2C_CTRL_RS_STOP        (1u << 1)
#define I2C_CTRL_CLK_EXT_EN     (1u << 3)
#define I2C_CTRL_DIR_CHANGE     (1u << 4)
#define I2C_CTRL_ACKERR_DET_EN  (1u << 5)

/* MTK GPIO bank 0 offsets */
#define GPIO_DIR0               0x000u
#define GPIO_DO0                0x100u
#define GPIO_MODE1              0x310u
#define GPIO_RESET_BIT          (1u << 15)

struct lxx_gt_state {
	vm_offset_t i2c;
	vm_offset_t gpio;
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

static void
lxx_i2c_reset(void)
{
	lxx_wr32(lxx_gt.i2c, I2C_SOFTRESET, 1u);
	delay(20);
	lxx_wr32(lxx_gt.i2c, I2C_INTR_MASK, 0u);
	lxx_wr32(lxx_gt.i2c, I2C_INTR_STAT, 0xffffu);
	lxx_wr32(lxx_gt.i2c, I2C_FIFO_ADDR_CLR, 1u);
}

static int
lxx_i2c_wait_comp(uint32_t timeout_us)
{
	uint32_t i;

	for (i = 0; i < timeout_us; i += 10u) {
		uint32_t st = lxx_rd32(lxx_gt.i2c, I2C_INTR_STAT);
		if (st & I2C_INTR_ERR) {
			lxx_wr32(lxx_gt.i2c, I2C_INTR_STAT, st);
			return -1;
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

/*
 * Write 4-byte BE register address + up to 4 payload bytes (<= 8 total).
 */
static int
lxx_gt_write(uint32_t reg, const uint8_t *data, uint32_t len)
{
	uint32_t i;

	if (len > 4u) {
		return -1;
	}
	lxx_wr32(lxx_gt.i2c, I2C_FIFO_ADDR_CLR, 1u);
	lxx_wr32(lxx_gt.i2c, I2C_INTR_STAT, 0xffffu);
	lxx_wr32(lxx_gt.i2c, I2C_SLAVE_ADDR, (LXX_GT_ADDR << 1) | 0u);
	lxx_wr32(lxx_gt.i2c, I2C_CONTROL,
	    I2C_CTRL_ACKERR_DET_EN | I2C_CTRL_CLK_EXT_EN);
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

/*
 * Write 4-byte BE register address and read up to 8 bytes with repeated START.
 */
static int
lxx_gt_read_chunk(uint32_t reg, uint8_t *out, uint32_t len)
{
	uint32_t i;
	int rc;

	if (len == 0u || len > LXX_GT_FIFO_CHUNK) {
		return -1;
	}
	lxx_wr32(lxx_gt.i2c, I2C_FIFO_ADDR_CLR, 1u);
	lxx_wr32(lxx_gt.i2c, I2C_INTR_STAT, 0xffffu);
	lxx_wr32(lxx_gt.i2c, I2C_SLAVE_ADDR, (LXX_GT_ADDR << 1) | 0u);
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
	if (rc) {
		return rc;
	}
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
		if (n > LXX_GT_FIFO_CHUNK) {
			n = LXX_GT_FIFO_CHUNK;
		}
		if (lxx_gt_read_chunk(reg + off, out + off, n)) {
			return -1;
		}
		off += n;
	}
	return 0;
}

static void
lxx_gt_reset_pin(void)
{
	uint32_t m;

	if (!lxx_gt.gpio) {
		return;
	}
	/* GPIO 15 mode -> 0 (GPIO), output low 10 ms -> high 100 ms */
	m = lxx_rd32(lxx_gt.gpio, GPIO_MODE1);
	lxx_wr32(lxx_gt.gpio, GPIO_MODE1, m & ~(0xfu << 28));
	lxx_wr32(lxx_gt.gpio, GPIO_DIR0,
	    lxx_rd32(lxx_gt.gpio, GPIO_DIR0) | GPIO_RESET_BIT);
	lxx_wr32(lxx_gt.gpio, GPIO_DO0,
	    lxx_rd32(lxx_gt.gpio, GPIO_DO0) & ~GPIO_RESET_BIT);
	lxx_msleep(10u);
	lxx_wr32(lxx_gt.gpio, GPIO_DO0,
	    lxx_rd32(lxx_gt.gpio, GPIO_DO0) | GPIO_RESET_BIT);
	lxx_msleep(100u);
}

static bool
lxx_gt_dev_confirm(void)
{
	uint8_t aa[4] = { 0xaa, 0xaa, 0xaa, 0xaa };
	uint8_t rx[8];
	int i, tries;

	for (tries = 0; tries < 3; tries++) {
		if (lxx_gt_write(LXX_REG_CONFIRM, aa, 4u) == 0 &&
		    lxx_gt_write(LXX_REG_CONFIRM + 4u, aa, 4u) == 0 &&
		    lxx_gt_read(LXX_REG_CONFIRM, rx, 8u) == 0) {
			bool ok = true;
			for (i = 0; i < 8; i++) {
				if (rx[i] != 0xaa) {
					ok = false;
					break;
				}
			}
			if (ok) {
				return true;
			}
		}
		lxx_msleep(5u);
	}
	return false;
}

static bool
lxx_gt_version_ok(void)
{
	uint8_t v[28];
	uint32_t sum = 0, nz = 0;
	int i;

	if (lxx_gt_read(LXX_REG_VERSION, v, 28u) != 0) {
		return false;
	}
	for (i = 0; i < 26; i++) {
		sum += v[i];
		nz |= v[i];
	}
	if (!nz) {
		return false;
	}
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

	for (i = 0; i < 6; i++) {
		sum += d[i];
		nz |= d[i];
	}
	if (!nz) {
		return false;
	}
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

	if (lxx_gt_read(LXX_REG_TOUCH, d, 8u) != 0) {
		return -1;
	}
	if (!(d[0] & 0x80u) || !lxx_gt_head_ok(d)) {
		return 0;
	}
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
	if (lxx_gt_read(LXX_REG_TOUCH + 8u, d + 8, n * 8u + 2u) != 0) {
		return -1;
	}
	for (i = 0; i < (int)(n * 8u); i++) {
		sum += d[8 + i];
	}
	if ((sum & 0xffffu) !=
	    (uint32_t)(d[8 + n * 8u] | (d[9 + n * 8u] << 8))) {
		(void)lxx_gt_write(LXX_REG_TOUCH, &zero, 1u);
		return 0;
	}

	for (i = 0; i < (int)n; i++) {
		const uint8_t *p = &d[8 + i * 8];
		int id = (p[0] >> 4) & 0x0f;
		int x = (int)(((uint32_t)p[2] | ((uint32_t)p[3] << 8)) / 8u);
		int y = (int)(((uint32_t)p[4] | ((uint32_t)p[5] << 8)) / 8u);

		if (id >= LXX_GT_MAX_FINGERS) {
			continue;
		}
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
	uint32_t bad = 0;
	(void)arg;
	(void)wr;

	lxx_i2c_reset();
	if (!lxx_gt_dev_confirm()) {
		printf("LXX504 GT: initial dev_confirm failed; pulsing GPIO15 reset\n");
		lxx_gt_reset_pin();
		if (!lxx_gt_dev_confirm()) {
			printf("LXX504 GT: i2c0@11e00000 0x5d no ACK; exiting\n");
			return;
		}
	}
	if (!lxx_gt_version_ok()) {
		printf("LXX504 GT: BERLIN version check failed; exiting\n");
		return;
	}
	printf("LXX504 GT: GT9916 ready on i2c0 0x5d (1080x2400, /8 scale)\n");

	for (;;) {
		int rc = lxx_gt_poll_once();
		if (rc < 0) {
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
	thread_deallocate(th);
}
#endif /* ARM64_BOARD_CONFIG_SWEET */
