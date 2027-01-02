/* Test original iOS graphics clients. Only the last, explicit "present"
 * mode submits a frame to the natrium diagnostic display driver. */
#import <Foundation/Foundation.h>
#include <CoreGraphics/CoreGraphics.h>
#include <IOSurface/IOSurfaceRef.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <mach/mach.h>
#include <mach/mach_time.h>
#include <dispatch/dispatch.h>
#include <spawn.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <sys/time.h>
#include <sys/sysctl.h>
#include <sys/stat.h>
#include <signal.h>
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

/* Match the physical panel aspect ratio; the driver scales the source to the
 * whole logical display (1125 x 2436) and then to the 1080 x 1920 panel. */
static IOSurfaceRef test_card(void)
{
	enum { W = 540, H = 960, Row = 2176 };
	NSDictionary *props = @{
		(NSString *)kIOSurfaceWidth: @(W), (NSString *)kIOSurfaceHeight: @(H),
		(NSString *)kIOSurfaceBytesPerElement: @4, (NSString *)kIOSurfaceBytesPerRow: @(Row),
		(NSString *)kIOSurfaceAllocSize: @(Row * H), (NSString *)kIOSurfacePixelFormat: @0x42475241
	};
	IOSurfaceRef s = IOSurfaceCreate((CFDictionaryRef)props);
	if (!s) return NULL;
	if (!IOSurfaceGetID(s) || IOSurfaceGetWidth(s) != W || IOSurfaceGetHeight(s) != H ||
	    IOSurfaceGetBytesPerRow(s) != Row || IOSurfaceGetAllocSize(s) < Row * H ||
	    IOSurfaceLock(s, 0, NULL) != KERN_SUCCESS) {
		CFRelease(s);
		return NULL;
	}
	void *base = IOSurfaceGetBaseAddress(s);
	CGColorSpaceRef rgb = CGColorSpaceCreateDeviceRGB();
	CGBitmapInfo format = (CGBitmapInfo)kCGImageAlphaPremultipliedFirst | kCGBitmapByteOrder32Little;
	CGContextRef ctx = base && rgb ? CGBitmapContextCreate(base, W, H, 8, Row, rgb, format) : NULL;
	if (ctx) {
		CGContextSetRGBFillColor(ctx, .03, .07, .13, 1);
		CGContextFillRect(ctx, CGRectMake(0, 0, W, H));
		CGContextSetRGBStrokeColor(ctx, .1, .88, .8, 1);
		CGContextSetLineWidth(ctx, 12);
		CGContextStrokeEllipseInRect(ctx, CGRectMake(130, 406, 280, 280));
		CGContextSetRGBStrokeColor(ctx, 1, 1, 1, 1);
		CGContextSetLineCap(ctx, kCGLineCapRound);
		CGContextSetLineJoin(ctx, kCGLineJoinRound);
		CGContextMoveToPoint(ctx, 208, 545);
		CGContextAddLineToPoint(ctx, 252, 501);
		CGContextAddLineToPoint(ctx, 339, 588);
		CGContextStrokePath(ctx);
		const CGFloat colors[][3] = {{1,.32,.28},{1,.8,.15},{.1,.88,.8},{.32,.58,1}};
		for (int i = 0; i < 4; ++i) {
			CGContextSetRGBFillColor(ctx, colors[i][0], colors[i][1], colors[i][2], 1);
			CGContextFillRect(ctx, CGRectMake(116 + i * 80, 248, 68, 28));
		}
		CGContextFlush(ctx);
		CGContextRelease(ctx);
	}
	if (rgb) CGColorSpaceRelease(rgb);
	if (IOSurfaceUnlock(s, 0, NULL) != KERN_SUCCESS || !ctx) {
		CFRelease(s);
		return NULL;
	}
	return s;
}

/* The swap layout and selectors are specific to MiniIOMobileFramebuffer.cpp
 * in the pinned natrium kernel. The caller owns the connection and card. */
typedef kern_return_t (*ScalarCall)(mach_port_t, uint32_t, const uint64_t *, uint32_t,
    uint64_t *, uint32_t *);
static int submit_card(void *io, ScalarCall scalar, mach_port_t client, const uint64_t *size)
{
	kern_return_t (*submit)(mach_port_t, uint32_t, const void *, size_t, void *, size_t *) =
	    dlsym(io, "IOConnectCallStructMethod");
	if (!submit || size[0] != 1125 || size[1] != 2436) return 0;
	IOSurfaceRef card = test_card();
	if (!card) {
		report("natrium graphics: card creation FAIL\n");
		return 0;
	}
	uint64_t token = 0;
	uint32_t count = 1;
	kern_return_t kr = scalar(client, 4, NULL, 0, &token, &count);
	uint32_t sid = IOSurfaceGetID(card);
	int valid = kr == KERN_SUCCESS && count == 1 && token && token <= UINT32_MAX;
	if (valid) {
		uint32_t swap[0x46c / 4] = {0};
		swap[0x50 / 4] = (uint32_t)token;
		swap[0x54 / 4] = sid;
		swap[0x64 / 4 + 2] = (uint32_t)IOSurfaceGetWidth(card);
		swap[0x64 / 4 + 3] = (uint32_t)IOSurfaceGetHeight(card);
		swap[0xa4 / 4] = 1;
		swap[0xc4 / 4 + 2] = (uint32_t)size[0];
		swap[0xc4 / 4 + 3] = (uint32_t)size[1];
		swap[0x104 / 4] = 1;
		kr = submit(client, 5, swap, sizeof(swap), NULL, NULL);
	}
	int ok = valid && kr == KERN_SUCCESS;
	report("natrium graphics: submit token=%llu surface=%u kr=%#x %s\n",
	    (unsigned long long)token, sid, (unsigned)kr, ok ? "PASS" : "FAIL");
	CFRelease(card);
	return ok;
}

