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

/* the payload ("XNUP", mkpayload.py) and the XNU Mach-O (payload.c) */
struct payload_header {
	uint32_t magic, size;
};
struct payload_entry {
	char name[16];
	uint32_t size, reserved;
};
#define PAYLOAD_MAGIC 0x50554E58u   /* "XNUP" */

struct mach_header_64 {
	uint32_t magic, cputype, cpusubtype, filetype, ncmds, sizeofcmds, flags, reserved;
};
struct load_command {
	uint32_t cmd, cmdsize;
};
struct segment_command_64 {
	uint32_t cmd, cmdsize;
	char segname[16];
	uint64_t vmaddr, vmsize, fileoff, filesize;
	uint32_t maxprot, initprot, nsects, flags;
};
#define MH_MAGIC_64   0xFEEDFACFu
#define LC_SEGMENT_64 0x19u
#define LC_UNIXTHREAD 0x5u

/* qcomloader is linked at 0x80080000; the payload sits 256 KiB in (past the loader) */
#define QCOMLOADER_BASE 0x80080000u
#define PAYLOAD_OFFSET  0x40000u

struct payload_info {
	const uint8_t *kernel;
	const uint8_t *ramdisk;
	uint32_t kernel_size;
	uint32_t ramdisk_size;
	uint32_t packed;
};

/* 1: stage D - load the XNU segments and jump to its entry. Off by default: the payload probe
 * (stage C) is what comes first; the workflow builds this with -DQCOMLOADER_BOOT_XNU=1 when asked. */
#ifndef QCOMLOADER_BOOT_XNU
#define QCOMLOADER_BOOT_XNU 0
#endif

/* the checkpoint XNU stops at and returns the log (see 0002-platform-arm64.patch):
 * 30 arm_init, 50 past the first kprintf, 0 none */
#ifndef QCOMLOADER_CHECKPOINT
#define QCOMLOADER_CHECKPOINT 50
#endif

#ifndef QCOMLOADER_CPU_LIMIT
#define QCOMLOADER_CPU_LIMIT 1
#endif
#if QCOMLOADER_CPU_LIMIT < 1 || QCOMLOADER_CPU_LIMIT > 4
#error "QCOMLOADER_CPU_LIMIT must be between 1 and 4"
#endif

#ifndef QCOMLOADER_NATRIUM_CONSOLE
#define QCOMLOADER_NATRIUM_CONSOLE 0
#endif

#ifndef QCOMLOADER_UFS_SURVEY
#define QCOMLOADER_UFS_SURVEY 0
#endif

#ifndef QCOMLOADER_UFS_GPT
#define QCOMLOADER_UFS_GPT 0
#endif
#ifdef QCOMLOADER_XNU_UFS
#define QCOMLOADER_XNU_UFS_ARGS " natrium_ufs_gpt=1 ool_port_array_enforced=0 launchd_unsecure_cache=1 exec_log=logd applog=1 applog_name=logd,notifyd,backboardd,SBRendererService natrium_trace_bootstrap_reply=1 natrium_notifyd_event_compat=1 exec_env=fsck_apfs:DYLD_INSERT_LIBRARIES=/usr/lib/natrium-prefs-hook.dylib;NATRIUM_HOOK_DELAY=40"
static const struct {
	char magic[8];
	uint32_t count, blocks;
	uint32_t extents[128][2];
} natrium_ufs_map = { .magic = "NATAPFS1" }, natrium_system_map = { .magic = "NATSYS01" };
#else
#define QCOMLOADER_XNU_UFS_ARGS ""
#endif

#if QCOMLOADER_NATRIUM_CONSOLE
/* 16 KiB-aligned shadow within the reserved splash region, beyond the live RGB888 buffer. */
#define NATRIUM_CONSOLE_PA 0x84000000u
#define NATRIUM_CONSOLE_WIDTH 1080u
#define NATRIUM_CONSOLE_HEIGHT 1920u
#endif

/* XNU's way back (osfmk/arm64/loader_return.c): qcomloader patches the XNULDRST slot in the
 * kernel image with this stub's address, a checkpoint number and the slide; XNU jumps here with
 * x0 = its log's physical address, x1 = length, x2 = reason. It writes the log into the ramoops
 * console and resets, so the log reads back out of /sys/fs/pstore/console-ramoops-0. */
void qcom_return_stub(void);
void qcom_return_c(uint64_t log_pa, uint64_t len, uint64_t reason);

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

