/*
 * qcomloader, stages A and B1:
 *   A  - read aboot's device tree, build XNU's boot_args
 *   B1 - the Apple device tree writer (from the UEFI loader's devicetree.c) and a minimal tree:
 *        the root with its identity-shaped properties, and /chosen with darwin-board, so XNU
 *        can find the board's row. The identity (IPSW) and the platform nodes (cpus, arm-io/gic)
 *        are the later stages.
 *
 * Everything is reported through the ramoops console (0x92920000); the watchdog reset brings
 * LineageOS back and the log reads out of /sys/fs/pstore/console-ramoops-0.
 *
 * Entry: aboot hands off in EL1, x0 = its device tree (0x82800000 on this phone).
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

#define ABOOT_DTB 0x82800000u

/* the Apple device tree this loader builds */
static uint8_t dt_buf[64 * 1024];

/* XNU's boot_args (xnu.h of the UEFI loader) */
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

/* ---- bare-metal string/memory helpers (no libc; the compiler may lower its own copies and
 * fills to memcpy/memset, so those names are defined here) ---- */
void *memcpy(void *dest, const void *src, unsigned long n)
{
	volatile uint8_t *d = (volatile uint8_t *)dest;
	const uint8_t *s = (const uint8_t *)src;

	while (n--) {
		*d++ = *s++;
	}
	return dest;
}

void *memset(void *dest, int c, unsigned long n)
{
	volatile uint8_t *d = (volatile uint8_t *)dest;

	while (n--) {
		*d++ = (uint8_t)c;
	}
	return dest;
}

static uint32_t str_len(const char *s)
{
	uint32_t n = 0;

	while (s[n]) {
		n++;
	}
	return n;
}

static int str_eq(const char *a, const char *b)
{
	while (*a && *a == *b) {
		a++;
		b++;
	}
	return *a == *b;
}

/* ---- the ramoops console: the log channel ---- */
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

/* ---- Apple device tree writer (the UEFI loader's devicetree.c, bare-metal) ----
 * node := u32 nProperties, u32 nChildren, props[], children[]
 * prop := char name[32], u32 length, value padded to 4 bytes
 */
struct dt_writer {
	uint8_t *base, *cur;
	uint8_t *end;
	uint32_t *counts[16];
	int depth;
	int overflow;
};

static uint32_t dt_spare[2];

static int dt_room(struct dt_writer *w, uint64_t n)
{
	if (!w->overflow && w->end != 0 && (uint64_t)(w->end - w->cur) < n) {
		w->overflow = 1;
	}
	return !w->overflow;
}

static void dt_prop(struct dt_writer *w, const char *name, const void *data, uint32_t len)
{
	if (!dt_room(w, 36 + (((uint64_t)len + 3) & ~3ULL))) {
		return;
	}
	memset(w->cur, 0, 32);
	memcpy(w->cur, name, str_len(name));
	*(uint32_t *)(w->cur + 32) = len;
	memset(w->cur + 36, 0, (len + 3) & ~3u);
	memcpy(w->cur + 36, data, len);
	w->cur += 36 + ((len + 3) & ~3u);
	w->counts[w->depth - 1][0]++;
}

static void dt_prop_str(struct dt_writer *w, const char *name, const char *value)
{
	dt_prop(w, name, value, str_len(value) + 1);
}

static void dt_prop_u32(struct dt_writer *w, const char *name, uint32_t value)
{
	dt_prop(w, name, &value, sizeof(value));
}

static void dt_prop_u64(struct dt_writer *w, const char *name, uint64_t value)
{
	dt_prop(w, name, &value, sizeof(value));
}

/* a string in a field of fixed size, the rest zeros */
static void dt_prop_padded(struct dt_writer *w, const char *name, const char *value, uint32_t size)
{
	uint8_t field[64];

	memset(field, 0, sizeof(field));
	memcpy(field, value, str_len(value));
	dt_prop(w, name, field, size);
}

static void dt_begin(struct dt_writer *w, const char *name)
{
	if (w->depth > 0) {
		w->counts[w->depth - 1][1]++;
	}
	if (!dt_room(w, 8)) {
		w->counts[w->depth++] = dt_spare;
		return;
	}
	w->counts[w->depth++] = (uint32_t *)w->cur;
	memset(w->cur, 0, 8);
	w->cur += 8;
	dt_prop_str(w, "name", name);
}

static void dt_end(struct dt_writer *w)
{
	w->depth--;
}