static int display(int present)
{
	void *io = dlopen("/System/Library/Frameworks/IOKit.framework/IOKit", RTLD_LOCAL | RTLD_LAZY);
	if (!io) {
		report("natrium graphics: IOKit unavailable\n");
		return 0;
	}
	CFMutableDictionaryRef (*matching)(const char *) = dlsym(io, "IOServiceMatching");
	mach_port_t (*find)(mach_port_t, CFDictionaryRef) = dlsym(io, "IOServiceGetMatchingService");
	kern_return_t (*connect)(mach_port_t, task_t, uint32_t, mach_port_t *) = dlsym(io, "IOServiceOpen");
	ScalarCall scalar = dlsym(io, "IOConnectCallScalarMethod");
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
	}
	int ok = kr == KERN_SUCCESS && count == 2 && size[0] > 0 && size[1] > 0;
	report("natrium graphics: display service=%u kr=%#x size=%llu x %llu %s\n",
	    service, (unsigned)kr, (unsigned long long)size[0], (unsigned long long)size[1],
	    ok ? "PASS" : "FAIL");
	if (ok && present) ok = submit_card(io, scalar, client, size);
	if (client) disconnect(client);
	if (service) release(service);
	dlclose(io);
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

/* Use separate processes so a stalled display query cannot hide the context result. */
@protocol NatriumDisplay <NSObject>
+ (id)mainDisplay;
- (CGRect)bounds;
@end
@protocol NatriumContext <NSObject>
+ (id)remoteContextWithOptions:(NSDictionary *)options;
- (uint32_t)contextId;
- (void)invalidate;
@end

static int ca_client(int query_display)
{
	struct itimerval timer = { .it_value = { .tv_sec = 12 } };
	if (setitimer(ITIMER_REAL, &timer, NULL) != 0) {
		report("natrium CA: timer unavailable errno=%d\n", errno);
		return 0;
	}
	if (!dlopen("/System/Library/Frameworks/QuartzCore.framework/QuartzCore", RTLD_NOW | RTLD_LOCAL)) {
		report("natrium CA: QuartzCore load FAIL\n");
		return 0;
	}
	if (query_display) {
		Class<NatriumDisplay> cls = (Class<NatriumDisplay>)NSClassFromString(@"CADisplay");
		if (![cls respondsToSelector:@selector(mainDisplay)]) {
			report("natrium CA: mainDisplay unavailable\n");
			return 0;
		}
		report("natrium CA: requesting mainDisplay\n");
		id<NatriumDisplay> display = [cls mainDisplay];
		if (![display respondsToSelector:@selector(bounds)]) {
			report("natrium CA: mainDisplay object=%d bounds unavailable\n", display != nil);
			return 0;
		}
		CGRect rect = [display bounds];
		int ok = rect.size.width > 0 && rect.size.height > 0;
		report("natrium CA: display %.0fx%.0f %s\n", rect.size.width, rect.size.height, ok ? "PASS" : "FAIL");
		return ok;
	}
	Class<NatriumContext> cls = (Class<NatriumContext>)NSClassFromString(@"CAContext");
	if (![cls respondsToSelector:@selector(remoteContextWithOptions:)]) {
		report("natrium CA: remoteContextWithOptions unavailable\n");
		return 0;
	}
	report("natrium CA: requesting remote context\n");
	id<NatriumContext> context = [cls remoteContextWithOptions:@{}];
	uint32_t cid = [context respondsToSelector:@selector(contextId)] ? [context contextId] : 0;
	int ok = cid != 0 && cid != UINT32_MAX;
	report("natrium CA: remote object=%d id=%u %s\n", context != nil, (unsigned)cid, ok ? "PASS" : "FAIL");
	if ([context respondsToSelector:@selector(invalidate)]) [context invalidate];
	return ok;
}

@protocol NatriumCodableImage <NSObject>
+ (NSData *)dataRepresentationForImage:(CGImageRef)image error:(NSError **)error;
- (id)initFromSourceData:(NSData *)data scale:(double)scale error:(NSError **)error;
- (id)initWithCGImage:(CGImageRef)image scale:(double)scale error:(NSError **)error;
- (CGImageRef)CGImage;
@end

