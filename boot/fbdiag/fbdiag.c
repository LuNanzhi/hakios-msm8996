/*
 * fbdiag minimal: does aboot execute our code at all?
 *
 * Does nothing but arm the APPS watchdog. If this code runs, the phone resets itself a few
 * seconds later, with no button press — the "the code ran" signal. No framebuffer, no register
 * reads, no device tree: nothing that could fault. If even this does not reset, the code was
 * never reached (the problem is in the load/entry, not in this program).
 */
#include <stdint.h>

#define APSS_WDOG_BASE  0x9830000u
#define WDOG_CTL        (APSS_WDOG_BASE + 0x08)
#define WDOG_RESET      (APSS_WDOG_BASE + 0x04)
#define WDOG_BARK       (APSS_WDOG_BASE + 0x10)
#define WDOG_BITE       (APSS_WDOG_BASE + 0x14)

void fbdiag_main(uint64_t dtb)
{
	(void)dtb;

	*(volatile uint32_t *)WDOG_BARK = 0x8000;
	*(volatile uint32_t *)WDOG_BITE = 0x8000;
	*(volatile uint32_t *)WDOG_RESET = 1;
	*(volatile uint32_t *)WDOG_CTL = (*(volatile uint32_t *)WDOG_CTL) | 1u;

	for (;;) {
		__asm__ volatile("wfe");
	}
}