/* ---- watch / log helpers ---- */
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
	struct dt_writer w = { .base = dt_buf, .cur = dt_buf, .end = dt_buf + sizeof(dt_buf), .depth = 0 };
	const char *cmd = "debug=0x8 cpus=1";
	uint32_t dt_len;
	uint64_t mpidr, cntfrq;

	__asm__ volatile("mrs %0, mpidr_el1" : "=r"(mpidr));
	__asm__ volatile("mrs %0, cntfrq_el0" : "=r"(cntfrq));

	plog_reset();
	plog_puts("qcomloader stage A+B1: aboot dtb, boot_args, the Apple device tree\n");

	/* --- stage A: aboot's device tree and boot_args --- */
	plog_puts("fdt: magic=");
	plog_hex(magic, 8);
	plog_puts(" size=");
	plog_hex(totalsize, 8);
	plog_putc('\n');

	for (uint32_t i = 0; i < sizeof(ba); i++) {
		p[i] = 0;
	}
	ba.revision = 2;
	ba.version = 2;
	ba.memSize = 0x80000000u;
	ba.memSizeActual = 0x80000000u;
	for (int i = 0; cmd[i] && i < BOOT_LINE_LENGTH - 1; i++) {
		ba.commandLine[i] = cmd[i];
	}

	/* --- stage B1: the Apple device tree --- */
	dt_begin(&w, "device-tree");
	/* the identity-shaped properties XNU's user space reads (fixed placeholders until the IPSW
	 * identity comes in a later stage): model and compatible as the iPhone 10,2 (iPhone 8 Plus,
	 * 1080x1920 like this panel) */
	dt_prop_str(&w, "model", "D201AP");
	dt_prop_str(&w, "compatible", "D201AP");
	dt_prop_str(&w, "target-type", "iPhone10,2");
	dt_prop_str(&w, "platform-name", "t8015");
	dt_prop_padded(&w, "serial-number", "F0F0000000000000", 32);
	dt_prop_padded(&w, "mlb-serial-number", "F0F0000000000000", 32);
	dt_prop_padded(&w, "model-number", "MQAC2", 32);
	dt_prop_padded(&w, "region-info", "LL/A", 32);
	dt_prop_padded(&w, "regulatory-model-number", "A1865", 32);
	dt_prop_u32(&w, "#address-cells", 2);
	dt_prop_u32(&w, "#size-cells", 2);

	dt_begin(&w, "chosen");
	dt_prop_u64(&w, "dram-base", 0x80000000);
	dt_prop_u64(&w, "dram-size", 0x80000000);
	dt_prop_u32(&w, "debug-enabled", 1);
	dt_prop_str(&w, "psci-method", "smc");
	/* the key: the board's row in the kernel's table */
	dt_prop_str(&w, "darwin-board", "natrium");
	dt_begin(&w, "memory-map");
	dt_end(&w);
	dt_end(&w);

	/* --- stage B2: the platform nodes, msm8996 values from soc.dtsi --- */
	dt_begin(&w, "cpus");
	dt_begin(&w, "cpu0");
	dt_prop_str(&w, "device_type", "cpu");
	dt_prop_str(&w, "state", "running");
	dt_prop_u32(&w, "reg", (uint32_t)mpidr);
	dt_prop_u32(&w, "cpu-id", 0);
	dt_prop_u64(&w, "timebase-frequency", cntfrq);
	dt_prop_u64(&w, "fixed-frequency", cntfrq);
	dt_prop_u64(&w, "clock-frequency", 1800000000ULL);
	dt_prop_u64(&w, "bus-frequency", 100000000ULL);
	dt_prop_u64(&w, "memory-frequency", 100000000ULL);
	dt_prop_u64(&w, "peripheral-frequency", 24000000ULL);
	dt_end(&w);
	dt_end(&w);

	dt_begin(&w, "arm-io");
	dt_prop_str(&w, "device_type", "natrium");
	{
		uint64_t ranges[3] = { 0, 0x400000, 0x3fc00000 };
		dt_prop(&w, "ranges", ranges, sizeof(ranges));
	}
	dt_prop_u32(&w, "#address-cells", 2);
	dt_prop_u32(&w, "#size-cells", 2);
	dt_begin(&w, "gic");
	dt_prop_str(&w, "device_type", "interrupt-controller");
	dt_prop_str(&w, "compatible", "arm,gic-v3");
	{
		uint64_t gic_reg[4] = { 0x9bc0000 - 0x400000, 0x10000, 0x9c00000 - 0x400000, 0x100000 };
		dt_prop(&w, "reg", gic_reg, sizeof(gic_reg));
	}
	dt_prop_u64(&w, "redistributor-stride", 0x40000);
	dt_end(&w);
	dt_end(&w);

	dt_end(&w);

	dt_len = (uint32_t)(w.cur - w.base);

	/* the boot_args point XNU at the Apple tree */
	ba.deviceTreeP = (uint64_t)(uintptr_t)dt_buf;
	ba.deviceTreeLength = dt_len;

	/* --- report --- */
	plog_puts("apple dt: size=");
	plog_dec(dt_len);
	plog_puts(" overflow=");
	plog_dec((uint64_t)w.overflow);
	plog_puts(" depth_end=");
	plog_dec((uint64_t)w.depth);
	plog_putc('\n');
	plog_puts("ba: rev=");
	plog_dec(ba.revision);
	plog_puts(" ver=");
	plog_dec(ba.version);
	plog_puts(" dtP=");
	plog_hex(ba.deviceTreeP, 10);
	plog_puts(" dtLen=");
	plog_dec(ba.deviceTreeLength);
	plog_putc('\n');
	plog_puts("cmdline=");
	plog_puts(ba.commandLine);
	plog_putc('\n');
	plog_puts("ba_pa=");
	plog_hex((uint64_t)(uintptr_t)&ba, 10);
	plog_puts(" ba_size=");
	plog_dec(sizeof(ba));
	plog_putc('\n');

	/* a first taste of the tree's content: the root node's header and /chosen's darwin-board */
	plog_puts("dt root: nprops=");
	plog_dec(*(uint32_t *)(dt_buf + 0));
	plog_puts(" nchildren=");
	plog_dec(*(uint32_t *)(dt_buf + 4));
	plog_putc('\n');

	plog_puts("stage A+B1 done; arming the watchdog\n");
	arm_watchdog();

	for (;;) {
		__asm__ volatile("wfe");
	}
}
