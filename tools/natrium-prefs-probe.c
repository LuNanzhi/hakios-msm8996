/*
 * A small original-framework client for the natrium diagnostics image: ask CoreFoundation
 * to store one preference through the original cfprefsd, then read it back in a fresh process.
 */
#include <CoreFoundation/CoreFoundation.h>
#include <dlfcn.h>
#include <dns_sd.h>
#include <errno.h>
#include <fcntl.h>
#include <mach/mach.h>
#include <mach/mach_traps.h>
#include <mach/task.h>
#include <mach/task_special_ports.h>
#include <stdio.h>
#include <string.h>
#include <sys/select.h>
#include <time.h>
#include <unistd.h>

extern mach_port_t bootstrap_port;
extern kern_return_t bootstrap_look_up(mach_port_t bp, const char *service_name,
    mach_port_t *service_port);
extern CFNotificationCenterRef CFNotificationCenterGetDistributedCenter(void);

static void out(const char *text);

static void
try_launchd_bootstrap(void)
{
	char line[192];
	mach_port_t mine = MACH_PORT_NULL;
	kern_return_t kr = task_get_bootstrap_port(mach_task_self(), &mine);

	snprintf(line, sizeof(line), "natrium prefs probe: bootstrap mine=%u kr=%d global=%u\n",
	    (unsigned)mine, (int)kr, (unsigned)bootstrap_port);
	out(line);
	mach_port_t task1 = MACH_PORT_NULL;
	kr = task_for_pid(mach_task_self(), 1, &task1);
	snprintf(line, sizeof(line), "natrium prefs probe: task_for_pid(1) kr=%d port=%u\n",
	    (int)kr, (unsigned)task1);
	out(line);
	if (kr == KERN_SUCCESS && task1 != MACH_PORT_NULL) {
		mach_port_t lbp = MACH_PORT_NULL;
		kr = task_get_special_port(task1, TASK_BOOTSTRAP_PORT, &lbp);
		snprintf(line, sizeof(line),
		    "natrium prefs probe: launchd bootstrap kr=%d port=%u\n",
		    (int)kr, (unsigned)lbp);
		out(line);
		if (kr == KERN_SUCCESS && lbp != MACH_PORT_NULL) {
			kern_return_t set = task_set_bootstrap_port(mach_task_self(), lbp);
			bootstrap_port = lbp;
			snprintf(line, sizeof(line),
			    "natrium prefs probe: set bootstrap kr=%d global=%u\n",
			    (int)set, (unsigned)bootstrap_port);
			out(line);
		}
		mach_port_deallocate(mach_task_self(), task1);
	}
	mach_port_t sp = MACH_PORT_NULL;
	kr = bootstrap_look_up(bootstrap_port, "com.apple.system.notification_center", &sp);
	snprintf(line, sizeof(line),
	    "natrium prefs probe: bootstrap_look_up notification_center kr=%d port=%u\n",
	    (int)kr, (unsigned)sp);
	out(line);
	if (sp != MACH_PORT_NULL) {
		mach_port_deallocate(mach_task_self(), sp);
	}
}

static void
out(const char *text)
{
	int fd = open("/dev/console", O_WRONLY);

	if (fd >= 0) {
		(void)write(fd, text, strlen(text));
		close(fd);
	}
}

static int
value_matches(CFPropertyListRef readback, const char *expected)
{
	char stored[96];

	if (readback == NULL || CFGetTypeID(readback) != CFStringGetTypeID()) {
		return 0;
	}
	if (!CFStringGetCString((CFStringRef)readback, stored, sizeof(stored),
	        kCFStringEncodingUTF8)) {
		return 0;
	}
	return strcmp(stored, expected) == 0;
}

static void
show_readback(const char *tag, CFPropertyListRef readback)
{
	char stored[96] = "(null)";
	char line[224];

	if (readback != NULL && CFGetTypeID(readback) == CFStringGetTypeID()) {
		if (!CFStringGetCString((CFStringRef)readback, stored, sizeof(stored),
		        kCFStringEncodingUTF8)) {
			strcpy(stored, "(unprintable)");
		}
	} else if (readback != NULL) {
		strcpy(stored, "(non-string)");
	}
	snprintf(line, sizeof(line), "natrium prefs probe: %s readback=%s\n", tag, stored);
	out(line);
}

