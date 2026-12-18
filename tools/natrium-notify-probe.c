#include <notify.h>
#include <stdint.h>
#include <stdio.h>
#include <unistd.h>

int
main(void)
{
	char name[64];
	snprintf(name, sizeof(name), "com.natrium.test.notify.%d", getpid());
	fprintf(stderr, "natrium notify probe: BEGIN\n");
	int token;
	uint32_t status = notify_register_check(name, &token);
	if (status != NOTIFY_STATUS_OK) {
		fprintf(stderr, "natrium notify probe: register failed (%u)\n", status);
		return 1;
	}

	int changed = 0;
	const uint64_t expected_state = UINT64_C(0x4e41545249554d);
	uint64_t state = 0;
	status = notify_check(token, &changed);
	if (status == NOTIFY_STATUS_OK) {
		status = notify_set_state(token, expected_state);
	}
	if (status == NOTIFY_STATUS_OK) {
		status = notify_get_state(token, &state);
	}
	if (status == NOTIFY_STATUS_OK && state == expected_state) {
		status = notify_post(name);
		changed = 0;
		for (int attempt = 0; attempt < 30 && status == NOTIFY_STATUS_OK && !changed; attempt++) {
			usleep(100000);
			status = notify_check(token, &changed);
		}
	} else {
		changed = 0;
	}
	uint32_t canceled = notify_cancel(token);
	if (status != NOTIFY_STATUS_OK || state != expected_state || !changed || canceled != NOTIFY_STATUS_OK) {
		fprintf(stderr, "natrium notify probe: round trip failed (%u, state=%llx, changed=%d, cancel=%u)\n",
		    status, (unsigned long long)state, changed, canceled);
		return 2;
	}
	fprintf(stderr, "natrium notify probe: register, state, post and check PASS\n");
	return 0;
}