static void imageio_compare(CGImageRef image, const char *kind)
{
	void *io = dlopen("/System/Library/Frameworks/ImageIO.framework/ImageIO", RTLD_LAZY);
	if (!io) { report("natrium codec: %s ImageIO unavailable\n", kind); return; }
	CFTypeRef (*create)(CFMutableDataRef, CFStringRef, size_t, CFDictionaryRef) =
	    dlsym(io, "CGImageDestinationCreateWithData");
	void (*add)(CFTypeRef, CGImageRef, CFDictionaryRef) = dlsym(io, "CGImageDestinationAddImage");
	bool (*finish)(CFTypeRef) = dlsym(io, "CGImageDestinationFinalize");
	if (!create || !add || !finish) {
		report("natrium codec: %s ImageIO symbols missing\n", kind);
		return;
	}
	for (NSString *type in @[@"public.png", @"public.jpeg", @"public.heic"]) {
		CFMutableDataRef data = CFDataCreateMutable(NULL, 0);
		if (!data) return;
		CFTypeRef dest = create(data, (__bridge CFStringRef)type, 1, NULL);
		report("natrium codec: %s %s create=%d\n", kind, type.UTF8String, dest != NULL);
		if (dest) {
			add(dest, image, NULL);
			report("natrium codec: %s %s add returned bytes=%ld\n", kind, type.UTF8String,
			    (long)CFDataGetLength(data));
			int ok = finish(dest);
			report("natrium codec: %s %s finalize=%d bytes=%ld\n", kind, type.UTF8String,
			    ok, (long)CFDataGetLength(data));
			CFRelease(dest);
		}
		CFRelease(data);
	}
}

/* Compare a file-backed PNG and a generated bitmap without submitting a frame. */
static int image_roundtrip(Class cls, id<NatriumCodableImage> source, const char *kind)
{
	CGImageRef before = [source CGImage];
	if (!before) return 0;
	NSError *error = nil;
	NSData *archive = [NSKeyedArchiver archivedDataWithRootObject:source
	    requiringSecureCoding:YES error:&error];
	report("natrium codec: %s archive=%lu error=%ld\n", kind, (unsigned long)archive.length, (long)error.code);
	if (!archive) return 0;
	error = nil;
	id<NatriumCodableImage> copy = [NSKeyedUnarchiver unarchivedObjectOfClass:cls fromData:archive error:&error];
	CGImageRef after = [copy CGImage];
	int ok = after && CGImageGetWidth(before) == CGImageGetWidth(after) &&
	    CGImageGetHeight(before) == CGImageGetHeight(after);
	report("natrium codec: %s decoded=%d error=%ld dimensions=%s\n", kind,
	    after != NULL, (long)error.code, ok ? "PASS" : "FAIL");
	return ok;
}

/* Registration is confined to this short-lived probe. Use the same codec
 * registration interface as the project's camera compatibility component. */
static int register_software_hevc(void)
{
	void *vt = dlopen("/System/Library/Frameworks/VideoToolbox.framework/VideoToolbox",
	    RTLD_NOW | RTLD_GLOBAL);
	void *codec = dlopen("/System/Library/VideoCodecs/VCPHEVC.videocodec", RTLD_NOW | RTLD_LOCAL);
	void *create = codec ? dlsym(codec, "HEVCVideoEncoder_CreateInstance") : NULL;
	int (*reg)(uint32_t, CFDictionaryRef, void *) = vt ? dlsym(vt, "VTRegisterVideoEncoderWithInfo") : NULL;
	CFStringRef *identifier = vt ? dlsym(vt, "kVTVideoEncoderList_EncoderID") : NULL;
	CFStringRef *name = vt ? dlsym(vt, "kVTVideoEncoderList_EncoderName") : NULL;
	CFStringRef *hardware = vt ? dlsym(vt, "kVTVideoEncoderList_IsHardwareAccelerated") : NULL;
	report("natrium codec: vt=%d vcp=%d create=%d register=%d keys=%d\n",
	    vt != NULL, codec != NULL, create != NULL, reg != NULL, identifier && name && hardware);
	if (!create || !reg || !identifier || !name || !hardware || !*identifier || !*name || !*hardware) return 0;
	NSDictionary *info = @{(NSString *)*identifier: @"com.apple.videotoolbox.videoencoder.hevc.vcp",
	    (NSString *)*name: @"HEVC (VCPHEVC, software)", (NSString *)*hardware: @NO};
	int status = reg(0x68766331, (CFDictionaryRef)info, create);
	report("natrium codec: software HEVC registration status=%d\n", status);
	return status == 0;
}

