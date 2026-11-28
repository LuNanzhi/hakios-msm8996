/*
 * fbdiag for the msm8996, ramoops edition: write the log into Android's ramoops console
 * zone (0x92920000 on this phone's LineageOS), arm the APPS watchdog, and let the reset
 * bring LineageOS back. The log then shows up as /sys/fs/pstore/console-ramoops-0.
 *
 * Nothing is written to the phone's storage; nothing touches the panel (the framebuffer
 * write hangs with the MMU off). The ramoops zone is the debug channel that needs no UART.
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
	*(volatile uint32_t *)WDOG_BARK = 0x8000;
	*(volatile uint32_t *)WDOG_BITE = 0x8000;
	*(volatile uint32_t *)WDOG_RESET = 1;
	*(volatile uint32_t *)WDOG_CTL = (*(volatile uint32_t *)WDOG_CTL) | 1u;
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

	for (;;) {
		__asm__ volatile("wfe");
	}
}
