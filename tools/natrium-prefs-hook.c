/*
 * Loaded into a launchd-started platform helper: this process has launchd's bootstrap port, so
 * the preference probe it starts can reach the original cfprefsd through XPC.
 */
#include <fcntl.h>
#include <errno.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

extern char **environ;

static void
note(const char *text)
{
	int fd = open("/dev/console", O_WRONLY);

	if (fd >= 0) {
		(void)write(fd, text, strlen(text));
		close(fd);
	}
}

static void home_status(unsigned stage, unsigned value)
{
	int fd = open("/dev/hakios-touch", O_WRONLY);
	if (fd < 0) return;
	const struct { unsigned long long time; unsigned type,tag,stage,value; } record =
	    {0,0,0x4e484f4d,stage,value};
	(void)write(fd, &record, sizeof(record));
	close(fd);
}

__attribute__((constructor))
static void
natrium_prefs_hook(void)
{
	const char *delay = getenv("NATRIUM_HOOK_DELAY");
	unsigned seconds = delay != NULL ? (unsigned)strtoul(delay, NULL, 10) : 70u;
	static const char *const modes[] = { "home", "ca-display", "ca-context", "display", "graphics",
	    "write", "read", "distnote", "network", "osa", "ca-display-late", "ca-context-late",
	    "identity", "artwork", "image-codec", "image-codec-vcp", "present" };
	char line[160];

	sleep(seconds);
	unsetenv("DYLD_INSERT_LIBRARIES");
	unsetenv("NATRIUM_HOOK_DELAY");
	pid_t home_pid = 0;
	for (unsigned i = 0; i < sizeof(modes) / sizeof(modes[0]); i++) {
		int ca = !strncmp(modes[i], "ca-", 3);
		if (ca && access("/etc/natrium-backboard", F_OK) != 0) continue;
		int codec = !strcmp(modes[i], "image-codec") || !strcmp(modes[i], "image-codec-vcp");
		if (codec && access("/System/Library/PrivateFrameworks/PaperBoardUI.framework/WallpaperLuminanceMap.png", R_OK)) continue;
		int home = !strcmp(modes[i], "home");
		if (home && access("/etc/natrium-home", F_OK) != 0) { home_status(15,errno); continue; }
		int identity = !strcmp(modes[i], "identity");
		if (identity && access("/usr/libexec/MobileGestaltHelper",X_OK) != 0) continue;
		int artwork = !strcmp(modes[i], "artwork");
		if (artwork && access("/System/Library/PrivateFrameworks/UIKitCore.framework/Artwork.bundle/Assets.car",R_OK)) continue;
		int extra = artwork || identity || home || ca || codec || !strcmp(modes[i], "display") || !strcmp(modes[i], "graphics") ||
		    !strcmp(modes[i], "osa") || !strcmp(modes[i], "present");
		if (!strcmp(modes[i], "present") && access("/etc/natrium-present", F_OK) != 0) continue;
		const char *program = extra ? "/bin/natrium-graphics-probe" : "/bin/natrium-prefs-probe";
		if (extra && access(program, F_OK) != 0) {
			if (home) { home_status(16,errno); continue; }
			break;
		}
		char *argv[] = { (char *)program, (char *)modes[i], NULL };
		pid_t pid = 0;
		int rc = posix_spawn(&pid, program, NULL, NULL, argv, environ);
		if (home) {
			home_status(rc ? 16 : 17,rc ? rc : pid);
			if (!rc) home_pid = pid;
			continue;
		}

		if (rc != 0) {
			snprintf(line, sizeof(line), "natrium prefs hook: spawn %s failed rc=%d\n",
			    modes[i], rc);
			note(line);
			continue;
		}
		int status = 0;
		pid_t got = 0;
		for (unsigned tick = 0; tick < (ca ? 150u : codec ? 600u : 200u); ++tick) {
			got = waitpid(pid, &status, WNOHANG);
			if (got == pid || (got < 0 && errno != EINTR)) break;
			usleep(100000);
		}
		if (got == 0 || (got < 0 && errno == EINTR)) {
			snprintf(line, sizeof(line), "natrium prefs hook: %s timeout pid=%d\n", modes[i], pid);
			note(line);
			(void)kill(pid, SIGKILL);
			for (unsigned n = 0; n < 10 && waitpid(pid, &status, WNOHANG) == 0; ++n)
				usleep(100000);
		} else if (got == pid) {
			int code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
			snprintf(line, sizeof(line), "natrium prefs hook: %s exit=%d\n", modes[i], code);
			note(line);
		}
		sleep(1);
	}
	if (home_pid > 0) {
		int status = 0;
		pid_t got;
		do { got = waitpid(home_pid,&status,0); } while (got < 0 && errno == EINTR);
		if (got == home_pid) home_status(18,(unsigned)status);
	}
	_exit(0);
}