static int image_codec(int software)
{
	if (software && !register_software_hevc()) return 0;
	void *pb = dlopen("/System/Library/PrivateFrameworks/PaperBoardUI.framework/PaperBoardUI",
	    RTLD_LAZY | RTLD_LOCAL);
	Class cls = pb ? NSClassFromString(@"PBUICodableImage") : Nil;
	NSData *png = [NSData dataWithContentsOfFile:
	    @"/System/Library/PrivateFrameworks/PaperBoardUI.framework/WallpaperLuminanceMap.png"];
	report("natrium codec: framework=%d class=%d png=%lu\n", pb != NULL, cls != Nil, (unsigned long)png.length);
	if (!cls || ![cls instancesRespondToSelector:@selector(CGImage)] ||
	    ![cls instancesRespondToSelector:@selector(initFromSourceData:scale:error:)] ||
	    ![cls instancesRespondToSelector:@selector(initWithCGImage:scale:error:)]) return 0;
	int fileOK = 0, bitmapOK = 0;
	@try {
		NSError *error = nil;
		id<NatriumCodableImage> obj = [(id<NatriumCodableImage>)[cls alloc] initFromSourceData:png scale:1.0 error:&error];
		report("natrium codec: png init=%d error=%ld\n", obj != nil, (long)error.code);
		fileOK = image_roundtrip(cls, obj, "png");
	} @catch (NSException *e) {
		report("natrium codec: png exception=%s\n", e.name.UTF8String);
	}
	CGColorSpaceRef color = CGColorSpaceCreateDeviceRGB();
	CGContextRef ctx = color ? CGBitmapContextCreate(NULL, 64, 64, 8, 256, color,
	    (CGBitmapInfo)kCGImageAlphaPremultipliedFirst | kCGBitmapByteOrder32Little) : NULL;
	if (color) CGColorSpaceRelease(color);
	if (!ctx) return 0;
	CGContextSetRGBFillColor(ctx, 0, 0, 0, 1);
	CGContextFillRect(ctx, CGRectMake(0, 0, 64, 64));
	CGImageRef image = CGBitmapContextCreateImage(ctx);
	CGContextRelease(ctx);
	if (!image) return 0;
	NSError *error = nil;
	id<NatriumCodableImage> obj = [(id<NatriumCodableImage>)[cls alloc] initWithCGImage:image scale:1.0 error:&error];
	report("natrium codec: bitmap init=%d error=%ld\n", obj != nil, (long)error.code);
	const char *kind = software ? "bitmap-vcp" : "bitmap";
	bitmapOK = image_roundtrip(cls, obj, kind);
	if ([cls respondsToSelector:@selector(dataRepresentationForImage:error:)]) {
		error = nil;
		NSData *encoded = [(Class<NatriumCodableImage>)cls dataRepresentationForImage:image error:&error];
		report("natrium codec: %s encoded=%lu domain=%s code=%ld\n", kind,
		    (unsigned long)encoded.length, error ? error.domain.UTF8String : "-", (long)error.code);
	}
	imageio_compare(image, kind);
	CGImageRelease(image);
	return fileOK && bitmapOK;
}

/* One physical reader for Home and the ten F12 slots. */
struct home_callbacks {
	uint64_t version;
	void (*notify)(void *, void *, void *, uint32_t, CFDictionaryRef);
	Boolean (*set)(void *, void *, void *, CFStringRef, CFTypeRef);
	CFTypeRef (*copy)(void *, void *, void *, CFStringRef);
	void (*unused[3])(void);
};
struct home_state { CFDictionaryRef props; int opened; int screen; };
static int trace_fd = -1;
static void home_trace(uint32_t stage, uint32_t value)
{
	/* Diagnostic record, never a touch or a key. */
	const struct { uint64_t time; uint32_t type,tag,stage,value; } record =
	    {0,0,0x4e484f4d,stage,value};
	if (trace_fd >= 0 && write(trace_fd,&record,sizeof(record)) == (ssize_t)sizeof(record)) return;
	report("natrium home: stage=%u value=%u\n",stage,value);
}
/* Read-only LaunchServices observations. No app launch, registration or database writes. */
@protocol NatriumAppProxy <NSObject>
+ (id)applicationProxyForIdentifier:(NSString *)identifier;
- (BOOL)isInstalled;
- (NSString *)bundleIdentifier;
- (NSURL *)bundleURL;
- (NSString *)applicationType;
@end

static void setup_note(unsigned kind, unsigned value)
{
	home_trace(0,(kind<<16)|(value&65535u));
}

static void setup_lookup(Class<NatriumAppProxy> cls, NSString *identifier, unsigned kind)
{
	unsigned bits=0;
	@try {
		id<NatriumAppProxy> proxy=[cls applicationProxyForIdentifier:identifier];
		if (proxy) bits|=1;
		if ([proxy respondsToSelector:@selector(isInstalled)]) {
			bits|=2;
			if ([proxy isInstalled]) bits|=4;
		}
		if ([proxy respondsToSelector:@selector(bundleIdentifier)] &&
		    [[proxy bundleIdentifier] isEqualToString:identifier]) bits|=8;
		if ([proxy respondsToSelector:@selector(bundleURL)]) {
			NSURL *url=[proxy bundleURL];
			if ([url isFileURL]) {
				bits|=16;
				NSString *path=[url path];
				if ([path isEqualToString:@"/Applications/Setup.app"]) bits|=32;
				if ([path isEqualToString:@"/System/Applications/Setup.app"]) bits|=64;
				if (access([path fileSystemRepresentation],R_OK)==0) bits|=128;
			}
		}
		if ([proxy respondsToSelector:@selector(applicationType)] &&
		    [[proxy applicationType] isEqualToString:@"System"]) bits|=256;
	} @catch (NSException *e) { (void)e; bits|=512; }
	setup_note(kind,bits);
}