static int
write_case(const char *tag, CFStringRef app, CFStringRef key, CFStringRef value,
    CFStringRef user, CFStringRef host, const char *expected, int *sync_ok)
{
	CFPreferencesSetValue(key, value, app, user, host);
	Boolean synchronized = CFPreferencesSynchronize(app, user, host);
	CFPropertyListRef readback = CFPreferencesCopyValue(key, app, user, host);
	int ok = value_matches(readback, expected);

	if (synchronized) {
		*sync_ok = 1;
	}
	show_readback(tag, readback);
	char line[128];
	snprintf(line, sizeof(line), "natrium prefs probe: %s sync=%d match=%d\n",
	    tag, synchronized ? 1 : 0, ok);
	out(line);
	if (readback != NULL) {
		CFRelease(readback);
	}
	return ok;
}

static int
read_case(const char *tag, CFStringRef app, CFStringRef key,
    CFStringRef user, CFStringRef host, const char *expected)
{
	CFPropertyListRef readback = CFPreferencesCopyValue(key, app, user, host);
	int ok = value_matches(readback, expected);

	show_readback(tag, readback);
	if (readback != NULL) {
		CFRelease(readback);
	}
	return ok;
}

static volatile int distnote_received;

static void
distnote_callback(CFNotificationCenterRef center, void *observer, CFNotificationName name,
    const void *object, CFDictionaryRef user_info)
{
	(void)center;
	(void)observer;
	(void)name;
	(void)object;
	(void)user_info;
	distnote_received = 1;
}

static int
distnote_case(void)
{
	CFNotificationCenterRef center = CFNotificationCenterGetDistributedCenter();
	CFStringRef name = CFSTR("org.hakios.natrium.distnote.test");

	if (center == NULL) {
		out("natrium distnote probe: no distributed center FAIL\n");
		return 0;
	}
	CFNotificationCenterAddObserver(center, NULL, distnote_callback, name, NULL,
	    CFNotificationSuspensionBehaviorDeliverImmediately);
	CFNotificationCenterPostNotification(center, name, NULL, NULL, true);
	for (int i = 0; i < 100 && !distnote_received; i++) {
		CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.1, false);
	}
	CFNotificationCenterRemoveObserver(center, NULL, name, NULL);
	out(distnote_received ? "natrium distnote probe: post and receive PASS\n" :
	    "natrium distnote probe: post and receive FAIL\n");
	return distnote_received;
}

static void
service_lookup(const char *name)
{
	CFStringRef service = CFStringCreateWithCString(kCFAllocatorDefault, name,
	    kCFStringEncodingUTF8);
	CFMessagePortRef port = service ? CFMessagePortCreateRemote(kCFAllocatorDefault, service) : NULL;
	char line[192];

	snprintf(line, sizeof(line), "natrium prefs probe: service %s %s\n", name,
	    port != NULL ? "found" : "missing");
	out(line);
	if (port != NULL) {
		CFRelease(port);
	}
	if (service != NULL) {
		CFRelease(service);
	}
}

static int
configd_case(void)
{
	/* These are private iOS runtime APIs, not public iOS SDK interfaces. */
	typedef const struct __SCDynamicStore *StoreRef;
	typedef void (*StoreCallback)(StoreRef, CFArrayRef, void *);
	typedef StoreRef (*CreateStore)(CFAllocatorRef, CFStringRef, StoreCallback, void *);
	typedef CFArrayRef (*CopyKeys)(StoreRef, CFStringRef);
	void *framework = dlopen(
	    "/System/Library/Frameworks/SystemConfiguration.framework/SystemConfiguration",
	    RTLD_LAZY | RTLD_LOCAL);
	CreateStore create = framework ? (CreateStore)dlsym(framework, "SCDynamicStoreCreate") : NULL;
	CopyKeys copy = framework ? (CopyKeys)dlsym(framework, "SCDynamicStoreCopyKeyList") : NULL;
	if (!create || !copy) {
		out("natrium network probe: dynamic store symbols FAIL\n");
		if (framework) {
			dlclose(framework);
		}
		return 0;
	}
	StoreRef store = create(kCFAllocatorDefault, CFSTR("natrium-network-probe"), NULL, NULL);
	CFArrayRef keys = store ? copy(store, CFSTR(".*")) : NULL;
	char line[160];
	int ok = keys != NULL;

	snprintf(line, sizeof(line), "natrium network probe: dynamic store keys=%ld %s\n",
	    keys ? (long)CFArrayGetCount(keys) : -1L, ok ? "PASS" : "FAIL");
	out(line);
	if (keys) {
		CFRelease(keys);
	}
	if (store) {
		CFRelease(store);
	}
	dlclose(framework);
	return ok;
}

