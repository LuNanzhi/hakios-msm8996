/* Included by qcomloader.c for the opt-in, single-sector diagnostic. */
enum {
	GPT_CAP = 0x00, GPT_VER = 0x08, GPT_IS = 0x20, GPT_HCS = 0x30, GPT_HCE = 0x34,
	GPT_LIST_LO = 0x50, GPT_LIST_HI = 0x54, GPT_DOORBELL = 0x58,
	GPT_CLEAR = 0x5c, GPT_RUN = 0x60,
	GPT_SECTOR_BYTES = 4096, GPT_RESPONSE = 512, GPT_PRD = 1024,
};

static uint32_t gpt_list[32][8] __attribute__((aligned(1024)));
static struct {
	uint8_t bytes[GPT_PRD];
	uint32_t prd[4];
} gpt_command __attribute__((aligned(128)));
static uint8_t gpt_sector[GPT_SECTOR_BYTES] __attribute__((aligned(GPT_SECTOR_BYTES)));

static volatile uint32_t *const gpt_ufs = (volatile uint32_t *)0x00624000u;

static uint64_t gpt_ticks(void)
{
	uint64_t ticks;
	__asm__ volatile("mrs %0, cntvct_el0" : "=r"(ticks));
	return ticks;
}

static int gpt_wait_idle(uint64_t timeout)
{
	uint64_t start = gpt_ticks();
	do {
		if (!gpt_ufs[GPT_DOORBELL / 4])
			return 1;
	} while (gpt_ticks() - start < timeout);
	return 0;
}

static void gpt_log_reg(const char *name, uint32_t value)
{
	plog_puts("natrium gpt: ");
	plog_puts(name);
	plog_putc('=');
	plog_hex(value, 8);
	plog_putc('\n');
}

