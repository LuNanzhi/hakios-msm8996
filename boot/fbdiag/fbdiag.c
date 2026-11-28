/*
 * fbdiag for the msm8996: does code aboot boots run, and is the framebuffer it left writable?
 * Painted on the panel through MIPI_FB_ADDR, nothing read from or written to the storage.
 *
 * The picture is the report:
 *   whole panel green        the code ran and the framebuffer is writable
 *   red / green / blue / white bars   each write (and the 32 bpp pixel layout) works
 *   the boot row at the top  EL, MPIDR and CNTFRQ, one digit per strip
 *   red on any exception     the fault handler took over
 *
 * The panel is 1080x1920; the aboot framebuffer is 32 bits a pixel. If the bars' colours are
 * swapped or dark, it is the pixel order (RGBX vs BGRX) or an alpha/byte-order mismatch: note it
 * and correct FB_BPP_ORDER below. Text and UART come in a later phase; this phase proves the
 * hand-over and the display, which is all a first run needs to prove.
 */
#include <stdint.h>

#define FB_BASE    0x83400000u
#define FB_W       1080u
#define FB_H       1920u
/* 1: the pixel word is 0xAARRGGBB little-endian (RGBX). 0: 0xAABBGGRR (BGRX). */
#define FB_BPP_ORDER 1

static inline uint32_t px(uint8_t r, uint8_t g, uint8_t b)
{
	if (FB_BPP_ORDER) {
		return 0xff000000u | ((uint32_t)r << 16) | ((uint32_t)g << 8) | b;
	}
	return 0xff000000u | ((uint32_t)b << 16) | ((uint32_t)g << 8) | r;
}

static volatile uint32_t *at(uint32_t x, uint32_t y)
{
	return (volatile uint32_t *)(uintptr_t)(FB_BASE + (uintptr_t)(y * FB_W + x) * 4u);
}

static void rect(uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t c)
{
	for (uint32_t yy = y; yy < y + h && yy < FB_H; yy++) {
		for (uint32_t xx = x; xx < x + w && xx < FB_W; xx++) {
			*at(xx, yy) = c;
		}
	}
}

static uint64_t read_el(void)
{
	uint64_t v;
	__asm__ volatile("mrs %0, CurrentEL" : "=r"(v));
	return (v >> 2) & 3;
}

static uint64_t read_mpidr(void)
{
	uint64_t v;
	__asm__ volatile("mrs %0, mpidr_el1" : "=r"(v));
	return v;
}

static uint64_t read_cntfrq(void)
{
	uint64_t v;
	__asm__ volatile("mrs %0, cntfrq_el0" : "=r"(v));
	return v;
}

void arm_watchdog(void);

/* One digit 0-15 as a strip of 8x16 blocks across the boot row. */
static void digit_strip(uint32_t column, uint32_t value)
{
	uint32_t on = px(255, 255, 255), off = px(32, 32, 32);

	for (uint32_t bit = 0; bit < 4; bit++) {
		uint32_t x = column * 20 + bit * 4;
		rect(x, 8, 4, 16, (value >> bit) & 1 ? on : off);
	}
}

/* value as up to 8 hex digits, MSB first, one strip each. */
static void hex_row(uint64_t value)
{
	for (uint32_t i = 0; i < 8; i++) {
		digit_strip(i, (uint32_t)((value >> (4 * (7 - i))) & 0xf));
	}
}

void fbdiag_main(uint64_t dtb)
{
	(void)dtb;

	/* The whole panel green first: the code ran. */
	rect(0, 0, FB_W, FB_H, px(0x00, 0xcc, 0x00));

	/* Colour bars: red, green, blue, white, black. Each proves a write. */
	uint32_t band = FB_H / 6;
	rect(0, 0 * band, FB_W, band, px(0xff, 0x00, 0x00));
	rect(0, 1 * band, FB_W, band, px(0x00, 0xff, 0x00));
	rect(0, 2 * band, FB_W, band, px(0x00, 0x00, 0xff));
	rect(0, 3 * band, FB_W, band, px(0xff, 0xff, 0xff));
	rect(0, 4 * band, FB_W, band, px(0x00, 0x00, 0x00));

	/* The boot row: EL (1 digit), MPIDR (4), CNTFRQ (8), most significant first. */
	rect(0, 5 * band, FB_W, band, px(0x10, 0x10, 0x18));
	digit_strip(0, (uint32_t)read_el());
	for (uint32_t i = 0; i < 4; i++) {
		digit_strip(2 + i, (uint32_t)((read_mpidr() >> (4 * (3 - i))) & 0xf));
	}
	for (uint32_t i = 0; i < 8; i++) {
		digit_strip(7 + i, (uint32_t)((read_cntfrq() >> (4 * (7 - i))) & 0xf));
	}

	arm_watchdog();

	for (;;) {
		__asm__ volatile("wfe");
	}
}

/*
 * The watchdog arm, run after the picture is painted: if this code executes at all, the phone
 * resets itself a few seconds later — the "the code ran" signal even when the panel shows
 * nothing (aboot may not have left the display scanning the framebuffer). A reset a few seconds
 * after `fastboot boot`, with no button press, means fbdiag ran.
 */
#define APSS_WDOG_BASE  0x9830000u
#define WDOG_CTL        (APSS_WDOG_BASE + 0x08)
#define WDOG_RESET      (APSS_WDOG_BASE + 0x04)
#define WDOG_BARK       (APSS_WDOG_BASE + 0x10)
#define WDOG_BITE       (APSS_WDOG_BASE + 0x14)

void arm_watchdog(void)
{
	*(volatile uint32_t *)WDOG_BARK = 0x8000;
	*(volatile uint32_t *)WDOG_BITE = 0x8000;
	*(volatile uint32_t *)WDOG_RESET = 1;
	*(volatile uint32_t *)WDOG_CTL = (*(volatile uint32_t *)WDOG_CTL) | 1u;
}