static uint8_t *dt_prop(struct dt_writer *w, const char *name, const void *data, uint32_t len)
{
	if (!dt_room(w, 36 + (((uint64_t)len + 3) & ~3ULL))) {
		return 0;
	}
	uint8_t *value = w->cur + 36;
	memset(w->cur, 0, 32);
	memcpy(w->cur, name, str_len(name));
	*(uint32_t *)(w->cur + 32) = len;
	memset(value, 0, (len + 3) & ~3u);
	memcpy(value, data, len);
	w->cur += 36 + ((len + 3) & ~3u);
	w->counts[w->depth - 1][0]++;
	return value;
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

/* Match the in-memory CHRP bank built by the hakios UEFI loader's nvram.c. */
#define NVRAM_BANK_SIZE 0x2000u
#define NVRAM_APPLE_HEADER_SIZE 0x20u

static void nvram_chrp_header(uint8_t *header, uint8_t signature, uint32_t bytes,
	const char *name)
{
	uint16_t blocks = bytes / 16;
	uint16_t checksum = signature;

	header[0] = signature;
	header[2] = (uint8_t)blocks;
	header[3] = (uint8_t)(blocks >> 8);
	memcpy(header + 4, name, str_len(name));
	for (unsigned int i = 2; i < 16; i++) {
		checksum += header[i];
	}
	while (checksum > 0xff) {
		checksum = (checksum & 0xff) + (checksum >> 8);
	}
	header[1] = (uint8_t)checksum;
}

static void dt_add_nvram(struct dt_writer *w)
{
	static uint8_t image[NVRAM_BANK_SIZE];
	uint32_t lo = 1, hi = 0;
	const uint32_t generation = 1;

	memset(image, 0, sizeof(image));
	nvram_chrp_header(image, 0x5a, NVRAM_APPLE_HEADER_SIZE, "nvram");
	nvram_chrp_header(image + NVRAM_APPLE_HEADER_SIZE, 0x70,
		NVRAM_BANK_SIZE - NVRAM_APPLE_HEADER_SIZE, "common");

	/* The little-endian Adler-32 covers the generation field and the rest of the bank. */
	memcpy(image + 0x14, &generation, sizeof(generation));
	for (uint32_t i = 0x14; i < sizeof(image); i++) {
		lo = (lo + image[i]) % 65521;
		hi = (hi + lo) % 65521;
	}
	uint32_t adler = (hi << 16) | lo;
	memcpy(image + 0x10, &adler, sizeof(adler));

	dt_prop_u32(w, "nvram-bank-size", sizeof(image));
	dt_prop_u32(w, "nvram-bank-count", 1);
	dt_prop_u32(w, "nvram-current-bank", 0);
	dt_prop(w, "nvram-proxy-data", image, sizeof(image));
}

/* ---- watch / log helpers ---- */
static void arm_watchdog(void)
{
	*(volatile uint32_t *)WDOG_BARK = 0x8000;
	*(volatile uint32_t *)WDOG_BITE = 0x8000;
	*(volatile uint32_t *)WDOG_RESET = 1;
	*(volatile uint32_t *)WDOG_CTL = (*(volatile uint32_t *)WDOG_CTL) | 1u;
}

#if QCOMLOADER_CPU_LIMIT > 1
static int32_t psci_affinity_info(uint32_t mpidr)
{
	register uint64_t arg0 __asm__("x0") = 0xc4000004u; /* PSCI AFFINITY_INFO (SMC64) */
	register uint64_t arg1 __asm__("x1") = mpidr;
	register uint64_t arg2 __asm__("x2") = 0; /* Aff0: query the core, not its cluster. */
	register uint64_t arg3 __asm__("x3") = 0;

	__asm__ volatile("smc #0" : "+r"(arg0), "+r"(arg1), "+r"(arg2), "+r"(arg3)
	    : : "x4", "x5", "x6", "x7", "x8", "x9", "x10", "x11", "x12", "x13",
	    "x14", "x15", "x16", "x17", "cc", "memory");
	return (int32_t)arg0;
}
#endif

static unsigned int natrium_cpu_list(uint32_t cpu_ids[4], uint64_t boot_mpidr)
{
	unsigned int count = 1;
	/* XNU's reg values contain MPIDR Aff0/Aff1/Aff2, without the other bits. */
	cpu_ids[0] = boot_mpidr & 0xffffffu;

#if QCOMLOADER_CPU_LIMIT > 1
	/* Two clusters of two Kryo cores, in the order of platform/core-mpidrs. */
	static const uint32_t candidates[] = {0, 1, 0x100, 0x101};
	for (unsigned int i = 0; i < sizeof(candidates) / sizeof(candidates[0]) &&
	    count < QCOMLOADER_CPU_LIMIT; i++) {
		uint32_t candidate = candidates[i];
		if (candidate == cpu_ids[0]) {
			continue;
		}
		plog_puts("psci: AFFINITY_INFO MPIDR=0x");
		plog_hex(candidate, 6);
		plog_puts(" status=");
		int32_t state = psci_affinity_info(candidate);
		if (state < 0) {
			plog_putc('-');
		}
		plog_dec(state < 0 ? -(int64_t)state : state);
		plog_putc('\n');
		/* OFF or NOT_SUPPORTED, the same policy as the hakios UEFI loader. */
		if (state == 1 || state == -1) {
			cpu_ids[count++] = candidate;
		}
	}
#endif
	return count;
}

static void set_boot_command_line(struct boot_args *args, unsigned int cpu_count, const char *suffix)
{
	const char prefix[] = "debug=0x8 cpus=";
	char *dest = args->commandLine;
	uint32_t length = sizeof(prefix) - 1;

	memcpy(dest, prefix, length);
	dest[length++] = '0' + cpu_count;
	for (uint32_t i = 0; suffix[i] && length < BOOT_LINE_LENGTH - 1; i++) {
		dest[length++] = suffix[i];
	}
	dest[length] = 0;
}

/* The pinned kernel's RAM disk destination is unused until segment loading
 * finishes. Stage the uncompressed file there, never beyond the incoming disk. */
#define KERNEL_STAGE_PA 0x9758c000ULL
static int unpack_kernel(struct payload_info *info)
{
	const uint8_t *s = info->kernel, *end = s + info->kernel_size;
	uint32_t length, checksum;
	uint8_t *base = (uint8_t *)(uintptr_t)KERNEL_STAGE_PA, *out = base;
	if (info->kernel_size < 9 || !info->ramdisk) return 0;
	memcpy(&length, s, 4);
	memcpy(&checksum, s+4, 4);
	s += 8;
	if (length < sizeof(struct mach_header_64) || length > info->ramdisk_size ||
	    length > 0x1400000 || info->ramdisk_size > 0x2000000) return 0;
	uint8_t *limit = base + length;
	while (s < end) {
		unsigned token = *s++, literal = token >> 4, match = (token & 15) + 4;
		if (literal == 15) {
			unsigned extra;
			do {
				if (s == end || literal > length) return 0;
				extra = *s++;
				literal += extra;
			} while (extra == 255);
		}
		if (literal > (uintptr_t)(end-s) || literal > (uintptr_t)(limit-out)) return 0;
		memcpy(out, s, literal);
		out += literal;
		s += literal;
		if (s == end) break;
		if (end-s < 2) return 0;
		unsigned distance = s[0] | ((unsigned)s[1] << 8);
		s += 2;
		if (!distance || distance > (uintptr_t)(out-base)) return 0;
		if (match == 19) {
			unsigned extra;
			do {
				if (s == end || match > length) return 0;
				extra = *s++;
				match += extra;
			} while (extra == 255);
		}
		if (match > (uintptr_t)(limit-out)) return 0;
		const uint8_t *from = out-distance;
		while (match--) *out++ = *from++;
	}
	if (out != limit) return 0;
	uint32_t lo = 1, hi = 0;
	for (uint32_t i = 0; i < length; ++i) {
		lo = (lo + base[i]) % 65521;
		hi = (hi + lo) % 65521;
	}
	if (((hi << 16) | lo) != checksum) return 0;
	const struct mach_header_64 *mh = (const struct mach_header_64 *)base;
	if (mh->magic != MH_MAGIC_64 || mh->sizeofcmds > length-sizeof(*mh)) return 0;
	uint64_t pos = sizeof(*mh), high = 0;
	for (uint32_t i = 0; i < mh->ncmds; i++) {
		if (pos + sizeof(struct load_command) > sizeof(*mh)+mh->sizeofcmds) return 0;
		const struct load_command *lc = (const struct load_command *)(base+pos);
		if (lc->cmdsize < sizeof(*lc) || pos+lc->cmdsize > sizeof(*mh)+mh->sizeofcmds) return 0;
		if (lc->cmd == LC_SEGMENT_64) {
			if (lc->cmdsize < sizeof(struct segment_command_64)) return 0;
			const struct segment_command_64 *sg = (const struct segment_command_64 *)lc;
			if (sg->vmsize) {
				uint64_t pa = sg->vmaddr - 0xFFFFFFF004000000ULL + 0x93000000ULL;
				if (pa < 0x93000000ULL || pa >= KERNEL_STAGE_PA || sg->vmsize > KERNEL_STAGE_PA-pa ||
				    sg->filesize > sg->vmsize || sg->fileoff > length || sg->filesize > length-sg->fileoff) return 0;
				if (pa+sg->vmsize > high) high = pa+sg->vmsize;
			}
		}
		pos += lc->cmdsize;
	}
	if (((high+0x3fff) & ~0x3fffULL) != KERNEL_STAGE_PA) return 0;
	info->kernel = base;
	info->kernel_size = length;
	return 1;
}

static struct payload_info read_payload(const struct payload_header *header)
{
	struct payload_info info = {0};
	const uint8_t *data = (const uint8_t *)(header + 1);
	uint64_t room = ABOOT_DTB - (uintptr_t)data;

	if (header->magic != PAYLOAD_MAGIC || header->size > room) {
		return info;
	}
	const uint8_t *end = data + header->size;
	while ((uint64_t)(end - data) >= sizeof(struct payload_entry)) {
		const struct payload_entry *entry = (const struct payload_entry *)data;
		char name[sizeof(entry->name) + 1] = {0};
		uint64_t aligned_size = ((uint64_t)entry->size + 15) & ~15ULL;

		if (entry->name[0] == 0) {
			return info;
		}
		data += sizeof(*entry);
		if (aligned_size > (uint64_t)(end - data)) {
			break;
		}
		memcpy(name, entry->name, sizeof(entry->name));
		if (str_eq(name, "kernel") || str_eq(name, "kernel-lz4")) {
			if (info.kernel) return (struct payload_info){0};
			info.packed = str_eq(name, "kernel-lz4");
			info.kernel = data;
			info.kernel_size = entry->size;
		} else if (str_eq(name, "ramdisk")) {
			info.ramdisk = data;
			info.ramdisk_size = entry->size;
		}
		data += aligned_size;
	}
	return (struct payload_info){0};
}

#if QCOMLOADER_UFS_SURVEY
/* Observe the UFSHCI registers inherited from aboot without issuing a command. */
static void natrium_ufs_survey(void)
{
	const uintptr_t ufshc = 0x00624000u;
	static const struct {
		unsigned offset;
		const char *name;
	} registers[] = {
		{0x00, "CAP"}, {0x08, "VER"}, {0x20, "IS"}, {0x24, "IE"},
		{0x30, "HCS"}, {0x34, "HCE"}, {0x50, "UTRLBA"},
		{0x54, "UTRLBAU"}, {0x58, "UTRLDBR"}, {0x60, "UTRLRSR"},
	};

	plog_puts("natrium ufs: controller register survey begin\n");
	for (unsigned i = 0; i < sizeof(registers) / sizeof(registers[0]); i++) {
		plog_puts("natrium ufs: ");
		plog_puts(registers[i].name);
		plog_putc('=');
		plog_hex(*(volatile const uint32_t *)(ufshc + registers[i].offset), 8);
		plog_putc('\n');
	}
	plog_puts("natrium ufs: controller register survey complete\n");
}
#endif

#if QCOMLOADER_UFS_GPT
#include "ufs_gpt.c"
#endif

void qcomloader_main(uint64_t dtb)
{
	volatile uint32_t *fdt = (volatile uint32_t *)ABOOT_DTB;
	uint32_t magic = fdt[0], totalsize = fdt[1];
	static struct boot_args ba;
	char *p = (char *)&ba;
	struct dt_writer w = { .base = dt_buf, .cur = dt_buf, .end = dt_buf + sizeof(dt_buf), .depth = 0 };
	const struct payload_header *payload =
		(const struct payload_header *)(uintptr_t)(QCOMLOADER_BASE + PAYLOAD_OFFSET);
	struct payload_info info = read_payload(payload);
#if QCOMLOADER_BOOT_XNU
	uint8_t *ramdisk_prop = 0;
#endif
	uint32_t dt_len;
	uint64_t mpidr, cntfrq;

	__asm__ volatile("mrs %0, mpidr_el1" : "=r"(mpidr));
	__asm__ volatile("mrs %0, cntfrq_el0" : "=r"(cntfrq));

	plog_reset();
	plog_puts("qcomloader stage A+B1: aboot dtb, boot_args, the Apple device tree\n");

#if QCOMLOADER_CPU_LIMIT > 1 || QCOMLOADER_UFS_SURVEY || QCOMLOADER_UFS_GPT
	/* Keep the log if an early firmware or controller probe stalls. */
	uint32_t watchdog_ctl = *(volatile uint32_t *)WDOG_CTL;
	*(volatile uint32_t *)WDOG_BARK = 0x80000;
	*(volatile uint32_t *)WDOG_BITE = 0x80000;
	*(volatile uint32_t *)WDOG_RESET = 1;
	*(volatile uint32_t *)WDOG_CTL = watchdog_ctl | 1u;
	__asm__ volatile("dsb sy" ::: "memory");
#endif
#if QCOMLOADER_UFS_SURVEY
	natrium_ufs_survey();
#endif
#if QCOMLOADER_UFS_GPT
	if (!natrium_ufs_gpt(cntfrq)) {
		plog_puts("natrium gpt: could not safely hand off, waiting for watchdog\n");
		return;
	}
#endif
	if (info.packed) {
		if (!unpack_kernel(&info)) {
			plog_puts("kernel-lz4 validation failed\n");
			arm_watchdog();
			return;
		}
		plog_puts("kernel-lz4 verified\n");
	}
	uint32_t cpu_ids[4];
	unsigned int cpu_count = natrium_cpu_list(cpu_ids, mpidr);
#if QCOMLOADER_CPU_LIMIT > 1 || QCOMLOADER_UFS_SURVEY || QCOMLOADER_UFS_GPT
	/* XNU's hv_wdt_pet services the hypervisor watchdog, not the APSS timer. */
	*(volatile uint32_t *)WDOG_CTL = watchdog_ctl;
	__asm__ volatile("dsb sy" ::: "memory");
#endif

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
	set_boot_command_line(&ba, cpu_count, "");

	/* --- stage B1: the Apple device tree --- */
	dt_begin(&w, "device-tree");
	/* Match the D22AP userland and logical display. Physical drivers still
	 * select natrium via /chosen/darwin-board. No factory IDs imported. */
	static const char compatible[] = "D22AP\0iPhone10,3\0AppleARM";
	dt_prop_str(&w, "model", "iPhone10,3");
	dt_prop(&w, "compatible", compatible, sizeof(compatible));
	dt_prop_str(&w, "target-type", "D22");
	dt_prop_str(&w, "target-sub-type", "D22AP");
	dt_prop_str(&w, "platform-name", "t8015");
	dt_prop_padded(&w, "serial-number", "F0F0000000000000", 32);
	dt_prop_padded(&w, "mlb-serial-number", "F0F0000000000000", 32);
	dt_prop_padded(&w, "model-number", "MQAC2", 32);
	dt_prop_padded(&w, "region-info", "LL/A", 32);
	dt_prop_padded(&w, "regulatory-model-number", "A1865", 32);
	dt_prop_u32(&w, "#address-cells", 2);
	dt_prop_u32(&w, "#size-cells", 2);

	dt_begin(&w, "chosen");
	static const uint32_t display_size[] = {1125, 2436};
	dt_prop_u32(&w, "display-scale", 3);
	dt_prop(&w, "display-size", display_size, sizeof(display_size));
	dt_prop_u32(&w, "display-rotation", 0);
	/* Development identity for the RAM-only root's preboot directory. */
	static const uint8_t boot_manifest_hash[48] = {
		0xf1, 0x25, 0xc0, 0x75, 0x6e, 0xf0, 0x3d, 0xf6,
		0x73, 0x1b, 0x14, 0x50, 0x23, 0x82, 0x77, 0xa7,
		0xe2, 0xff, 0x09, 0x88, 0x44, 0x59, 0x8d, 0x29,
		0x02, 0x33, 0xde, 0xdc, 0x73, 0x01, 0xeb, 0xc8,
		0x48, 0x6c, 0x76, 0x71, 0xc2, 0x99, 0xdd, 0xb0,
		0x34, 0x3a, 0x4c, 0x37, 0x66, 0x14, 0x0e, 0x90,
	};
	dt_prop(&w, "boot-manifest-hash", boot_manifest_hash, sizeof(boot_manifest_hash));
	dt_prop_u64(&w, "dram-base", 0x80000000);
	/* Android reports System RAM through 0x17e54ffff on this 4 GiB natrium. */
	dt_prop_u64(&w, "dram-size", 0x17e550000ULL - 0x80000000ULL);
	dt_prop_u32(&w, "debug-enabled", 1);
	dt_prop_str(&w, "psci-method", "smc");
	/* the key: the board's row in the kernel's table */
	dt_prop_str(&w, "darwin-board", "natrium");
#ifdef QCOMLOADER_XNU_UFS
	dt_prop(&w, "natrium-ufs-apfs", &natrium_ufs_map, sizeof(natrium_ufs_map));
	dt_prop(&w, "natrium-ufs-system", &natrium_system_map, sizeof(natrium_system_map));
#endif
	dt_prop_u32(&w, "embedded-panic-log-size", 0x80000);
	dt_add_nvram(&w);
	/* XNU's prng takes its seed from here (256 = 4*SHA512, as Darwin 26 asks); a deterministic
	 * one for now: enough to boot, tools/identity.py is how a real one is made later */
	{
		uint8_t seed[256];
		uint64_t s = 0x9e3779b97f4a7c15ULL;

		for (int i = 0; i < 256; i++) {
			s = s * 6364136223846793005ULL + 1442695040888963407ULL;
			seed[i] = (uint8_t)(s >> 56);
		}
		dt_prop(&w, "random-seed", seed, sizeof(seed));
	}
	dt_begin(&w, "memory-map");
#if QCOMLOADER_BOOT_XNU
	if (info.ramdisk_size) {
		/* Stage D fills the physical address and aligned size after loading XNU. */
		const uint64_t range[2] = {0, 0};
		ramdisk_prop = dt_prop(&w, "RAMDisk", range, sizeof(range));
	}
#endif
	dt_end(&w);
	dt_end(&w);

	/* XNU's pmap_compute_max_asids() looks /defaults up unconditionally and
	 * asserts it exists; without a pmap-max-asids property in it the kernel's
	 * own MAX_ASIDS default is used. */
	dt_begin(&w, "defaults");
	dt_end(&w);

	/* IOKit publishes its NVRAM object on this node (XNU's
	 * IOPlatformExpertDevice::createNVRAM() returns early without it, and the
	 * later getDTNVRAM() asserts gIOOptionsEntry != NULL).  Empty is enough,
	 * as on hackios' own loader tree. */
	dt_begin(&w, "options");
	dt_end(&w);

	dt_begin(&w, "product");
	dt_prop_str(&w, "product-name", "iPhone X");
	dt_prop_str(&w, "artwork-device-idiom", "phone");
	dt_prop_u32(&w, "artwork-scale-factor", 3);
	dt_prop_u32(&w, "artwork-device-subtype", 2436);
	dt_end(&w);

	/* --- stage B2: the platform nodes, msm8996 values from soc.dtsi --- */
	dt_begin(&w, "cpus");
	for (unsigned int i = 0; i < cpu_count; i++) {
		const char name[] = {'c', 'p', 'u', '0' + i, 0};

		dt_begin(&w, name);
		dt_prop_str(&w, "device_type", "cpu");
		dt_prop_str(&w, "state", i == 0 ? "running" : "waiting");
		dt_prop_u32(&w, "reg", cpu_ids[i]);
		dt_prop_u32(&w, "cpu-id", i);
		dt_prop_u64(&w, "timebase-frequency", cntfrq);
		dt_prop_u64(&w, "fixed-frequency", cntfrq);
		dt_prop_u64(&w, "clock-frequency", 1800000000ULL);
		dt_prop_u64(&w, "bus-frequency", 100000000ULL);
		dt_prop_u64(&w, "memory-frequency", 100000000ULL);
		dt_prop_u64(&w, "peripheral-frequency", 24000000ULL);
		dt_end(&w);
	}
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

	/* the panic log region: the last 1 MiB of the window (0x93000000 + 0x6D000000 - 0x100000),
	 * kept out of XNU's memory, as the UEFI loader keeps it */
	{
		uint64_t pram_reg[2] = { 0xFF000000ULL, 0x80000 };

		dt_begin(&w, "pram");
		dt_prop(&w, "reg", pram_reg, sizeof(pram_reg));
		dt_end(&w);
	}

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

	/* --- stage C probe: the payload and the XNU Mach-O --- */
	{
		plog_puts("payload: magic=");
		plog_hex(payload->magic, 8);
		plog_puts(" size=");
		plog_hex(payload->size, 8);
		plog_putc('\n');

		if (payload->magic == PAYLOAD_MAGIC) {
			const uint8_t *kernel = info.kernel;
			uint32_t kernel_size = info.kernel_size;
			plog_puts("payload kernel: ");
			plog_dec(kernel_size);
			plog_puts(" bytes at ");
			plog_hex((uint64_t)(uintptr_t)kernel, 10);
			plog_putc('\n');

			if (kernel != 0 && kernel_size > sizeof(struct mach_header_64)) {
				const struct mach_header_64 *mh = (const struct mach_header_64 *)kernel;
				uint64_t vm_lo = ~0ULL, vm_hi = 0, entry_va = 0, at = sizeof(*mh);
				uint64_t end = at + mh->sizeofcmds;

				plog_puts("macho: magic=");
				plog_hex(mh->magic, 8);
				plog_puts(" ncmds=");
				plog_dec(mh->ncmds);
				plog_putc('\n');
				for (uint32_t i = 0; i < mh->ncmds && at + sizeof(struct load_command) <= end; i++) {
					const struct load_command *lc = (const struct load_command *)(kernel + at);

					if (lc->cmdsize < sizeof(*lc)) {
						break;
					}
					if (lc->cmd == LC_SEGMENT_64) {
						const struct segment_command_64 *sg = (const struct segment_command_64 *)lc;

						if (sg->vmsize != 0) {
							if (sg->vmaddr < vm_lo) {
								vm_lo = sg->vmaddr;
							}
							if (sg->vmaddr + sg->vmsize > vm_hi) {
								vm_hi = sg->vmaddr + sg->vmsize;
							}
						}
					} else if (lc->cmd == LC_UNIXTHREAD && lc->cmdsize >= 16 + 33 * 8) {
						entry_va = ((const uint64_t *)((const uint8_t *)lc + 16))[32];
					}
					at += lc->cmdsize;
				}
				plog_puts("vm_lo=");
				plog_hex(vm_lo, 10);
				plog_puts(" vm_hi=");
				plog_hex(vm_hi, 10);
				plog_puts(" entry_va=");
				plog_hex(entry_va, 10);
				plog_putc('\n');
			}

#if QCOMLOADER_BOOT_XNU
			/* --- stage D: load the XNU segments and jump to its entry --- */
			if (kernel != 0 && kernel_size > sizeof(struct mach_header_64)) {
				const struct mach_header_64 *mh = (const struct mach_header_64 *)kernel;
				uint64_t phys_base = 0x93000000ULL;                  /* past the ramoops reserved area */
				/* Keep the first 1 MiB below the RAM end for the panic log. */
				uint64_t win_size = 0x17e550000ULL - phys_base;
				uint64_t slide = phys_base - 0xFFFFFFF004000000ULL;  /* KERNEL_VIRT_BASE: pa = va + slide */
				uint64_t at = sizeof(*mh), end = at + mh->sizeofcmds;
				uint64_t kern_hi = 0, kern_lo = ~0ULL, entry_va = 0, dt_pa, ba_pa, top;

				plog_puts("stage D: loading XNU, phys_base=");
				plog_hex(phys_base, 10);
				plog_puts(" win=");
				plog_dec(win_size);
				plog_putc('\n');
				for (uint32_t i = 0; i < mh->ncmds && at + sizeof(struct load_command) <= end; i++) {
					const struct load_command *lc = (const struct load_command *)(kernel + at);

					if (lc->cmdsize < sizeof(*lc)) {
						break;
					}
					if (lc->cmd == LC_SEGMENT_64) {
						const struct segment_command_64 *sg = (const struct segment_command_64 *)lc;

						if (sg->vmsize != 0) {
							uint64_t pa = sg->vmaddr + slide;

							plog_puts("seg ");
							plog_hex(sg->vmaddr, 10);
							plog_puts(" -> ");
							plog_hex(pa, 10);
							plog_puts(" m ");
							plog_dec(sg->vmsize);
							plog_puts(" f ");
							plog_dec(sg->filesize);
							plog_putc('\n');
							memset((void *)(uintptr_t)pa, 0, (uint32_t)sg->vmsize);
							memcpy((void *)(uintptr_t)pa, kernel + sg->fileoff, (uint32_t)sg->filesize);
							if (pa < kern_lo) {
								kern_lo = pa;
							}
							if (pa + sg->vmsize > kern_hi) {
								kern_hi = pa + sg->vmsize;
							}
						}
					} else if (lc->cmd == LC_UNIXTHREAD && lc->cmdsize >= 16 + 33 * 8) {
						entry_va = ((const uint64_t *)((const uint8_t *)lc + 16))[32];
					}
					at += lc->cmdsize;
				}

				/* patch XNU's XNULDRST slot: our return stub, the checkpoint to stop at, the slide.
				 * Search only the loaded segments (kern_lo..kern_hi): below them is uninitialised
				 * DDR and it can hold a stale "XNULDRST", which would be patched instead. */
				{
					int found = 0;
					uint64_t *q = (uint64_t *)(uintptr_t)kern_lo;

					plog_puts("search XNULDRST in ");
					plog_hex(kern_lo, 10);
					plog_puts("..");
					plog_hex(kern_hi, 10);
					plog_putc('\n');
					for (; q < (uint64_t *)(uintptr_t)kern_hi; q++) {
						if (*q == 0x545352444C554E58ULL /* "XNULDRST" */) {
							q[1] = (uint64_t)(uintptr_t)&qcom_return_stub;
							q[2] = QCOMLOADER_CHECKPOINT;
							q[3] = slide;
							found = 1;
							plog_puts("return slot at ");
							plog_hex((uint64_t)(uintptr_t)q, 10);
							plog_puts(" checkpoint ");
							plog_dec(QCOMLOADER_CHECKPOINT);
							plog_puts(" slide ");
							plog_hex(slide, 10);
							plog_putc('\n');
							break;
						}
					}
					if (!found) {
						plog_puts("XNULDRST slot not found in the kernel\n");
					}
				}

				uint64_t ramdisk_pa = (kern_hi + 0x3fff) & ~0x3fffULL;
				uint64_t ramdisk_size = ((uint64_t)info.ramdisk_size + 0x3fff) & ~0x3fffULL;
				dt_pa = ramdisk_pa + ramdisk_size;
				ba_pa = dt_pa + 0x10000;
				top = ba_pa + 0x4000;
				if (top > phys_base + win_size - 0x100000 || w.overflow) {
					plog_puts("XNU handoff does not fit in its reserved memory\n");
					goto reset;
				}
				if (ramdisk_prop) {
					const uint64_t range[2] = {ramdisk_pa, ramdisk_size};
					uint8_t *dest = (uint8_t *)(uintptr_t)ramdisk_pa;

					memcpy(dest, info.ramdisk, info.ramdisk_size);
					memset(dest + info.ramdisk_size, 0, ramdisk_size - info.ramdisk_size);
					memcpy(ramdisk_prop, range, sizeof(range));
				}
				plog_puts("xnu: kern_hi=");
				plog_hex(kern_hi, 10);
				plog_puts(" dt_pa=");
				plog_hex(dt_pa, 10);
				plog_puts(" ba_pa=");
				plog_hex(ba_pa, 10);
				plog_puts(" entry_va=");
				plog_hex(entry_va, 10);
				plog_putc('\n');

				memcpy((void *)(uintptr_t)dt_pa, dt_buf, dt_len);
				{
					struct boot_args *bap = (struct boot_args *)(uintptr_t)ba_pa;

					memset(bap, 0, 0x4000);
					bap->revision = 2;
					bap->version = 2;
					bap->virtBase = 0xFFFFFFF004000000ULL;
					bap->physBase = phys_base;
					bap->memSize = win_size - 0x100000;     /* the last 1 MiB is the panic log */
					bap->memSizeActual = win_size - 0x100000;
					bap->topOfKernelData = top;
					/* XNU's SecureDT wants the tree's KERNEL VA, not its physical
					 * address: arm_vm_init() runs PE_slide_devicetree(physmap_va -
					 * end_kern) on it after the V=P mapping is dropped, which only
					 * lands on the physmap address if the pointer started out as the
					 * KVA (end_kern).  The UEFI loader does the same with `dt_pa -
					 * slide'.  A physical pointer there faults in pmap_bootstrap
					 * (far = dt_pa + 4, translation fault). */
					bap->deviceTreeP = dt_pa - slide;
					bap->deviceTreeLength = dt_len;
#if QCOMLOADER_NATRIUM_CONSOLE
					memset((void *)(uintptr_t)NATRIUM_CONSOLE_PA, 0,
						NATRIUM_CONSOLE_WIDTH * NATRIUM_CONSOLE_HEIGHT * 4u);
					bap->video.v_baseAddr = NATRIUM_CONSOLE_PA;
					bap->video.v_width = NATRIUM_CONSOLE_WIDTH;
					bap->video.v_height = NATRIUM_CONSOLE_HEIGHT;
					bap->video.v_rowBytes = NATRIUM_CONSOLE_WIDTH * 4;
					bap->video.v_depth = 32;
#endif
					{
						const char *suffix = ramdisk_prop
#if QCOMLOADER_NATRIUM_CONSOLE
						    ? " hv_wdt_pet=1 rd=md0 loader_return_after=720 -v console_screen=1 natrium_console=1 natrium_rmi=1 keep_words=trace:,Home,NatHID,IOHIDEventService,natrium-system,natrium-apfs,smoke:,runtime:,F12,purplebuddy,Setup.app,Setup[,budd[" QCOMLOADER_XNU_UFS_ARGS
#else
						    ? " hv_wdt_pet=1 rd=md0 loader_return_after=540" QCOMLOADER_XNU_UFS_ARGS
#endif
						    : " hv_wdt_pet=1";
						set_boot_command_line(bap, cpu_count, suffix);
					}
				}
				/* a long watchdog: XNU's hv_wdt_pet takes it over once it runs */
				*(volatile uint32_t *)WDOG_BARK = 0x80000;
				*(volatile uint32_t *)WDOG_BITE = 0x80000;
				*(volatile uint32_t *)WDOG_RESET = 1;
				plog_puts("jumping to ");
				plog_hex(entry_va + slide, 10);
				plog_putc('\n');

				{
					typedef void (*entry_fn)(uint64_t);
					uint64_t p, sctlr;

					/* aboot hands over with the MMU and the data cache off (qcomloader's own
					 * ramoops log surviving the watchdog proves the stores went to DRAM, not
					 * to a cache). On ARMv8 the dc/ic maintenance instructions are UNDEFINED
					 * with the caches off, so clean/invalidate only when they are on -- the
					 * UEFI loader's jump_to_kernel gets away with it because UEFI leaves them
					 * on. Then switch the caches and the MMU off for XNU's start.s. */
					__asm__ volatile("mrs %0, sctlr_el1" : "=r"(sctlr));
					if (sctlr & 0x4) {      /* C: data cache on */
						__asm__ volatile("dsb sy" ::: "memory");
						for (p = phys_base; p < top; p += 64) {
							__asm__ volatile("dc cvac, %0" :: "r"(p) : "memory");
						}
					}
					if (sctlr & 0x1000) {   /* I: instruction cache on */
						__asm__ volatile("ic iallu" ::: "memory");
					}
					__asm__ volatile("dsb sy\nisb" ::: "memory");
					__asm__ volatile(
						"mrs x2, sctlr_el1\n"
						"bic x2, x2, #0x1\n"    /* M: MMU off */
						"bic x2, x2, #0x4\n"    /* C: data cache off */
						"bic x2, x2, #0x1000\n" /* I: instruction cache off */
						"msr sctlr_el1, x2\n"
						"isb\n"
						"dsb sy\n"
						"isb\n");
					((entry_fn)(uintptr_t)(entry_va + slide))(ba_pa);
				}
			}
#endif
		}
	}

	plog_puts("stage A+B2+C-probe done; arming the watchdog\n");
#if QCOMLOADER_BOOT_XNU
reset:
#endif
	arm_watchdog();

	for (;;) {
		__asm__ volatile("wfe");
	}
}

/* ---- XNU's way back ------------------------------------------------------ */
/*
 * qcomloader patches the XNULDRST slot with this stub's address; XNU (MMU off, by
 * osfmk/arm64/loader_return.c) jumps here with x0 = the log's physical address, x1 = its
 * length, x2 = the reason (0 orderly, 1 early exception). The log goes into the ramoops
 * console, then the phone resets and LineageOS reads it out of /sys/fs/pstore/console-ramoops-0.
 */
__asm__(
	".text\n"
	".balign 16\n"
	".globl qcom_return_stub\n"
	"qcom_return_stub:\n"
	/* XNU can arrive here with the MMU and the data cache on: the C loader_jump()
	 * does not turn them off (unlike the assembly LOADER_CHECKPOINT macro). The
	 * loader's stack and the ramoops are physical, so switch them off first. */
	"  ic iallu\n"
	"  dsb sy\n"
	"  isb\n"
	"  mrs x9, sctlr_el1\n"
	"  bic x9, x9, #0x1\n"
	"  bic x9, x9, #0x4\n"
	"  bic x9, x9, #0x1000\n"
	"  msr sctlr_el1, x9\n"
	"  isb\n"
	"  mov x19, x0\n"
	"  mov x20, x1\n"
	"  mov x21, x2\n"
	"  ldr x0, =0x83000000\n"
	"  mov sp, x0\n"
	"  mov x0, x19\n"
	"  mov x1, x20\n"
	"  mov x2, x21\n"
	"  bl qcom_return_c\n"
	"1: wfe\n"
	"  b 1b\n"
);

void qcom_return_c(uint64_t log_pa, uint64_t len, uint64_t reason)
{
	plog_puts("\n--- XNU returned: reason=");
	plog_dec(reason);
	plog_puts(" log=");
	plog_hex(log_pa, 10);
	plog_puts(" len=");
	plog_dec(len);
	plog_puts(" ---\n");

	/* Match loader_return.c's 1536 KiB source. Keep the tail, including
	 * the selected lines replayed on return, in the smaller ramoops ring. */
	if (log_pa >= 0x93000000ULL && log_pa < 0xfff00000ULL && len > 0 &&
	    len <= 1536ULL * 1024 && len <= 0xfff00000ULL - log_pa) {
		const volatile char *p = (const volatile char *)(uintptr_t)log_pa;
		uint64_t i;
		uint64_t capacity = PLOG_CAP - 128;
		for (i = len > capacity ? len - capacity : 0; i < len; i++) {
			plog_putc(p[i]);
		}
		if (len != 0 && p[len - 1] != '\n') {
			plog_putc('\n');
		}
	}
	plog_puts("--- end of the XNU log ---\n");

	/* reset: the log survives in DRAM, the next Android boot reads it */
	*(volatile uint32_t *)WDOG_BARK = 0x8000;
	*(volatile uint32_t *)WDOG_BITE = 0x8000;
	*(volatile uint32_t *)WDOG_RESET = 1;
	*(volatile uint32_t *)WDOG_CTL = (*(volatile uint32_t *)WDOG_CTL) | 1u;
	for (;;) {
		__asm__ volatile("wfe");
	}
}
