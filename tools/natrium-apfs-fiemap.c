/* Android/arm64 fixture tool. Report one plain, aligned, fully allocated 4 MiB extent. */
#include <stdint.h>

struct fiemap_one {
	uint64_t start, length;
	uint32_t flags, mapped, count, reserved;
	uint64_t logical, physical, extent_length, reserved64[2];
	uint32_t extent_flags, reserved32[3];
};
_Static_assert(sizeof(struct fiemap_one) == 88, "Linux FIEMAP layout");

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
	static struct fiemap_one map;
	map.length = UINT64_MAX;
	map.flags = 1;                          /* FIEMAP_FLAG_SYNC */
	map.count = 1;
	long result = call(29, fd, 0xc020660bu, (long)&map);
	call(57, fd, 0, 0);
	if (result != 0)
		return 4;
	if (map.mapped != 1 || map.extent_flags != 1 || map.logical != 0 ||
	    map.extent_length != 4194304 || !map.physical || (map.physical & 4095))
		return 5;
	char line[17];
	for (unsigned i = 0; i < 16; i++)
		line[i] = "0123456789abcdef"[(map.physical >> (60 - 4 * i)) & 15];
	line[16] = '\n';
	return call(64, 1, (long)line, sizeof(line)) == sizeof(line) ? 0 : 6;
}

__attribute__((used, noreturn)) void
start_c(long *stack)
{
	call(93, probe(stack), 0, 0);
	__builtin_trap();
}

__asm__(".globl _start\n_start:\n\tmov x0, sp\n\tb start_c\n");
