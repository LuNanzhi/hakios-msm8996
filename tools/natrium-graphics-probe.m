/* Test the original iOS graphics clients on the diagnostic RAM root.
 * Never submit a frame: the text console remains available to the test. */
#import <Foundation/Foundation.h>
#include <CoreGraphics/CoreGraphics.h>
#include <IOSurface/IOSurfaceRef.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <mach/mach.h>
#include <spawn.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

extern char **environ;

static void report(const char *format, ...) __attribute__((format(printf, 1, 2)));
static void report(const char *format, ...)
{
	char line[384];
	va_list args;
	va_start(args, format);
	vsnprintf(line, sizeof(line), format, args);
	va_end(args);
	int fd = open("/dev/console", O_WRONLY);
	if (fd >= 0) {
		(void)write(fd, line, strlen(line));
		close(fd);
	}
}

/* MiniIOMobileFramebuffer's kFBMethodGetDisplaySize has two scalar outputs. */
static int display(void)
{
	void *io = dlopen("/System/Library/Frameworks/IOKit.framework/IOKit", RTLD_LOCAL | RTLD_LAZY);
	if (!io) {
		report("natrium graphics: IOKit unavailable\n");
		return 0;
	}
	CFMutableDictionaryRef (*matching)(const char *) = dlsym(io, "IOServiceMatching");
	mach_port_t (*find)(mach_port_t, CFDictionaryRef) = dlsym(io, "IOServiceGetMatchingService");
	kern_return_t (*connect)(mach_port_t, task_t, uint32_t, mach_port_t *) = dlsym(io, "IOServiceOpen");
	kern_return_t (*scalar)(mach_port_t, uint32_t, const uint64_t *, uint32_t,
	    uint64_t *, uint32_t *) = dlsym(io, "IOConnectCallScalarMethod");
	kern_return_t (*disconnect)(mach_port_t) = dlsym(io, "IOServiceClose");
	kern_return_t (*release)(mach_port_t) = dlsym(io, "IOObjectRelease");
	if (!matching || !find || !connect || !scalar || !disconnect || !release) {
		report("natrium graphics: IOKit symbols unavailable\n");
		dlclose(io);
		return 0;
	}
	CFMutableDictionaryRef query = matching("IOMobileFramebuffer");
	mach_port_t service = query ? find(MACH_PORT_NULL, query) : MACH_PORT_NULL;
	mach_port_t client = MACH_PORT_NULL;
	kern_return_t kr = service ? connect(service, mach_task_self(), 0, &client) : KERN_FAILURE;
	uint64_t size[2] = {0};
	uint32_t count = 2;
	if (kr == KERN_SUCCESS && client) {
		kr = scalar(client, 8, NULL, 0, size, &count);
		disconnect(client);
	}
	if (service) release(service);
	dlclose(io);
	int ok = kr == KERN_SUCCESS && count == 2 && size[0] > 0 && size[1] > 0;
	report("natrium graphics: display service=%u kr=%#x size=%llu x %llu %s\n",
	    service, (unsigned)kr, (unsigned long long)size[0], (unsigned long long)size[1],
	    ok ? "PASS" : "FAIL");
	return ok;
}

enum { Width = 128, Height = 64, Stride = Width * 4 };

static int layout_ok(IOSurfaceRef s)
{
	return s && IOSurfaceGetWidth(s) == Width && IOSurfaceGetHeight(s) == Height &&
	    IOSurfaceGetBytesPerRow(s) == Stride && IOSurfaceGetBytesPerElement(s) == 4 &&
	    IOSurfaceGetPixelFormat(s) == 0x42475241 && IOSurfaceGetAllocSize(s) >= Height * Stride;
}

static int draw(IOSurfaceRef s)
{
	if (!layout_ok(s) || IOSurfaceLock(s, 0, NULL) != KERN_SUCCESS) return 0;
	void *base = IOSurfaceGetBaseAddress(s);
	CGColorSpaceRef rgb = CGColorSpaceCreateDeviceRGB();
	CGBitmapInfo format = (CGBitmapInfo)kCGImageAlphaPremultipliedFirst | kCGBitmapByteOrder32Little;
	CGContextRef ctx = base && rgb ? CGBitmapContextCreate(base, Width, Height, 8, Stride, rgb, format) : NULL;
	if (ctx) {
		CGContextSetRGBFillColor(ctx, 1, 0, 0, 1);
		CGContextFillRect(ctx, CGRectMake(0, 0, Width, Height));
		CGContextSetRGBFillColor(ctx, 0, 0, 1, 1);
		CGContextFillRect(ctx, CGRectMake(0, 0, 37, Height));
		CGContextFlush(ctx);
		CGContextRelease(ctx);
	}
	if (rgb) CGColorSpaceRelease(rgb);
	return IOSurfaceUnlock(s, 0, NULL) == KERN_SUCCESS && ctx != NULL;
}

