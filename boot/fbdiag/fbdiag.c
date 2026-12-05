/*
 * fbdiag for the msm8996, ramoops edition: write the log into Android's ramoops console
 * zone (0x92920000 on this phone's LineageOS), arm the APPS watchdog, and let the reset
 * bring LineageOS back. The log then shows up as /sys/fs/pstore/console-ramoops-0.
 *
 * Test whether the command-mode display pipeline left by aboot can refresh.
 *
 * Zone layout (Linux's persistent_ram / ramoops): a 12-byte header (sig "DBGC", start, size)
 * followed by a ring of data. Identical to mtk-helio's plog_* (loader/mtkdbg.h).
 */
#include <stdint.h>
#include <stdbool.h>

#define RAMOOPS_CONSOLE      0x92920000u   /* mem_address + records (0x92900000 + 0x20000) */
#define RAMOOPS_CONSOLE_SIZE 0x80000u      /* console_size, from /sys/module/ramoops/parameters */
#define RAMOOPS_SIG          0x43474244u   /* "DBGC", PERSISTENT_RAM_SIG */

#define APSS_WDOG_BASE  0x9830000u
#define WDOG_CTL        (APSS_WDOG_BASE + 0x08)
#define WDOG_RESET      (APSS_WDOG_BASE + 0x04)
#define WDOG_BARK       (APSS_WDOG_BASE + 0x10)
#define WDOG_BITE       (APSS_WDOG_BASE + 0x14)
#define WDOG_PROBE_TICKS 0x40000u
#define WDOG_VIEW_TICKS  0xf0000u  /* about 30 seconds at 32768 Hz */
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
#define DSI_INTR_CTRL            0x110u
#define DSI_CMD_MDP_DONE         (1u << 8)

#define MDP_BASE                 0x00901000u
#define MDP_HW_VERSION           0x000u
#define MDP_DISP_INTF_SEL        0x004u
#define MDP_SPLIT_DISPLAY        0x2f4u
#define MDP_CTL_OP               0x014u
#define MDP_CTL_START            0x01cu
#define MDP_CTL_CMD_DSI0         ((1u << 17) | (2u << 4))
/* CTL OP: writeback mode, interface, command mode, 3D packing enable and format. */
#define MDP_CTL_ROUTE_MASK       (0x0fu | (7u << 4) | (1u << 17) | (7u << 19))
#define MDP_PIPE_SRC_IMG_SIZE    0x004u
#define MDP_PIPE_SRC_XY          0x008u
#define MDP_PIPE_SRC0_ADDR       0x014u
#define MDP_PIPE_SRC_STRIDE_A    0x024u
#define MDP_PIPE_SRC_FORMAT      0x030u
#define MDP_PIPE_SRC_OP_MODE     0x038u
#define SPLASH_BASE              0x83401000u
#define SPLASH_WIDTH             1080u
#define SPLASH_HEIGHT            1920u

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