static int setup_query(void)
{
	trace_fd=open("/dev/hakios-touch",O_WRONLY);
	struct stat alias, resolved;
	unsigned bits=0;
	if (lstat("/Applications",&alias)==0 && S_ISLNK(alias.st_mode)) bits|=1;
	if (stat("/Applications/Setup.app",&alias)==0 && S_ISDIR(alias.st_mode)) bits|=2;
	if (access("/Applications/Setup.app/Setup",X_OK)==0) bits|=4;
	if (access("/Applications/Setup.app/Info.plist",R_OK)==0) bits|=8;
	if ((bits&2) && stat("/System/Applications/Setup.app",&resolved)==0 &&
	    alias.st_dev==resolved.st_dev && alias.st_ino==resolved.st_ino) bits|=16;
	if (access("/System/Library/PrivateFrameworks/SetupAssistant.framework/budd",X_OK)==0) bits|=32;
	setup_note(1,bits);
	void *core=dlopen("/System/Library/Frameworks/CoreServices.framework/CoreServices",RTLD_LOCAL|RTLD_LAZY);
	Class<NatriumAppProxy> cls=(Class<NatriumAppProxy>)NSClassFromString(@"LSApplicationProxy");
	BOOL ready=[cls respondsToSelector:@selector(applicationProxyForIdentifier:)];
	setup_note(2,(core?1:0)|(cls?2:0)|(ready?4:0));
	if (!ready) return 2;
	setup_lookup(cls,@"com.apple.purplebuddy",3);
	setup_lookup(cls,@"com.apple.springboard",4);
	setup_lookup(cls,@"org.hakios.natrium.absent-control",5);
	return 0;
}

static int setup_watch(void)
{
	trace_fd=open("/dev/hakios-touch",O_WRONLY);
	int (*list)(void *,int)=dlsym(RTLD_DEFAULT,"proc_listallpids");
	int (*name)(int,void *,uint32_t)=dlsym(RTLD_DEFAULT,"proc_name");
	setup_note(6,(list?1:0)|(name?2:0));
	pid_t child=0;
	unsigned last=0xffff, observations=0;
	for (unsigned tick=0;tick<550;tick++) {
		if (tick==15 || tick==160 || tick==400) {
			char *args[]={"/bin/natrium-graphics-probe","setup-query",NULL};
			setup_note(7,tick);
			int rc=posix_spawn(&child,args[0],NULL,NULL,args,environ);
			if (rc) { child=0; setup_note(8,(unsigned)rc); }
		}
		if (child>0) {
			int status=0;
			pid_t got=waitpid(child,&status,WNOHANG);
			if (got==child) {
				setup_note(9,WIFEXITED(status)?(unsigned)WEXITSTATUS(status):256u);
				child=0;
			} else if (got<0 && errno!=EINTR) {
				child=0; setup_note(9,257);
			} else if (tick==45 || tick==190 || tick==430) {
				(void)kill(child,SIGKILL);
				setup_note(9,258);
			}
		}
		if (list && name) {
			pid_t ids[256]={0};
			int count=list(ids,sizeof(ids));
			unsigned seen=0;
			for (int i=0;i<count && i<256;i++) {
				char command[64]={0};
				if (ids[i]<=0 || name(ids[i],command,sizeof(command))<=0) continue;
				if (!strcmp(command,"SpringBoard")) seen|=1;
				if (!strcmp(command,"lsd")) seen|=2;
				if (!strcmp(command,"Setup")) seen|=4;
				if (!strcmp(command,"budd")) seen|=8;
			}
			if (count>=256) seen|=16;
			if (count<=0) seen|=32;
			if (seen!=last && observations<40) {
				setup_note(10,seen); last=seen; observations++;
			}
		}
		sleep(1);
	}
	setup_note(11,observations);
	return 0;
}

