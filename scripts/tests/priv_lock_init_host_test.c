/* Host regression test for issue #132.
 *
 * wlan_init_priv_fw() prepares the locks of the second and later interfaces
 * with wlan_init_priv_lock_list(pmadapter, 1).  When one of those lock
 * allocations fails, initialization must stop with a failure before any
 * interface or firmware initialization runs, and the error cleanup path
 * (wlan_free_lock_list) must release exactly the locks that were allocated.
 *
 * The three production functions are extracted verbatim from
 * mlan/mlan_init.c by priv_lock_init_host_test.sh into extracted.c; the
 * functions they call outside that set are recorders defined below.
 * [change] checks fail on the pre-#132 code, which ignored the failure and
 * went on to wlan_init_priv() and the firmware init command.  [keep] checks
 * hold on both and guard behaviour that must not move.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mlan.h"
#include "mlan_util.h"
#include "mlan_join.h"
#include "mlan_fw.h"
#include "mlan_main.h"

#define ZERO(object) __builtin_memset(&(object), 0, sizeof(object))
#define MAX_LIVE_LOCKS 512

static int failures;
static int change_checks;
static int keep_checks;

static void expect_int(const char *kind, long actual, long expected,
		       const char *name)
{
	if (kind[0] == 'c')
		change_checks++;
	else
		keep_checks++;
	if (actual == expected) {
		printf("PASS priv-lock [%s]: %s = %ld\n", kind, name, actual);
	} else {
		printf("FAIL priv-lock [%s]: %s = %ld, expected %ld\n", kind,
		       name, actual, expected);
		failures++;
	}
}

/* Lock allocator with one injectable failure, keyed by the lock slot. */
static void *live_locks[MAX_LIVE_LOCKS];
static int live_count;
static t_void **fail_slot;
static int injected_failures;
static int null_frees;
static int unknown_frees;

static mlan_status t_init_lock(t_void *pmoal, t_void **pplock)
{
	void *lock;

	if (pplock == fail_slot) {
		*pplock = MNULL;
		injected_failures++;
		return MLAN_STATUS_FAILURE;
	}
	lock = malloc(16);
	if (!lock || live_count >= MAX_LIVE_LOCKS) {
		free(lock);
		*pplock = MNULL;
		return MLAN_STATUS_FAILURE;
	}
	live_locks[live_count++] = lock;
	*pplock = lock;
	return MLAN_STATUS_SUCCESS;
}

static mlan_status t_free_lock(t_void *pmoal, t_void *plock)
{
	int i;

	if (!plock) {
		null_frees++;
		return MLAN_STATUS_FAILURE;
	}
	for (i = 0; i < live_count; i++) {
		if (live_locks[i] == plock) {
			live_locks[i] = live_locks[--live_count];
			free(plock);
			return MLAN_STATUS_SUCCESS;
		}
	}
	unknown_frees++;
	return MLAN_STATUS_FAILURE;
}

static mlan_status t_spin(t_void *pmoal, t_void *plock)
{
	return MLAN_STATUS_SUCCESS;
}

static mlan_status t_host_time_ns(t_u64 *time)
{
	*time = 0;
	return MLAN_STATUS_SUCCESS;
}

/* Recorders for the production functions outside the extracted set. */
static int init_priv_calls;
static int hw_spec_calls;
static int init_cmd_calls;
static int main_process_calls;

mlan_status wlan_init_priv(pmlan_private priv)
{
	init_priv_calls++;
	return MLAN_STATUS_SUCCESS;
}

static void wlan_update_hw_spec(pmlan_adapter pmadapter)
{
	hw_spec_calls++;
}

mlan_status mlan_main_process(t_void *padapter)
{
	main_process_calls++;
	return MLAN_STATUS_SUCCESS;
}

static mlan_status t_init_cmd(t_void *priv, t_u8 first_bss)
{
	init_cmd_calls++;
	return MLAN_STATUS_SUCCESS;
}

/* wlan_is_cmd_pending() (inline in mlan_main.h) takes the command lock. */
t_void wlan_request_cmd_lock(mlan_adapter *pmadapter)
{
}

t_void wlan_release_cmd_lock(mlan_adapter *pmadapter)
{
}

#include "extracted.c"

static mlan_adapter adapter;
static mlan_private privs[2];

