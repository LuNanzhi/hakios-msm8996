/*
 * A small original-framework client for the natrium diagnostics image: ask CoreFoundation
 * to store one preference through the original cfprefsd, then read it back in a fresh process.
 */
#include <CoreFoundation/CoreFoundation.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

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
	CFStringRef app = CFStringCreateWithCString(kCFAllocatorDefault, app_name,
	    kCFStringEncodingUTF8);
	CFStringRef key = CFStringCreateWithCString(kCFAllocatorDefault, key_name,
	    kCFStringEncodingUTF8);
	CFStringRef value = CFStringCreateWithCString(kCFAllocatorDefault, saved,
	    kCFStringEncodingUTF8);
	int ok = 0;

	if (app && key && value) {
		if (strcmp(mode, "read") == 0) {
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