/* Only report comparisons for public model properties. Never query unit IDs. */
static int identity_probe(void)
{
	trace_fd = open("/dev/hakios-touch",O_WRONLY);
	char machine[64] = {0};
	size_t size = sizeof(machine);
	int matched = sysctlbyname("hw.machine",machine,&size,NULL,0)==0 &&
	    size==sizeof("iPhone10,3") && !memcmp(machine,"iPhone10,3",size);
	home_trace(23,matched);
	void *lib = dlopen("/usr/lib/libMobileGestalt.dylib",RTLD_LAZY);
	CFTypeRef (*answer)(CFStringRef) = lib ? dlsym(lib,"MGCopyAnswer") : NULL;
	home_trace(24,answer ? 2 : lib ? 1 : 0);
	if (!answer) return 1;
	CFStringRef keys[] = {CFSTR("DeviceClass"), CFSTR("ProductType"), CFSTR("HWModelStr")};
	CFStringRef expected[] = {CFSTR("iPhone"), CFSTR("iPhone10,3"), CFSTR("D22AP")};
	for (unsigned i=0;i<3;i++) {
		CFTypeRef value = answer(keys[i]);
		unsigned code = !value ? 0 : CFEqual(value,expected[i]) ? 1 : CFEqual(value,CFSTR("iPod")) ? 2 : 3;
		home_trace(25+i,code);
		if (value) CFRelease(value);
		matched &= code==1;
	}
	return matched ? 0 : 1;
}
@protocol NatriumKitImage
+ (id)kitImageNamed:(NSString *)name;
+ (id)imageNamed:(NSString *)name inBundle:(NSBundle *)bundle compatibleWithTraitCollection:(id)traits;
- (CGImageRef)CGImage;
@end
static void map_result(unsigned stage, id<NatriumKitImage> image)
{
	CGImageRef cg = image ? [image CGImage] : NULL;
	home_trace(stage,!image ? 0 : !cg ? 1 :
	    CGImageGetWidth(cg)==256 && CGImageGetHeight(cg)==1 ? 3 : 2);
}
static int artwork_probe(void)
{
	trace_fd = open("/dev/hakios-touch",O_WRONLY);
	NSString *path = @"/System/Library/PrivateFrameworks/UIKitCore.framework/Artwork.bundle";
	NSBundle *bundle = [NSBundle bundleWithPath:path];
	home_trace(28,(bundle?1:0)|([bundle pathForResource:@"Assets" ofType:@"car"]?2:0)|
	    ([bundle executablePath]?4:0));
	void *kit = dlopen("/System/Library/Frameworks/UIKit.framework/UIKit",RTLD_LAZY);
	Class<NatriumKitImage> cls = (Class<NatriumKitImage>)NSClassFromString(@"UIImage");
	home_trace(29,(kit?1:0)|(cls?2:0));
	if (!cls) return 1;
	NSString *name = @"UICoverSheetButtonLuminanceMap";
	@try { map_result(30,[cls kitImageNamed:name]); }
	@catch (NSException *e) { (void)e; home_trace(30,4); }
	if (bundle) {
		@try { map_result(31,[cls imageNamed:name inBundle:bundle compatibleWithTraitCollection:nil]); }
		@catch (NSException *e) { (void)e; home_trace(31,4); }
	}
	return 0;
}
static void home_notify(void *a, void *b, void *c, uint32_t n, CFDictionaryRef d)
{
	(void)a; (void)b; (void)c; (void)n; (void)d;
}
static Boolean home_set(void *a, void *b, void *c, CFStringRef key, CFTypeRef value)
{
	(void)a; (void)c;
	if (key && value && CFEqual(key, CFSTR("DeviceOpenedByEventSystem")) &&
	    CFGetTypeID(value) == CFBooleanGetTypeID()) {
		__atomic_store_n(&((struct home_state *)b)->opened, CFBooleanGetValue(value), __ATOMIC_RELEASE);
		home_trace(((struct home_state *)b)->screen ? 32 : 6,CFBooleanGetValue(value));
		report("natrium home: opened=%d\n", CFBooleanGetValue(value));
	}
	return true;
}
static CFTypeRef home_copy(void *a, void *b, void *c, CFStringRef key)
{
	(void)a; (void)c;
	CFTypeRef value = key ? CFDictionaryGetValue(((struct home_state *)b)->props, key) : NULL;
	return value ? CFRetain(value) : NULL;
}
static struct home_state *ready_state;
static void *ready_service;
static CFTypeRef (*make_key)(CFAllocatorRef,uint64_t,uint32_t,uint32_t,Boolean,uint32_t);
static void (*mark_key)(CFTypeRef,uint32_t,CFIndex);
static Boolean (*send_key)(void *,CFTypeRef);
static struct home_state *screen_state;
static void *screen_service;
static CFTypeRef (*new_hand)(CFAllocatorRef,uint64_t,uint32_t,uint32_t,uint32_t,uint32_t,uint32_t,
    double,double,double,double,double,double,Boolean,Boolean,uint32_t);
static CFTypeRef (*new_finger)(CFAllocatorRef,uint64_t,uint32_t,uint32_t,uint32_t,
    double,double,double,double,double,Boolean,Boolean,uint32_t);
static void (*append_finger)(CFTypeRef,CFTypeRef,uint32_t);

