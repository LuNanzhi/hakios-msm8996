/* Android/arm64: report initialized extents for a local runtime image. */
#include <stdint.h>

struct extent {
	uint64_t logical, physical, length, reserved64[2];
	uint32_t flags, reserved32[3];
};

struct fiemap {
	uint64_t start, length;
	uint32_t flags, mapped, count, reserved;
	struct extent extents[128];
};
_Static_assert(sizeof(struct extent) == 56, "Linux FIEMAP layout");

static long
call(long nr, long a, long b, long c)
{
	register long x0 __asm__("x0") = a, x1 __asm__("x1") = b, x2 __asm__("x2") = c;
	register long x8 __asm__("x8") = nr;
	__asm__ volatile("svc #0" : "+r"(x0) : "r"(x1), "r"(x2), "r"(x8) : "memory");
	return x0;
}

static int
probe(long *stack)
{
	if (stack[0] != 2)
		return 2;
	long fd = call(56, -100, stack[2], 0);   /* openat, AT_FDCWD, O_RDONLY */
	if (fd < 0)
		return 3;
	static struct fiemap map;
	map.length = UINT64_MAX;
	map.flags = 1;                          /* FIEMAP_FLAG_SYNC */
	map.count = sizeof(map.extents) / sizeof(map.extents[0]);
	long result = call(29, fd, 0xc020660bu, (long)&map);
	call(57, fd, 0, 0);
	if (result != 0)
		return 4;
	if (!map.mapped || map.mapped > map.count || !(map.extents[map.mapped - 1].flags & 1u))
		return 5;
	uint64_t logical = 0;
	for (unsigned i = 0; i < map.mapped; i++) {
		struct extent *extent = &map.extents[i];
		if (extent->logical != logical || !extent->physical || !extent->length ||
		    ((extent->physical | extent->length) & 4095) || (extent->flags & ~1u) ||
		    UINT64_MAX - logical < extent->length)
			return 5;
		logical += extent->length;
		uint64_t values[] = { extent->physical, extent->length };
		char line[34];
		for (unsigned field = 0; field < 2; field++) {
			for (unsigned digit = 0; digit < 16; digit++)
				line[field * 17 + digit] = "0123456789abcdef"[(values[field] >> (60 - 4 * digit)) & 15];
		}
		line[16] = ' ';
		line[33] = '\n';
		if (call(64, 1, (long)line, sizeof(line)) != sizeof(line))
			return 6;
	}
	return 0;
}

__attribute__((used, noreturn)) void
start_c(long *stack)
{
	call(93, probe(stack), 0, 0);
	__builtin_trap();
}

__asm__(".globl _start\n_start:\n\tmov x0, sp\n\tb start_c\n");