static int verify(IOSurfaceRef s, const char *who)
{
	if (!layout_ok(s) || IOSurfaceLock(s, kIOSurfaceLockReadOnly, NULL) != KERN_SUCCESS) {
		report("natrium graphics: %s lookup, layout or lock FAIL\n", who);
		return 0;
	}
	const uint32_t *pixels = IOSurfaceGetBaseAddress(s);
	unsigned bad = 0;
	for (unsigned i = 0; pixels && i < Width * Height; ++i) {
		uint32_t expected = i % Width < 37 ? 0xff0000ffu : 0xffff0000u;
		bad += pixels[i] != expected;
	}
	int ok = IOSurfaceUnlock(s, kIOSurfaceLockReadOnly, NULL) == KERN_SUCCESS && pixels && !bad;
	report("natrium graphics: %s id=%u pixels=%u mismatches=%u %s\n", who,
	    (unsigned)IOSurfaceGetID(s), pixels ? (unsigned)(Width * Height) : 0u, bad, ok ? "PASS" : "FAIL");
	return ok;
}

static int graphics(const char *self)
{
	NSDictionary *props = @{
		(NSString *)kIOSurfaceWidth: @(Width), (NSString *)kIOSurfaceHeight: @(Height),
		(NSString *)kIOSurfaceBytesPerElement: @4, (NSString *)kIOSurfaceBytesPerRow: @(Stride),
		(NSString *)kIOSurfaceAllocSize: @(Stride * Height),
		(NSString *)kIOSurfacePixelFormat: @0x42475241
	};
	IOSurfaceRef s = IOSurfaceCreate((CFDictionaryRef)props);
	if (!s || !IOSurfaceGetID(s) || !draw(s) || !verify(s, "CoreGraphics")) {
		report("natrium graphics: surface=%d draw or readback FAIL\n", s != NULL);
		if (s) CFRelease(s);
		return 0;
	}
	char number[16];
	snprintf(number, sizeof(number), "%u", (unsigned)IOSurfaceGetID(s));
	char *argv[] = { (char *)self, "peer", number, NULL };
	pid_t pid = 0;
	int rc = posix_spawn(&pid, self, NULL, NULL, argv, environ);
	int status = 0;
	pid_t got = -1;
	if (!rc) {
		do { got = waitpid(pid, &status, 0); } while (got < 0 && errno == EINTR);
	}
	int ok = !rc && got == pid && WIFEXITED(status) && WEXITSTATUS(status) == 0;
	report("natrium graphics: sharing spawn=%d status=%d %s\n", rc, status, ok ? "PASS" : "FAIL");
	CFRelease(s);
	return ok;
}

/* Separate process; this diagnostic has its own identity and entitlements. */
static int osa_paths(void)
{
	void *osa = dlopen("/System/Library/PrivateFrameworks/OSAnalytics.framework/OSAnalytics",
	    RTLD_LOCAL | RTLD_LAZY);
	Class cls = osa ? NSClassFromString(@"OSASystemConfiguration") : Nil;
	SEL shared = NSSelectorFromString(@"sharedInstance");
	id config = [cls respondsToSelector:shared] ? [cls performSelector:shared] : nil;
	report("natrium osa: uid=%u loaded=%d class=%d shared=%d\n", (unsigned)geteuid(),
	    osa != NULL, cls != Nil, config != nil);
	if (!config) return 0;
	int ok = 0;
	for (NSString *key in @[@"pathRoot", @"pathContainerRoot", @"pathPreferences",
	    @"pathDiagnostics", @"pathCATasking"]) {
		SEL sel = NSSelectorFromString(key);
		BOOL supported = [config respondsToSelector:sel];
		id value = supported ? [config performSelector:sel] : nil;
		const char *path = [value isKindOfClass:[NSString class]] ? [value fileSystemRepresentation] : NULL;
		int err = path && access(path, F_OK) != 0 ? errno : 0;
		report("natrium osa: %s supported=%d object=%d path=%s access_errno=%d\n",
		    [key UTF8String], supported, value != nil, path ? path : "(null)", err);
		if ([key isEqualToString:@"pathCATasking"]) ok = path && path[0] == '/';
	}
	return ok;
}

int main(int argc, char **argv)
{
	if (argc < 2) return 2;
	report("natrium graphics: start %s pid=%d\n", argv[1], getpid());
	@autoreleasepool {
		@try {
			if (!strcmp(argv[1], "display")) return display() ? 0 : 1;
			if (!strcmp(argv[1], "graphics")) return graphics(argv[0]) ? 0 : 1;
			if (!strcmp(argv[1], "osa")) return osa_paths() ? 0 : 1;
			if (!strcmp(argv[1], "peer") && argc == 3) {
				IOSurfaceID sid = (IOSurfaceID)strtoul(argv[2], NULL, 10);
				IOSurfaceRef s = sid ? IOSurfaceLookup(sid) : NULL;
				int ok = verify(s, "peer");
				if (s) CFRelease(s);
				return ok ? 0 : 1;
			}
		} @catch (NSException *exception) {
			report("natrium graphics: %s exception=%s\n", argv[1], [[exception name] UTF8String]);
			return 3;
		}
	}
	return 2;
}
