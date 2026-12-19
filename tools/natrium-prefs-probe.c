/*
 * A small original-framework client for the natrium diagnostics image: ask CoreFoundation
 * to store, synchronize and read back one preference through the original cfprefsd.
 */
#include <CoreFoundation/CoreFoundation.h>
#include <fcntl.h>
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

int
main(void)
{
	static const char app_name[] = "org.hakios.natrium.prefsprobe";
	static const char key_name[] = "natrium-probe";
	static const char saved[] = "cfprefsd-ok";
	const char *result = "natrium prefs probe: set, synchronize and read back FAIL\n";
	CFStringRef app = CFStringCreateWithCString(kCFAllocatorDefault, app_name,
	    kCFStringEncodingUTF8);
	CFStringRef key = CFStringCreateWithCString(kCFAllocatorDefault, key_name,
	    kCFStringEncodingUTF8);
	CFStringRef value = CFStringCreateWithCString(kCFAllocatorDefault, saved,
	    kCFStringEncodingUTF8);

	if (app && key && value) {
		CFPreferencesSetValue(key, value, app, kCFPreferencesCurrentUser, kCFPreferencesAnyHost);
		Boolean synchronized = CFPreferencesSynchronize(app, kCFPreferencesCurrentUser,
		    kCFPreferencesAnyHost);
		CFPropertyListRef readback = CFPreferencesCopyValue(key, app,
		    kCFPreferencesCurrentUser, kCFPreferencesAnyHost);
		char buffer[64];

		if (synchronized && readback && CFGetTypeID(readback) == CFStringGetTypeID() &&
		    CFStringGetCString((CFStringRef)readback, buffer, sizeof(buffer),
		        kCFStringEncodingUTF8) && strcmp(buffer, saved) == 0) {
			result = "natrium prefs probe: set, synchronize and read back PASS\n";
		}
		if (readback) {
			CFRelease(readback);
		}
		CFPreferencesSetValue(key, NULL, app, kCFPreferencesCurrentUser, kCFPreferencesAnyHost);
		(void)CFPreferencesSynchronize(app, kCFPreferencesCurrentUser, kCFPreferencesAnyHost);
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
	out(result);
	return strstr(result, " PASS") != NULL ? 0 : 2;
}