static void setup(int priv_num)
{
	int i;

	ZERO(adapter);
	ZERO(privs);
	adapter.callbacks.moal_init_lock = t_init_lock;
	adapter.callbacks.moal_free_lock = t_free_lock;
	adapter.callbacks.moal_spin_lock = t_spin;
	adapter.callbacks.moal_spin_unlock = t_spin;
	adapter.callbacks.moal_get_host_time_ns = t_host_time_ns;
	util_init_list((pmlan_linked_list)&adapter.cmd_pending_q);
	/* WlanHardwareStatusReady is 0, so start from a non-ready state to
	 * observe whether wlan_init_priv_fw() declares the hardware ready. */
	adapter.hw_status = WlanHardwareStatusInitializing;
	adapter.priv_num = priv_num;
	for (i = 0; i < priv_num; i++) {
		adapter.priv[i] = &privs[i];
		privs[i].adapter = &adapter;
		privs[i].ops.init_cmd = t_init_cmd;
	}
	fail_slot = MNULL;
	injected_failures = 0;
	null_frees = 0;
	unknown_frees = 0;
	init_priv_calls = 0;
	hw_spec_calls = 0;
	init_cmd_calls = 0;
	main_process_calls = 0;
}

static void release_all(void)
{
	while (live_count)
		free(live_locks[--live_count]);
}

static void check_secondary_failure(t_void **slot, const char *label)
{
	char name[160];
	mlan_status ret;

	setup(2);
	fail_slot = slot;
	ret = wlan_init_priv_fw(&adapter);
	snprintf(name, sizeof(name), "%s: injected failure reached", label);
	expect_int("keep", injected_failures, 1, name);
	snprintf(name, sizeof(name), "%s: wlan_init_priv_fw returns failure",
		 label);
	expect_int("change", ret, MLAN_STATUS_FAILURE, name);
	snprintf(name, sizeof(name), "%s: no wlan_init_priv call", label);
	expect_int("change", init_priv_calls, 0, name);
	snprintf(name, sizeof(name), "%s: no hw spec update", label);
	expect_int("change", hw_spec_calls, 0, name);
	snprintf(name, sizeof(name), "%s: no firmware init command", label);
	expect_int("change", init_cmd_calls, 0, name);
	snprintf(name, sizeof(name), "%s: hw_status not ready", label);
	expect_int("change", adapter.hw_status == WlanHardwareStatusReady, 0,
		   name);

	wlan_free_lock_list(&adapter);
	snprintf(name, sizeof(name), "%s: cleanup leaves no allocated lock",
		 label);
	expect_int("keep", live_count, 0, name);
	snprintf(name, sizeof(name), "%s: cleanup frees no NULL lock", label);
	expect_int("keep", null_frees, 0, name);
	snprintf(name, sizeof(name), "%s: cleanup frees no unknown lock",
		 label);
	expect_int("keep", unknown_frees, 0, name);
	release_all();
}

static void check_success(int priv_num, const char *label)
{
	char name[160];
	mlan_status ret;

	setup(priv_num);
	ret = wlan_init_priv_fw(&adapter);
	snprintf(name, sizeof(name), "%s: returns success", label);
	expect_int("keep", ret, MLAN_STATUS_SUCCESS, name);
	snprintf(name, sizeof(name), "%s: wlan_init_priv per interface",
		 label);
	expect_int("keep", init_priv_calls, priv_num, name);
	snprintf(name, sizeof(name), "%s: one firmware init command", label);
	expect_int("keep", init_cmd_calls, 1, name);
	snprintf(name, sizeof(name), "%s: hw_status ready", label);
	expect_int("keep", adapter.hw_status == WlanHardwareStatusReady, 1,
		   name);
	wlan_free_lock_list(&adapter);
	snprintf(name, sizeof(name), "%s: cleanup frees no NULL lock", label);
	expect_int("keep", null_frees, 0, name);
	snprintf(name, sizeof(name), "%s: cleanup frees no unknown lock",
		 label);
	expect_int("keep", unknown_frees, 0, name);
	release_all();
}

int main(void)
{
	check_secondary_failure(&privs[1].link_snapshot_lock,
				"link_snapshot_lock of interface 1");
	check_secondary_failure(&privs[1].rx_pkt_lock,
				"rx_pkt_lock of interface 1");
	check_success(2, "two interfaces");
	check_success(1, "one interface");

	printf("priv-lock host test: %d change check(s), %d keep check(s), %d failure(s)\n",
	       change_checks, keep_checks, failures);
	return failures ? 1 : 0;
}
