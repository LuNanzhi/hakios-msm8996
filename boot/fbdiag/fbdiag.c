/*
 * fbdiag for the msm8996, ramoops edition: write the log into Android's ramoops console
 * zone (0x92920000 on this phone's LineageOS), arm the APPS watchdog, and let the reset
 * bring LineageOS back. The log then shows up as /sys/fs/pstore/console-ramoops-0.
 *
 * Snapshot the display clocks, power domain and DSI0 state left by aboot.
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
#define GCC_MMSS_NOC_CFG_AHB_CBCR 0x00309008u
#define MMCC_BASE                0x008c0000u
#define MMCC_MDSS_GDSCR          0x2304u
#define MMCC_MDSS_AHB_CBCR       0x2308u
#define MMCC_MDSS_AXI_CBCR       0x2310u
#define MMCC_MDSS_PCLK0_CBCR     0x2314u
#define MMCC_MDSS_MDP_CBCR       0x231cu
#define MMCC_MDSS_BYTE0_CBCR     0x233cu
#define MMCC_MDSS_ESC0_CBCR      0x2344u
#define MMCC_MMAGIC_MDSS_GDSCR   0x247cu
#define MMCC_MMAGIC_MDSS_HW_CTRL 0x2480u
#define CBCR_ENABLE              (1u << 0)
#define CBCR_OFF                 (1u << 31)
#define GDSC_POWER_ON            (1u << 31)

#define DSI0_BASE                0x00994000u
#define DSI_HW_VERSION           0x000u
/* On 6G hardware the version register precedes the controller registers. */
#define DSI_CTRL                 0x004u
#define DSI_STATUS0              0x008u
#define DSI_TRIG_CTRL            0x084u
#define DSI_LANE_STATUS          0x0a8u
#define DSI_CLK_STATUS           0x120u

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

static uint32_t snapshot(const char *name, uintptr_t address)
{
	plog_puts("display: ");
	plog_puts(name);
	plog_puts(" @");
	plog_hex(address, 8);
	plog_puts(" = ");
	uint32_t value = *(const volatile uint32_t *)address;
	plog_hex(value, 8);
	plog_putc('\n');
	return value;
}

static void probe_display(void)
{
	uint32_t gcc = snapshot("GCC MMSS NOC CFG AHB", GCC_MMSS_NOC_CFG_AHB_CBCR);
	if (!(gcc & CBCR_ENABLE)) {
		plog_puts("display: upstream clock disabled; skipping MMCC and DSI0\n");
		return;
	}

	snapshot("MMCC MMAGIC MDSS GDSCR", MMCC_BASE + MMCC_MMAGIC_MDSS_GDSCR);
	snapshot("MMCC MMAGIC MDSS HW CTRL", MMCC_BASE + MMCC_MMAGIC_MDSS_HW_CTRL);
	uint32_t gdsc = snapshot("MMCC MDSS GDSCR", MMCC_BASE + MMCC_MDSS_GDSCR);
	uint32_t ahb = snapshot("MMCC MDSS AHB", MMCC_BASE + MMCC_MDSS_AHB_CBCR);
	snapshot("MMCC MDSS AXI", MMCC_BASE + MMCC_MDSS_AXI_CBCR);
	snapshot("MMCC MDSS PCLK0", MMCC_BASE + MMCC_MDSS_PCLK0_CBCR);
	snapshot("MMCC MDSS MDP", MMCC_BASE + MMCC_MDSS_MDP_CBCR);
	snapshot("MMCC MDSS BYTE0", MMCC_BASE + MMCC_MDSS_BYTE0_CBCR);
	snapshot("MMCC MDSS ESC0", MMCC_BASE + MMCC_MDSS_ESC0_CBCR);
	if (!(gdsc & GDSC_POWER_ON) || (ahb & CBCR_OFF)) {
		plog_puts("display: MDSS power or AHB clock off; skipping DSI0\n");
		return;
	}
	snapshot("DSI0 HW VERSION", DSI0_BASE + DSI_HW_VERSION);
	snapshot("DSI0 CTRL", DSI0_BASE + DSI_CTRL);
	snapshot("DSI0 STATUS0", DSI0_BASE + DSI_STATUS0);
	snapshot("DSI0 TRIG CTRL", DSI0_BASE + DSI_TRIG_CTRL);
	snapshot("DSI0 LANE STATUS", DSI0_BASE + DSI_LANE_STATUS);
	snapshot("DSI0 CLK STATUS", DSI0_BASE + DSI_CLK_STATUS);
	plog_puts("display: snapshot complete\n");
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
	probe_display();

	for (;;) {
		__asm__ volatile("wfe");
	}
}