static int natrium_ufs_gpt(uint64_t timer_frequency)
{
	const uint32_t prior_lo = gpt_ufs[GPT_LIST_LO / 4];
	const uint32_t prior_hi = gpt_ufs[GPT_LIST_HI / 4];
	const uint32_t prior_is = gpt_ufs[GPT_IS / 4];
	const uintptr_t list = (uintptr_t)gpt_list;
	const uintptr_t command = (uintptr_t)&gpt_command;
	const uintptr_t dst = (uintptr_t)gpt_sector;
	uint64_t current_el, sctlr;
	__asm__ volatile("mrs %0, CurrentEL" : "=r"(current_el));
	if (current_el == 8) {
		__asm__ volatile("mrs %0, sctlr_el2" : "=r"(sctlr));
	} else {
		__asm__ volatile("mrs %0, sctlr_el1" : "=r"(sctlr));
	}

	plog_puts("natrium gpt: begin READ(10) LUN 0 LBA 1\n");
	if ((sctlr & 5) || !timer_frequency ||
	    gpt_ufs[GPT_CAP / 4] != 0x0107001f || gpt_ufs[GPT_VER / 4] != 0x00010100 ||
	    (gpt_ufs[GPT_HCE / 4] & 1) == 0 || (gpt_ufs[GPT_HCS / 4] & 3) != 3 ||
	    gpt_ufs[GPT_RUN / 4] != 1 || gpt_ufs[GPT_DOORBELL / 4] != 0 ||
	    prior_hi != 0 || prior_lo == 0 || (prior_lo & 1023) ||
	    (prior_lo >= QCOMLOADER_BASE && prior_lo < QCOMLOADER_BASE + PAYLOAD_OFFSET) ||
	    (prior_is & 1) ||
	    list < QCOMLOADER_BASE || list + sizeof(gpt_list) > QCOMLOADER_BASE + PAYLOAD_OFFSET ||
	    command < QCOMLOADER_BASE || command + sizeof(gpt_command) > QCOMLOADER_BASE + PAYLOAD_OFFSET ||
	    dst < QCOMLOADER_BASE || dst + sizeof(gpt_sector) > QCOMLOADER_BASE + PAYLOAD_OFFSET) {
		plog_puts("natrium gpt: skipped, controller or boot state differs\n");
		return 1;
	}

	/* Slot 0 has one read-only SCSI command and one device-to-host DMA buffer. */
	gpt_command.bytes[0] = 0x01;     /* command UPIU */
	gpt_command.bytes[1] = 0x40;     /* READ direction */
	gpt_command.bytes[14] = 0x10;    /* expected data, big endian: 4096 */
	gpt_command.bytes[16] = 0x28;    /* SCSI READ(10) */
	gpt_command.bytes[21] = 1;       /* LBA 1, big endian */
	gpt_command.bytes[24] = 1;       /* one logical block */
	gpt_command.prd[0] = (uint32_t)dst;
	gpt_command.prd[3] = sizeof(gpt_sector) - 1;
	gpt_list[0][0] = 1u << 26;                 /* SCSI, device to host (as in natrium's Linux driver) */
	gpt_list[0][2] = 0x0f;                    /* OCS: invalid until completion */
	gpt_list[0][4] = (uint32_t)command;
	gpt_list[0][6] = ((GPT_RESPONSE / 4) << 16) | (GPT_RESPONSE / 4);
	gpt_list[0][7] = ((GPT_PRD / 4) << 16) | 1;

	__asm__ volatile("dsb sy" ::: "memory");
	gpt_ufs[GPT_RUN / 4] = 0;
	if (gpt_ufs[GPT_RUN / 4] != 0) {
		plog_puts("natrium gpt: could not stop the inherited list\n");
		return 0;
	}
	gpt_ufs[GPT_LIST_LO / 4] = (uint32_t)list;
	gpt_ufs[GPT_LIST_HI / 4] = 0;
	gpt_ufs[GPT_RUN / 4] = 1;
	if (gpt_ufs[GPT_RUN / 4] != 1 || gpt_ufs[GPT_LIST_LO / 4] != list) {
		plog_puts("natrium gpt: could not start the diagnostic list\n");
		return 0;
	}
	gpt_ufs[GPT_DOORBELL / 4] = 1;
	int done = gpt_wait_idle(timer_frequency / 2);
	if (!done) {
		gpt_log_reg("timeout HCS", gpt_ufs[GPT_HCS / 4]);
		gpt_log_reg("timeout IS", gpt_ufs[GPT_IS / 4]);
		gpt_ufs[GPT_CLEAR / 4] = ~1u;    /* clear only slot 0 */
		if (!gpt_wait_idle(timer_frequency / 2)) {
			plog_puts("natrium gpt: abort did not clear DMA, waiting for watchdog\n");
			return 0;
		}
	}

	__asm__ volatile("dsb sy" ::: "memory");
	if (gpt_ufs[GPT_IS / 4] & 1)
		gpt_ufs[GPT_IS / 4] = 1;         /* our transfer completion, W1C */
	gpt_ufs[GPT_RUN / 4] = 0;
	if (gpt_ufs[GPT_RUN / 4] != 0)
		return 0;
	gpt_ufs[GPT_LIST_LO / 4] = prior_lo;
	gpt_ufs[GPT_LIST_HI / 4] = prior_hi;
	gpt_ufs[GPT_RUN / 4] = 1;
	if (gpt_ufs[GPT_RUN / 4] != 1 || gpt_ufs[GPT_LIST_LO / 4] != prior_lo ||
	    gpt_ufs[GPT_LIST_HI / 4] != prior_hi)
		return 0;
	plog_puts("natrium gpt: inherited list restored\n");
	if (!done)
		return 1;

	volatile const uint32_t *completion = gpt_list[0];
	volatile const uint8_t *response = gpt_command.bytes + GPT_RESPONSE;
	uint32_t ocs = completion[2] & 0xff;
	gpt_log_reg("OCS", ocs);
	gpt_log_reg("UPIU", (uint32_t)response[0] << 24 | (uint32_t)response[1] << 16 |
	    (uint32_t)response[6] << 8 | response[7]);
	if (ocs || (response[0] & 0x3f) != 0x21 || (response[1] & 0x60) ||
	    response[3] || response[6] || response[7] ||
	    response[12] || response[13] || response[14] || response[15]) {
		plog_puts("natrium gpt: device did not return a full sector\n");
		return 1;
	}
	volatile const uint8_t *sector = gpt_sector;
	for (unsigned i = 0; i < sizeof(gpt_sector); i++) {
		if (i % 128 == 0)
			plog_puts("natrium gpt data ");
		plog_hex(sector[i], 2);
		if (i % 128 == 127)
			plog_putc('\n');
	}
	plog_puts("natrium gpt: sector captured\n");
	return 1;
}
