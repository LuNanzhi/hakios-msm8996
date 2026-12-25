/*
 * Loaded into a launchd-started platform helper: this process has launchd's bootstrap port, so
 * the preference probe it starts can reach the original cfprefsd through XPC.
 */
#include <fcntl.h>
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

__attribute__((constructor))
static void
natrium_prefs_hook(void)
{
	const char *delay = getenv("NATRIUM_HOOK_DELAY");
	unsigned seconds = delay != NULL ? (unsigned)strtoul(delay, NULL, 10) : 70u;
	static const char *const modes[] = { "write", "read", "distnote", "network", "display", "graphics",
	    "ca-display", "ca-context", "osa", "present" };
	char line[160];

	sleep(seconds);
	unsetenv("DYLD_INSERT_LIBRARIES");
	unsetenv("NATRIUM_HOOK_DELAY");
	for (unsigned i = 0; i < sizeof(modes) / sizeof(modes[0]); i++) {
		int ca = !strncmp(modes[i], "ca-", 3);
		if (ca && access("/etc/natrium-backboard", F_OK) != 0) continue;
		int extra = ca || !strcmp(modes[i], "display") || !strcmp(modes[i], "graphics") ||
		    !strcmp(modes[i], "osa") || !strcmp(modes[i], "present");
		if (!strcmp(modes[i], "present") && access("/etc/natrium-present", F_OK) != 0) continue;
		const char *program = extra ? "/bin/natrium-graphics-probe" : "/bin/natrium-prefs-probe";
		if (extra && access(program, F_OK) != 0) break;
		char *argv[] = { (char *)program, (char *)modes[i], NULL };
		pid_t pid = 0;
		int rc = posix_spawn(&pid, program, NULL, NULL, argv, environ);

		if (rc != 0) {
			snprintf(line, sizeof(line), "natrium prefs hook: spawn %s failed rc=%d\n",
			    modes[i], rc);
			note(line);
			continue;
		}
		int status = 0;
		if (waitpid(pid, &status, 0) == pid) {
			int code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
			snprintf(line, sizeof(line), "natrium prefs hook: %s exit=%d\n", modes[i], code);
			note(line);
		}
		sleep(1);
	}
	_exit(0);
}
