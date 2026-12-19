/*
 * A small original-framework client for the natrium diagnostics image: ask CoreFoundation
 * to store, synchronize and read back one preference through the original cfprefsd.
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

static void
run_case(const char *tag, CFStringRef app, CFStringRef key, CFStringRef value,
    CFStringRef user, CFStringRef host, const char *expected, int *passed)
{
	char stored[96] = "(null)";
	char line[224];

	CFPreferencesSetValue(key, value, app, user, host);
	Boolean synchronized = CFPreferencesSynchronize(app, user, host);
	CFPropertyListRef readback = CFPreferencesCopyValue(key, app, user, host);
	if (readback != NULL && CFGetTypeID(readback) == CFStringGetTypeID()) {
		if (!CFStringGetCString((CFStringRef)readback, stored, sizeof(stored),
		        kCFStringEncodingUTF8)) {
			strcpy(stored, "(unprintable)");
		}
	} else if (readback != NULL) {
		strcpy(stored, "(non-string)");
	}
	snprintf(line, sizeof(line), "natrium prefs probe: %s sync=%d readback=%s\n",
	    tag, synchronized ? 1 : 0, stored);
	out(line);
	if (synchronized && strcmp(stored, expected) == 0) {
		*passed = 1;
	}
	if (readback != NULL) {
		CFRelease(readback);
	}
	CFPreferencesSetValue(key, NULL, app, user, host);
	(void)CFPreferencesSynchronize(app, user, host);
}

int
main(void)
{
	static const char app_name[] = "org.hakios.natrium.prefsprobe";
	static const char key_name[] = "natrium-probe";
	static const char saved[] = "cfprefsd-ok";
	CFStringRef app = CFStringCreateWithCString(kCFAllocatorDefault, app_name,
	    kCFStringEncodingUTF8);
	CFStringRef key = CFStringCreateWithCString(kCFAllocatorDefault, key_name,
	    kCFStringEncodingUTF8);
	CFStringRef value = CFStringCreateWithCString(kCFAllocatorDefault, saved,
	    kCFStringEncodingUTF8);
	int passed = 0;

	if (app && key && value) {
		run_case("current-user", app, key, value, kCFPreferencesCurrentUser,
		    kCFPreferencesAnyHost, saved, &passed);
		run_case("any-user", app, key, value, kCFPreferencesAnyUser,
		    kCFPreferencesAnyHost, saved, &passed);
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
	out(passed ? "natrium prefs probe: round trip PASS\n" :
	    "natrium prefs probe: round trip FAIL\n");
	return passed ? 0 : 2;
}