struct contact { double x,y; int down,edge,bottom,moved; };
static void physical_touch(uint64_t time,uint32_t type,uint32_t slot,uint32_t x,uint32_t y)
{
	static struct contact slots[10];
	static unsigned reports;
	static int forwarding;
	if (slot>=10 || x>65535 || y>65535 || type<1 || type>3) return;
	struct contact *c=&slots[slot];
	if ((type==1)==!!c->down) return;
	int before=0;
	for (unsigned i=0;i<10;i++) before+=slots[i].down;
	c->x=x/65535.0;
	c->y=y/65535.0;
	c->down=type!=3;
	struct home_state *state=__atomic_load_n(&screen_state,__ATOMIC_ACQUIRE);
	int open=state && __atomic_load_n(&state->opened,__ATOMIC_ACQUIRE);
	if (type==1) {
		c->bottom=c->y>=778.0/812;
		c->edge=c->bottom || c->y<=16.0/812 || c->x<=16.0/375 || c->x>=359.0/375;
		c->moved=0;
		if (!before) forwarding=open;
	}
	int first_move=type==2 && !c->moved;
	if (type==2) c->moved=1;
	int after=before+(type==1)-(type==3);
	/* Never replay a contact that began before the service opened. */
	if (!open) forwarding=0;
	unsigned status=0;
	if (forwarding) {
		unsigned change=type==2 ? 4 : 3;
		CFTypeRef hand=new_hand(NULL,time,3,0,0,change&~1u,0,c->x,c->y,0,0,0,0,after!=0,after!=0,0);
		int complete=hand!=NULL;
		if (hand) {
			mark_key(hand,0xb0019,1);
			mark_key(hand,4,1);
			for (unsigned i=0;i<10;i++) {
				const struct contact *p=&slots[i];
				if (!p->down && i!=slot) continue;
				unsigned mask=(i==slot ? change : 0) | (p->edge ? 0x800 : 0);
				CFTypeRef finger=new_finger(NULL,time,i+1,i+2,mask,p->x,p->y,0,p->down,0,p->down,p->down,0);
				if (!finger) { complete=0; break; }
				mark_key(finger,0xb0019,1);
				append_finger(hand,finger,0);
				CFRelease(finger);
			}
			status=complete ? (send_key(screen_service,hand) ? 1 : 2) : 3;
			CFRelease(hand);
		} else status=3;
		if (status>1) forwarding=0;
	}
	if (reports<96 && (type!=2 || first_move || status>1)) {
		/* Phase, bottom origin, dispatch result, multiple contacts. No coordinates. */
		home_trace(32,16u | type | (c->bottom?4:0) | (status<<5) | (before>1 || after>1 ? 8:0));
		reports++;
	}
}
static int register_home(void)
{
	void *io = dlopen("/System/Library/Frameworks/IOKit.framework/IOKit", RTLD_LAZY);
	home_trace(2,io != NULL);
	if (!io) { report("natrium home: IOKit unavailable\n"); return 1; }
	void *(*client)(CFAllocatorRef,int,CFDictionaryRef) = dlsym(io,"IOHIDEventSystemClientCreateWithType");
	void (*schedule)(void *,dispatch_queue_t) = dlsym(io,"IOHIDEventSystemClientScheduleWithDispatchQueue");
	void *(*create)(void *,CFDictionaryRef,const struct home_callbacks *,void *,void *) =
	    dlsym(io,"IOHIDVirtualServiceClientCreateWithCallbacks");
	CFTypeRef (*key)(CFAllocatorRef,uint64_t,uint32_t,uint32_t,Boolean,uint32_t) =
	    dlsym(io,"IOHIDEventCreateKeyboardEvent");
	void (*set)(CFTypeRef,uint32_t,CFIndex) = dlsym(io,"IOHIDEventSetIntegerValue");
	Boolean (*send)(void *,CFTypeRef) = dlsym(io,"IOHIDVirtualServiceClientDispatchEvent");
	Boolean (*remove_service)(void *) = dlsym(io,"IOHIDVirtualServiceClientRemove");
	home_trace(3,(client?1:0)|(schedule?2:0)|(create?4:0)|(key?8:0)|(set?16:0)|(send?32:0)|(remove_service?64:0));
	if (!client || !schedule || !create || !key || !set || !send) {
		report("natrium home: symbols %d%d%d%d%d%d\n", !!client,!!schedule,!!create,!!key,!!set,!!send);
		return 1;
	}
	static const struct home_callbacks callbacks = {2,home_notify,home_set,home_copy,{NULL,NULL,NULL}};
	new_hand=dlsym(io,"IOHIDEventCreateDigitizerEvent");
	new_finger=dlsym(io,"IOHIDEventCreateDigitizerFingerEvent");
	append_finger=dlsym(io,"IOHIDEventAppendEvent");
	mark_key=set;
	send_key=send;
	static struct home_state screen;
	screen.screen=1;
	screen.props=CFRetain((CFDictionaryRef)@{@"PrimaryUsagePage":@13,@"PrimaryUsage":@4,
	    @"DeviceUsagePage":@13,@"DeviceUsage":@4,@"DisplayIntegrated":@YES,@"Built-In":@YES,
	    @"DeviceUsagePairs":@[@{@"DeviceUsagePage":@13,@"DeviceUsage":@4}],
	    @"Transport":@"I2C",@"Product":@"Natrium Touch",@"Manufacturer":@"HakiOS",
	    @"VendorID":@0,@"ProductID":@1});
	NSDictionary *props = @{@"PrimaryUsagePage":@12,@"PrimaryUsage":@1,@"DeviceUsagePage":@12,
	    @"DeviceUsage":@1,@"DeviceUsagePairs":@[@{@"DeviceUsagePage":@12,@"DeviceUsage":@1}],
	    @"Built-In":@YES,@"Product":@"Natrium Home",@"Manufacturer":@"HakiOS",
	    @"Transport":@"I2C",@"VendorID":@0,@"ProductID":@0};
	CFArrayRef (*services)(void *) = dlsym(io,"IOHIDEventSystemClientCopyServices");
	void *service = NULL;
	static struct home_state states[2];
	struct home_state *active = NULL;
	for (int i=0; i<2 && !active; i++) {
		int type = 4-(i%2);
		if (i) sleep(60);
		home_trace(4,type);
		void *system = client(NULL,type,NULL);
		if (!system) { home_trace(5,0); continue; }
		dispatch_queue_t queue = dispatch_queue_create("natrium.home",NULL);
		schedule(system,queue);
		sleep(2);
		if (!screen_service && new_hand && new_finger && append_finger) {
			screen_service=create(system,screen.props,&callbacks,NULL,&screen);
			home_trace(32,screen_service ? 3 : 2);
			if (screen_service) {
				CFRetain(system);
				__atomic_store_n(&screen_state,&screen,__ATOMIC_RELEASE);
			}
		} else if (!screen_service) home_trace(32,4);
		if (services && type==3) {
			CFArrayRef list = services(system);
			home_trace(19,list ? (uint32_t)CFArrayGetCount(list)+1 : 0);
			if (list) CFRelease(list);
		}
		states[i].props = CFRetain((CFDictionaryRef)props);
		errno=0;
		service = create(system,(CFDictionaryRef)props,&callbacks,NULL,&states[i]);
		if (!service) home_trace(20,errno);
		home_trace(5,service ? 2 : 1);
		report("natrium home: type=%d service=%d\n",type,service != NULL);
		if (!service) { CFRelease(system); continue; }
		for (int j=0; j<80 && !__atomic_load_n(&states[i].opened,__ATOMIC_ACQUIRE); ++j) usleep(100000);
		if (__atomic_load_n(&states[i].opened,__ATOMIC_ACQUIRE)) { active=&states[i]; break; }
		home_trace(7,i+1);
		if (!remove_service || !remove_service(service)) break;
		CFRelease(service);
		CFRelease(system);
		service=NULL;
	}
	if (!active) { home_trace(8,0); return 1; }
	make_key=key;
	ready_service=service;
	__atomic_store_n(&ready_state,active,__ATOMIC_RELEASE);
	return 0;
}
static void home_worker(void *context)
{
	(void)context;
	@autoreleasepool {
		@try { (void)register_home(); }
		@catch (NSException *exception) { (void)exception; home_trace(21,1); }
	}
}
static int home_bridge(void)
{
	trace_fd = open("/dev/hakios-touch",O_WRONLY);
	home_trace(1,getuid());
	int fd = open("/dev/hakios-touch",O_RDONLY);
	home_trace(9,fd<0 ? (uint32_t)errno : 0);
	if (fd < 0) { report("natrium home: device errno=%d\n",errno); return 1; }
	struct { uint64_t time; uint32_t type,button,x,y; } sample;
	uint64_t start = mach_absolute_time();
	dispatch_async_f(dispatch_queue_create("natrium.home.registration",NULL),NULL,home_worker);
	int held = 0;
	report("natrium home: physical input ready\n");
	for (;;) {
		ssize_t n = read(fd,&sample,sizeof(sample));
		if (n<0 && errno==EINTR) continue;
		if (n!=(ssize_t)sizeof(sample)) { home_trace(10,n<0 ? (uint32_t)errno : 0); break; }
		if (sample.time < start) continue;
		if (sample.type>=1 && sample.type<=3) {
			physical_touch(sample.time,sample.type,sample.button,sample.x,sample.y);
			continue;
		}
		if (sample.button!=4 || (sample.type!=4 && sample.type!=5)) continue;
		int down = sample.type==4;
		home_trace(11,sample.type);
		struct home_state *active = __atomic_load_n(&ready_state,__ATOMIC_ACQUIRE);
		if (!active) { home_trace(22,sample.type); continue; }
		if (held==down) continue;
		if (!__atomic_load_n(&active->opened,__ATOMIC_ACQUIRE)) { home_trace(12,0); continue; }
		CFTypeRef event = make_key(NULL,sample.time,0x0c,0x40,down,0);
		if (!event) { home_trace(13,0); continue; }
		mark_key(event,4,1);
		Boolean ok = send_key(ready_service,event);
		home_trace(14,(down?2:0)|(ok?1:0));
		CFRelease(event);
		report("natrium home: %s dispatch=%d\n",down?"down":"up",ok);
		if (!ok) continue;
		held=down;
	}
	close(fd);
	return 1;
}