struct dns_result {
	int received;
	int matched;
	DNSServiceErrorType error;
};

static void
dns_record(DNSServiceRef ref, DNSServiceFlags flags, uint32_t index,
    DNSServiceErrorType error, const char *name, uint16_t type, uint16_t cls,
    uint16_t size, const void *data, uint32_t ttl, void *context)
{
	struct dns_result *result = context;
	static const unsigned char loopback[] = { 127, 0, 0, 1 };

	(void)ref;
	(void)index;
	(void)name;
	(void)ttl;
	result->received = 1;
	result->error = error;
	result->matched = error == kDNSServiceErr_NoError && (flags & kDNSServiceFlagsAdd) &&
	    type == kDNSServiceType_A && cls == kDNSServiceClass_IN && size == sizeof(loopback) &&
	    data != NULL && memcmp(data, loopback, sizeof(loopback)) == 0;
}

static int
dns_case(void)
{
	typedef DNSServiceErrorType (*QueryRecord)(DNSServiceRef *, DNSServiceFlags,
	    uint32_t, const char *, uint16_t, uint16_t, DNSServiceQueryRecordReply, void *);
	typedef int (*RefSockFD)(DNSServiceRef);
	typedef DNSServiceErrorType (*ProcessResult)(DNSServiceRef);
	typedef void (*RefDeallocate)(DNSServiceRef);
	void *library = dlopen("/usr/lib/libdns_sd.dylib", RTLD_LAZY | RTLD_LOCAL);
	void *symbols = library ? library : RTLD_DEFAULT;
	QueryRecord query = (QueryRecord)dlsym(symbols, "DNSServiceQueryRecord");
	RefSockFD sockfd = (RefSockFD)dlsym(symbols, "DNSServiceRefSockFD");
	ProcessResult process = (ProcessResult)dlsym(symbols, "DNSServiceProcessResult");
	RefDeallocate deallocate = (RefDeallocate)dlsym(symbols, "DNSServiceRefDeallocate");
	if (!query || !sockfd || !process || !deallocate) {
		out("natrium network probe: DNS client symbols FAIL\n");
		if (library) {
			dlclose(library);
		}
		return 0;
	}
	DNSServiceRef ref = NULL;
	struct dns_result result = {0};
	DNSServiceErrorType error = query(&ref, 0,
	    kDNSServiceInterfaceIndexLocalOnly, "localhost.", kDNSServiceType_A,
	    kDNSServiceClass_IN, dns_record, &result);
	char line[192];

	if (error == kDNSServiceErr_NoError && ref) {
		int fd = sockfd(ref);
		struct timespec start;
		int clock_ok = clock_gettime(CLOCK_MONOTONIC, &start) == 0;
		while (fd >= 0 && fd < FD_SETSIZE && clock_ok && !result.received) {
			struct timespec now;
			if (clock_gettime(CLOCK_MONOTONIC, &now) != 0 ||
			    now.tv_sec - start.tv_sec >= 10) {
				break;
			}
			fd_set reads;
			FD_ZERO(&reads);
			FD_SET(fd, &reads);
			struct timeval interval = { .tv_sec = 1, .tv_usec = 0 };
			int ready = select(fd + 1, &reads, NULL, NULL, &interval);
			if (ready < 0) {
				if (errno == EINTR) {
					continue;
				}
				break;
			}
			if (ready > 0) {
				error = process(ref);
				if (error != kDNSServiceErr_NoError) {
					break;
				}
			}
		}
	}
	if (ref) {
		deallocate(ref);
	}
	if (library) {
		dlclose(library);
	}
	int ok = error == kDNSServiceErr_NoError && result.matched;
	snprintf(line, sizeof(line),
	    "natrium network probe: local DNS callback=%d api_error=%d reply_error=%d %s\n",
	    result.received, (int)error, (int)result.error, ok ? "PASS" : "FAIL");
	out(line);
	return ok;
}

