/*
 * fbdiag for the msm8996, ramoops edition: write the log into Android's ramoops console
 * zone (0x92920000 on this phone's LineageOS), arm the APPS watchdog, and let the reset
 * bring LineageOS back. The log then shows up as /sys/fs/pstore/console-ramoops-0.
 *
 * Test the continuous-splash DRAM buffer without reprogramming MDSS or DSI.
 *
 * Zone layout (Linux's persistent_ram / ramoops): a 12-byte header (sig "DBGC", start, size)
 * followed by a ring of data. Identical to mtk-helio's plog_* (loader/mtkdbg.h).
 */
#include <stdint.h>

#define RAMOOPS_CONSOLE      0x92920000u   /* mem_address + records (0x92900000 + 0x20000) */
#define RAMOOPS_CONSOLE_SIZE 0x80000u      /* console_size, from /sys/module/ramoops/parameters */
#define RAMOOPS_SIG          0x43474244u   /* "DBGC", PERSISTENT_RAM_SIG */

#define APSS_WDOG_BASE  0x9830000u
#define WDOG_CTL        (APSS_WDOG_BASE + 0x08)
#define WDOG_RESET      (APSS_WDOG_BASE + 0x04)
#define WDOG_BARK       (APSS_WDOG_BASE + 0x10)
#define WDOG_BITE       (APSS_WDOG_BASE + 0x14)
#define SPLASH_BASE     0x83401000u  /* cont_splash_mem, after the DFPS data page */
#define SPLASH_BAND     (1080u * 480u * 3u)
#define SPLASH_BANDS    4u

struct ramoops_hdr {
	uint32_t sig;
	uint32_t start;   /* next write position */
	uint32_t size;    /* bytes written so far */
};

#define PLOG_HDR  ((volatile struct ramoops_hdr *)RAMOOPS_CONSOLE)
#define PLOG_DATA ((volatile char *)(RAMOOPS_CONSOLE + sizeof(struct ramoops_hdr)))
#define PLOG_CAP  (RAMOOPS_CONSOLE_SIZE - sizeof(struct ramoops_hdr))

static void plog_reset(void)
{
	PLOG_HDR->sig = RAMOOPS_SIG;
	PLOG_HDR->start = 0;
	PLOG_HDR->size = 0;
}

static void plog_putc(char c)
{
	uint32_t at = PLOG_HDR->start, size = PLOG_HDR->size;

	if (PLOG_HDR->sig != RAMOOPS_SIG || at >= PLOG_CAP || size > PLOG_CAP) {
		plog_reset();
		at = size = 0;
	}
	PLOG_DATA[at] = c;
	if (++at == PLOG_CAP) {
		at = 0;
	}
	if (size < PLOG_CAP) {
		size++;
	}
	PLOG_HDR->start = at;
	PLOG_HDR->size = size;
}

static void plog_puts(const char *s)
{
	while (*s) {
		plog_putc(*s++);
	}
}

static void plog_hex(uint64_t v, int digits)
{
	static const char hex[] = "0123456789abcdef";

	for (int i = (digits - 1) * 4; i >= 0; i -= 4) {
		plog_putc(hex[(v >> i) & 0xf]);
	}
}

static void arm_watchdog(void)
{
	*(volatile uint32_t *)WDOG_BARK = 0x40000;
	*(volatile uint32_t *)WDOG_BITE = 0x40000;
	*(volatile uint32_t *)WDOG_RESET = 1;
	*(volatile uint32_t *)WDOG_CTL = (*(volatile uint32_t *)WDOG_CTL) | 1u;
}

void fbdiag_fault(uint64_t vector)
{
	uint64_t el, esr, far;

	__asm__ volatile("mrs %0, CurrentEL" : "=r"(el));
	if (el == 8) {
		__asm__ volatile("mrs %0, esr_el2; mrs %1, far_el2" : "=r"(esr), "=r"(far));
	} else {
		__asm__ volatile("mrs %0, esr_el1; mrs %1, far_el1" : "=r"(esr), "=r"(far));
	}
	plog_puts("fbdiag: fault vector=");
	plog_hex(vector, 3);
	plog_puts(" esr=");
	plog_hex(esr, 8);
	plog_puts(" far=");
	plog_hex(far, 16);
	plog_putc('\n');
}

static void probe_splash(void)
{
	volatile uint32_t *splash = (volatile uint32_t *)(uintptr_t)SPLASH_BASE;
	const uint32_t words_per_band = SPLASH_BAND / sizeof(*splash);

	plog_puts("splash: reading 0x83401000\n");
	uint32_t initial = splash[0];
	plog_puts("splash: initial word=");
	plog_hex(initial, 8);
	plog_putc('\n');
	for (uint32_t band = 0; band < SPLASH_BANDS; band++) {
		uint32_t offset = band * words_per_band;
		uint32_t color = band % 2 ? 0 : UINT32_MAX;

		plog_puts("splash: writing band ");
		plog_hex(band, 1);
		plog_putc('\n');
		for (uint32_t i = 0; i < words_per_band; i++) {
			splash[offset + i] = color;
		}
		__asm__ volatile("dsb sy" ::: "memory");
		if (splash[offset] != color || splash[offset + words_per_band - 1] != color) {
			plog_puts("splash: readback mismatch\n");
			return;
		}
	}
	plog_puts("splash: all bands written and read back\n");
}

void fbdiag_main(uint64_t dtb)
{
	uint64_t el, mpidr, cntfrq;

	plog_reset();
	plog_puts("HAKIOS fbdiag: natrium, the code runs\n");

	plog_puts("dtb=");
	plog_hex(dtb, 10);
	plog_putc('\n');

	__asm__ volatile("mrs %0, CurrentEL" : "=r"(el));
	__asm__ volatile("mrs %0, mpidr_el1" : "=r"(mpidr));
	__asm__ volatile("mrs %0, cntfrq_el0" : "=r"(cntfrq));

	plog_puts("el=");
	plog_hex((el >> 2) & 3, 1);
	plog_puts(" mpidr=");
	plog_hex(mpidr, 8);
	plog_puts(" cntfrq=");
	plog_hex(cntfrq, 8);
	plog_puts("\n");

	plog_puts("arming the watchdog; read /sys/fs/pstore/console-ramoops-0 after the reboot\n");

	arm_watchdog();
	__asm__ volatile("dsb sy" ::: "memory");
	probe_splash();

	for (;;) {
		__asm__ volatile("wfe");
	}
}