static void arm_watchdog(uint32_t ticks)
{
	*(volatile uint32_t *)WDOG_BARK = ticks;
	*(volatile uint32_t *)WDOG_BITE = ticks;
	*(volatile uint32_t *)WDOG_RESET = 1;
	*(volatile uint32_t *)WDOG_CTL = (*(volatile uint32_t *)WDOG_CTL) | 1u;
	__asm__ volatile("dsb sy" ::: "memory");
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

static uintptr_t find_display_ctl(void)
{
	uintptr_t found = 0;

	for (uintptr_t ctl = MDP_BASE + 0x1000; ctl <= MDP_BASE + 0x1800; ctl += 0x200) {
		uint32_t op = snapshot("MDP CTL OP", ctl + MDP_CTL_OP);

		if ((op & MDP_CTL_ROUTE_MASK) == MDP_CTL_CMD_DSI0) {
			if (found) {
				return 0;
			}
			found = ctl;
		}
	}
	return found;
}

static uintptr_t find_source_pipe(uintptr_t ctl)
{
	static const uint8_t layer_reg[] = {0x00, 0x04, 0x08, 0x0c, 0x10, 0x24};
	static const struct {
		uint8_t shift;
		uint32_t offset;
	} pipes[] = {
		{0, 0x04000}, {3, 0x06000}, {6, 0x08000}, {26, 0x0a000},
		{9, 0x14000}, {12, 0x16000}, {15, 0x18000}, {29, 0x1a000},
		{18, 0x24000}, {21, 0x26000},
	};
	uintptr_t found = 0;

	for (unsigned int lm = 0; lm < sizeof(layer_reg); lm++) {
		uint32_t layer = snapshot("MDP CTL LAYER", ctl + layer_reg[lm]);
		uint32_t ext = snapshot("MDP CTL LAYER EXT", ctl + 0x40 + 4 * lm);

		/* An extended stage, cursor or second source is outside this probe. */
		if (ext || (layer & (1u << 25))) {
			return 0;
		}
		for (unsigned int i = 0; i < sizeof(pipes) / sizeof(pipes[0]); i++) {
			if ((layer >> pipes[i].shift) & 7u) {
				if (found) {
					return 0;
				}
				found = MDP_BASE + pipes[i].offset;
			}
		}
	}
	return found;
}

static uint32_t splash_stride(uintptr_t pipe)
{
	uint32_t addr = snapshot("MDP PIPE SRC0", pipe + MDP_PIPE_SRC0_ADDR);
	uint32_t size = snapshot("MDP PIPE SRC IMG SIZE", pipe + MDP_PIPE_SRC_IMG_SIZE);
	uint32_t xy = snapshot("MDP PIPE SRC XY", pipe + MDP_PIPE_SRC_XY);
	uint32_t stride = snapshot("MDP PIPE SRC STRIDE A", pipe + MDP_PIPE_SRC_STRIDE_A);
	uint32_t format = snapshot("MDP PIPE SRC FORMAT", pipe + MDP_PIPE_SRC_FORMAT);
	uint32_t mode = snapshot("MDP PIPE SRC OP MODE", pipe + MDP_PIPE_SRC_OP_MODE);
	uint32_t cpp = ((format >> 9) & 3u) + 1;

	if (addr != SPLASH_BASE || size != (SPLASH_HEIGHT << 16 | SPLASH_WIDTH) || xy ||
	    (format & (3u << 19)) || (mode & 1u) ||
	    (cpp != 3 && cpp != 4) || stride != SPLASH_WIDTH * cpp) {
		return 0;
	}
	return stride;
}

static void refresh_splash(uintptr_t ctl, uint32_t stride)
{
	volatile uint32_t *splash = (volatile uint32_t *)(uintptr_t)SPLASH_BASE;
	uint32_t words = stride * (SPLASH_HEIGHT / 4) / sizeof(*splash);
	uint32_t irq = snapshot("DSI0 INTR CTRL BEFORE", DSI0_BASE + DSI_INTR_CTRL);
	uint64_t start, now, freq;
	bool completed = false;

	for (uint32_t band = 0; band < 4; band++) {
		uint32_t color = band % 2 ? 0 : UINT32_MAX;
		for (uint32_t i = 0; i < words; i++) {
			splash[band * words + i] = color;
		}
	}
	__asm__ volatile("dsb sy" ::: "memory");
	plog_puts("display: writing MDP CTL START @");
	plog_hex(ctl + MDP_CTL_START, 8);
	plog_putc('\n');
	*(volatile uint32_t *)(ctl + MDP_CTL_START) = 1;
	__asm__ volatile("dsb sy" ::: "memory");
	__asm__ volatile("mrs %0, cntpct_el0; mrs %1, cntfrq_el0" : "=r"(start), "=r"(freq));
	do {
		uint32_t current = *(const volatile uint32_t *)(uintptr_t)(DSI0_BASE + DSI_INTR_CTRL);
		if ((current & ~irq) & DSI_CMD_MDP_DONE) {
			plog_puts("display: saw a new DSI0 command frame completion\n");
			completed = true;
			break;
		}
		__asm__ volatile("mrs %0, cntpct_el0" : "=r"(now));
	} while (now - start < freq / 10);
	snapshot("DSI0 INTR CTRL AFTER", DSI0_BASE + DSI_INTR_CTRL);
	snapshot("DSI0 STATUS0 AFTER", DSI0_BASE + DSI_STATUS0);
	if (completed) {
		arm_watchdog(WDOG_VIEW_TICKS);
		plog_puts("display: watchdog rearmed for the observation window\n");
	}
}

static void probe_refresh(void)
{
	uint32_t version = snapshot("MDP HW VERSION", MDP_BASE + MDP_HW_VERSION);
	uint32_t intf = snapshot("MDP DISP INTF SEL", MDP_BASE + MDP_DISP_INTF_SEL);
	uint32_t split = snapshot("MDP SPLIT DISPLAY", MDP_BASE + MDP_SPLIT_DISPLAY);
	if ((version >> 16) != 0x1007 || ((intf >> 8) & 0xffu) != 1 || split) {
		plog_puts("display: expected a single MSM8996 MDP5 interface routed to DSI0\n");
		return;
	}
	uintptr_t ctl = find_display_ctl();
	uintptr_t pipe = ctl ? find_source_pipe(ctl) : 0;
	uint32_t stride = pipe ? splash_stride(pipe) : 0;
	if (!stride) {
		plog_puts("display: could not confirm the active splash pipe; skipping refresh\n");
		return;
	}
	refresh_splash(ctl, stride);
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
	uint32_t mdp = snapshot("MMCC MDSS MDP", MMCC_BASE + MMCC_MDSS_MDP_CBCR);
	snapshot("MMCC MDSS BYTE0", MMCC_BASE + MMCC_MDSS_BYTE0_CBCR);
	snapshot("MMCC MDSS ESC0", MMCC_BASE + MMCC_MDSS_ESC0_CBCR);
	if (!(gdsc & GDSC_POWER_ON) || (ahb & CBCR_OFF)) {
		plog_puts("display: MDSS power or AHB clock off; skipping DSI0\n");
		return;
	}
	snapshot("DSI0 HW VERSION", DSI0_BASE + DSI_HW_VERSION);
	uint32_t dsi = snapshot("DSI0 CTRL", DSI0_BASE + DSI_CTRL);
	uint32_t status = snapshot("DSI0 STATUS0", DSI0_BASE + DSI_STATUS0);
	snapshot("DSI0 TRIG CTRL", DSI0_BASE + DSI_TRIG_CTRL);
	snapshot("DSI0 LANE STATUS", DSI0_BASE + DSI_LANE_STATUS);
	snapshot("DSI0 CLK STATUS", DSI0_BASE + DSI_CLK_STATUS);
	if ((mdp & CBCR_OFF) || (dsi & 7u) != 5 || status) {
		plog_puts("display: MDP clock off or DSI0 not idle in command mode; skipping refresh\n");
		return;
	}
	probe_refresh();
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

	arm_watchdog(WDOG_PROBE_TICKS);
	probe_display();

	for (;;) {
		__asm__ volatile("wfe");
	}
}