static void
path_check(const char *label, const char *path, const char *directory)
{
	char line[256];
	char test[256];
	int writable;

	snprintf(test, sizeof(test), "%s/.natrium-write-test-%d", directory, (int)getpid());
	int fd = open(test, O_WRONLY | O_CREAT | O_TRUNC, 0600);
	writable = fd >= 0;
	if (fd >= 0) {
		close(fd);
		unlink(test);
	}
	snprintf(line, sizeof(line), "natrium prefs probe: file %s exists=%d %s-writable=%d\n",
	    label, access(path, F_OK) == 0 ? 1 : 0, label, writable);
	out(line);
}

int
main(int argc, char **argv)
{
	static const char app_name[] = "org.hakios.natrium.prefsprobe";
	static const char key_name[] = "natrium-probe";
	static const char saved[] = "cfprefsd-ok";
	const char *mode = argc > 1 ? argv[1] : "write";

	try_launchd_bootstrap();
	CFStringRef app = CFStringCreateWithCString(kCFAllocatorDefault, app_name,
	    kCFStringEncodingUTF8);
	CFStringRef key = CFStringCreateWithCString(kCFAllocatorDefault, key_name,
	    kCFStringEncodingUTF8);
	CFStringRef value = CFStringCreateWithCString(kCFAllocatorDefault, saved,
	    kCFStringEncodingUTF8);
	int ok = 0;

	if (app && key && value) {
		if (strcmp(mode, "network") == 0) {
			int config_ok = configd_case();
			int dns_ok = dns_case();
			ok = config_ok && dns_ok;
		} else if (strcmp(mode, "distnote") == 0) {
			ok = distnote_case();
		} else if (strcmp(mode, "read") == 0) {
			int current = read_case("current-user", app, key, kCFPreferencesCurrentUser,
			    kCFPreferencesAnyHost, saved);
			int any = read_case("any-user", app, key, kCFPreferencesAnyUser,
			    kCFPreferencesAnyHost, saved);
			ok = current && any;
			out(ok ? "natrium prefs probe: read PASS\n" : "natrium prefs probe: read FAIL\n");
		} else {
			int sync_ok = 0;
			int current = write_case("current-user", app, key, value,
			    kCFPreferencesCurrentUser, kCFPreferencesAnyHost, saved, &sync_ok);
			int any = write_case("any-user", app, key, value,
			    kCFPreferencesAnyUser, kCFPreferencesAnyHost, saved, &sync_ok);
			ok = current && any;
			char line[128];
			snprintf(line, sizeof(line), "natrium prefs probe: sync-any=%d\n", sync_ok);
			out(line);
			service_lookup("com.apple.cfprefsd.daemon");
			service_lookup("com.apple.cfprefsd.daemon.system");
			service_lookup("com.apple.system.notification_center");
			service_lookup("com.apple.logd");
			service_lookup("com.apple.analyticsd");
			service_lookup("com.apple.dnssd.service");
			service_lookup("com.apple.mDNSResponder_Helper");
			service_lookup("com.apple.SystemConfiguration.DNSConfiguration");
			service_lookup("com.apple.SystemConfiguration.configd");
			path_check("root-prefs", "/private/var/root/Library/Preferences/org.hakios.natrium.prefsprobe.plist",
			    "/private/var/root/Library/Preferences");
			path_check("library-prefs", "/Library/Preferences/org.hakios.natrium.prefsprobe.plist",
			    "/Library/Preferences");
			path_check("mobile-prefs", "/private/var/mobile/Library/Preferences/org.hakios.natrium.prefsprobe.plist",
			    "/private/var/mobile/Library/Preferences");
			out(ok ? "natrium prefs probe: write PASS\n" : "natrium prefs probe: write FAIL\n");
		}
	} else {
		out("natrium prefs probe: CoreFoundation strings FAIL\n");
	}
	if (value) {
		CFRelease(value);
	}
	if (key) {
		CFRelease(key);
	}
	if (app) {
		CFRelease(app);
	}
	return ok ? 0 : 2;
}
