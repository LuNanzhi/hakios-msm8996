/*
 * qcomloader, stage A: can the bare-metal environment read aboot's device tree and build
 * XNU's boot_args? Proven through the ramoops log channel, not the panel.
 *
 * Entry: aboot hands the kernel off through scm_elexec_call in EL1, x0 = its device tree
 * (0x82800000 on this phone, from the earlier probe). This stage only reports: the FDT header,
 * the boot_args the UEFI loader would fill (xnu.h), and where the structure sits. A later
 * stage builds the Apple device tree, loads the XNU payload and hands off.
 */
#include <stdint.h>

#define RAMOOPS_CONSOLE      0x92920000u
#define RAMOOPS_CONSOLE_SIZE 0x80000u
#define RAMOOPS_SIG          0x43474244u   /* "DBGC", PERSISTENT_RAM_SIG */

#define APSS_WDOG_BASE  0x9830000u
#define WDOG_CTL        (APSS_WDOG_BASE + 0x08)
#define WDOG_RESET      (APSS_WDOG_BASE + 0x04)
#define WDOG_BARK       (APSS_WDOG_BASE + 0x10)
#define WDOG_BITE       (APSS_WDOG_BASE + 0x14)

/* aboot's device tree (x0 on entry; the phone log said dtb=0x82800000) */
#define ABOOT_DTB 0x82800000u

/* XNU's boot_args, as pexpert/arm64/boot.h has it after kernel/patches/0002 (608, not 1024) */
struct boot_video {
	uint64_t v_baseAddr, v_display, v_rowBytes, v_width, v_height, v_depth;
};
#define BOOT_LINE_LENGTH 608
struct boot_args {
	uint16_t revision;
	uint16_t version;
	uint64_t virtBase;
	uint64_t physBase;
	uint64_t memSize;
	uint64_t topOfKernelData;
	struct boot_video video;
	uint32_t machineType;
	uint64_t deviceTreeP;
	uint32_t deviceTreeLength;
	char commandLine[BOOT_LINE_LENGTH];
	uint64_t bootFlags;
	uint64_t memSizeActual;
};

/* ---- the ramoops console: the log channel (persistent_ram layout) ---- */
struct ramoops_hdr {
	uint32_t sig;
	uint32_t start;
	uint32_t size;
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

static void plog_dec(uint64_t v)
{
	char buf[21];
	int n = 0;

	do {
		buf[n++] = (char)('0' + v % 10);
		v /= 10;
	} while (v);
	while (n) {
		plog_putc(buf[--n]);
	}
}

static void arm_watchdog(void)
{
	*(volatile uint32_t *)WDOG_BARK = 0x8000;
	*(volatile uint32_t *)WDOG_BITE = 0x8000;
	*(volatile uint32_t *)WDOG_RESET = 1;
	*(volatile uint32_t *)WDOG_CTL = (*(volatile uint32_t *)WDOG_CTL) | 1u;
}

void qcomloader_main(uint64_t dtb)
{
	volatile uint32_t *fdt = (volatile uint32_t *)ABOOT_DTB;
	uint32_t magic = fdt[0], totalsize = fdt[1];
	static struct boot_args ba;
	char *p = (char *)&ba;
	const char *cmd = "debug=0x8 cpus=1";

	plog_reset();
	plog_puts("qcomloader stage A: aboot dtb and boot_args\n");

	/* 1. aboot's device tree: the FDT header (magic 0xd00dfeed, total size) */
	plog_puts("fdt: magic=");
	plog_hex(magic, 8);
	plog_puts(" size=");
	plog_hex(totalsize, 8);
	plog_putc('\n');

	/* 2. the boot_args the UEFI loader fills (revision 2, version 2) */
	for (uint32_t i = 0; i < sizeof(ba); i++) {
		p[i] = 0;
	}
	ba.revision = 2;
	ba.version = 2;
	ba.deviceTreeP = (dtb != 0) ? dtb : ABOOT_DTB;
	ba.deviceTreeLength = totalsize;
	ba.memSize = 0x80000000u;
	ba.memSizeActual = 0x80000000u;
	for (int i = 0; cmd[i] && i < BOOT_LINE_LENGTH - 1; i++) {
		ba.commandLine[i] = cmd[i];
	}

	plog_puts("ba: rev=");
	plog_dec(ba.revision);
	plog_puts(" ver=");
	plog_dec(ba.version);
	plog_puts(" dtP=");
	plog_hex(ba.deviceTreeP, 10);
	plog_puts(" dtLen=");
	plog_dec(ba.deviceTreeLength);
	plog_puts("\ncmdline=");
	plog_puts(ba.commandLine);
	plog_putc('\n');

	/* 3. where the structure sits, so the next stage can put it where XNU looks */
	plog_puts("ba_pa=");
	plog_hex((uint64_t)(uintptr_t)&ba, 10);
	plog_puts(" ba_size=");
	plog_dec(sizeof(ba));
	plog_putc('\n');

	plog_puts("stage A done; arming the watchdog\n");
	arm_watchdog();

	for (;;) {
		__asm__ volatile("wfe");
	}
}