int main(int argc, char **argv)
{
	if (argc < 2) return 2;
	report("natrium graphics: start %s pid=%d\n", argv[1], getpid());
	@autoreleasepool {
		@try {
			if (!strcmp(argv[1], "setup-query")) return setup_query();
			if (!strcmp(argv[1], "setup-watch")) return setup_watch();
			if (!strcmp(argv[1], "home")) return home_bridge();
			if (!strcmp(argv[1], "identity")) return identity_probe();
			if (!strcmp(argv[1], "artwork")) return artwork_probe();
			if (!strcmp(argv[1], "ca-display") || !strcmp(argv[1], "ca-display-late")) return ca_client(1) ? 0 : 1;
			if (!strcmp(argv[1], "ca-context") || !strcmp(argv[1], "ca-context-late")) return ca_client(0) ? 0 : 1;
			if (!strcmp(argv[1], "display")) return display(0) ? 0 : 1;
			if (!strcmp(argv[1], "present")) return display(1) ? 0 : 1;
			if (!strcmp(argv[1], "graphics")) return graphics(argv[0]) ? 0 : 1;
			if (!strcmp(argv[1], "osa")) return osa_paths() ? 0 : 1;
			if (!strcmp(argv[1], "image-codec")) return image_codec(0) ? 0 : 1;
			if (!strcmp(argv[1], "image-codec-vcp")) return image_codec(1) ? 0 : 1;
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
