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

/* MASSERT() in mlan_shutdown_fw() refers to this global (mlan_shim.c). */
t_void (*assert_callback)(t_void *pmoal_handle, t_u32 cond) = MNULL;

/* Recorders used by the extracted mlan_shutdown_fw(),
 * wlan_get_hw_spec_complete() and wlan_init_fw_complete(). */
static int free_priv_calls;
static int init_interface_calls;
static int hw_spec_cb_calls;
static int init_fw_complete_calls;
static mlan_status init_fw_complete_status;

t_void wlan_free_priv(mlan_private *pmpriv)
{
	free_priv_calls++;
}

t_void wlan_cancel_all_pending_cmd(pmlan_adapter pmadapter, t_u8 flag)
{
}

mlan_status wlan_shutdown_fw_complete(pmlan_adapter pmadapter)
{
	return MLAN_STATUS_SUCCESS;
}

mlan_status wlan_prepare_cmd(pmlan_private priv, t_u16 cmd_no,
			     t_u16 cmd_action, t_u32 cmd_oid,
			     t_void *pioctl_buf, t_void *pdata_buf)
{
	return MLAN_STATUS_SUCCESS;
}

/* The extracted wlan_init_interface() binds ops from this table (defined in
 * mlan_shim.c in production) and runs wlan_wmm_init() before
 * wlan_init_priv_fw(). */
static mlan_operations test_sta_ops = {
	.init_cmd = t_init_cmd,
	.bss_role = MLAN_BSS_ROLE_STA,
};
pmlan_operations mlan_ops[] = {&test_sta_ops, MNULL};

t_void wlan_wmm_init(pmlan_adapter pmadapter)
{
	init_interface_calls++;
}

/* mlan_unregister() calls wlan_free_adapter(), whose lock release is
 * wlan_free_lock_list(). */
t_void wlan_free_adapter(pmlan_adapter pmadapter)
{
	wlan_free_lock_list(pmadapter);
}

/* Interface structures come from moal_malloc(); one allocation can fail. */
#define MAX_HEAP 8
static void *heap[MAX_HEAP];
static int heap_count;
static int alloc_calls;
static int alloc_fail_at;
static int heap_frees;

static mlan_status t_malloc(t_void *pmoal, t_u32 size, t_u32 flag,
			    t_u8 **ppbuf)
{
	void *p;

	if (alloc_calls++ == alloc_fail_at || heap_count >= MAX_HEAP) {
		*ppbuf = MNULL;
		return MLAN_STATUS_FAILURE;
	}
	p = calloc(1, size);
	if (!p) {
		*ppbuf = MNULL;
		return MLAN_STATUS_FAILURE;
	}
	heap[heap_count++] = p;
	*ppbuf = p;
	return MLAN_STATUS_SUCCESS;
}

static mlan_status t_mfree(t_void *pmoal, t_u8 *pbuf)
{
	int i;

	for (i = 0; i < heap_count; i++) {
		if (heap[i] == pbuf) {
			heap[i] = heap[--heap_count];
			free(pbuf);
			heap_frees++;
			return MLAN_STATUS_SUCCESS;
		}
	}
	/* The static test adapter and interfaces are not heap memory. */
	return MLAN_STATUS_SUCCESS;
}

static t_void *t_memset(t_void *pmoal, t_void *pmem, t_u8 byte, t_u32 num)
{
	return __builtin_memset(pmem, byte, num);
}

static t_void *t_memcpy_ext(t_void *pmoal, t_void *pdest, const t_void *psrc,
			    t_u32 num, t_u32 dest_size)
{
	return __builtin_memcpy(pdest, psrc, num < dest_size ? num : dest_size);
}

static mlan_status t_get_hw_spec_complete(t_void *pmoal, mlan_status status,
					  pmlan_hw_info phw,
					  pmlan_bss_tbl ptbl)
{
	hw_spec_cb_calls++;
	return MLAN_STATUS_SUCCESS;
}

static mlan_status t_init_fw_complete(t_void *pmoal, mlan_status status)
{
	init_fw_complete_calls++;
	init_fw_complete_status = status;
	return MLAN_STATUS_SUCCESS;
}

static mlan_status t_ioctl_complete(t_void *pmoal, pmlan_ioctl_req pioctl_req,
				    mlan_status status)
{
	return MLAN_STATUS_SUCCESS;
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
	adapter.callbacks.moal_memset = t_memset;
	adapter.callbacks.moal_memcpy_ext = t_memcpy_ext;
	adapter.callbacks.moal_get_hw_spec_complete = t_get_hw_spec_complete;
	adapter.callbacks.moal_init_fw_complete = t_init_fw_complete;
	adapter.callbacks.moal_ioctl_complete = t_ioctl_complete;
	adapter.callbacks.moal_malloc = t_malloc;
	adapter.callbacks.moal_mfree = t_mfree;
	util_init_list((pmlan_linked_list)&adapter.cmd_pending_q);
	util_init_list((pmlan_linked_list)&adapter.ioctl_pending_q);
	util_init_list((pmlan_linked_list)&adapter.rx_data_queue);
	/* WlanHardwareStatusReady is 0, so start from a non-ready state to
	 * observe whether wlan_init_priv_fw() declares the hardware ready. */
	adapter.hw_status = WlanHardwareStatusInitializing;
	adapter.priv_num = priv_num;
	for (i = 0; i < priv_num; i++) {
		adapter.bss_attr[i].active = MTRUE;
		adapter.bss_attr[i].bss_type = MLAN_BSS_TYPE_STA;
		adapter.priv[i] = &privs[i];
		privs[i].adapter = &adapter;
		privs[i].ops.init_cmd = t_init_cmd;
	}
	alloc_calls = 0;
	alloc_fail_at = -1;
	heap_frees = 0;
	fail_slot = MNULL;
	injected_failures = 0;
	null_frees = 0;
	unknown_frees = 0;
	init_priv_calls = 0;
	hw_spec_calls = 0;
	init_cmd_calls = 0;
	main_process_calls = 0;
	free_priv_calls = 0;
	init_interface_calls = 0;
	hw_spec_cb_calls = 0;
	init_fw_complete_calls = 0;
	init_fw_complete_status = MLAN_STATUS_SUCCESS;
}

static void release_all(void)
{
	while (live_count)
		free(live_locks[--live_count]);
	while (heap_count)
		free(heap[--heap_count]);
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
	snprintf(name, sizeof(name), "%s: hw_status NotReady", label);
	expect_int("change", adapter.hw_status == WlanHardwareStatusNotReady, 1,
		   name);

	/* MOAL's failure path: mlan_shutdown_fw(), then mlan_unregister()
	 * whose wlan_free_adapter() runs wlan_free_lock_list(). */
	ret = mlan_shutdown_fw(&adapter);
	snprintf(name, sizeof(name), "%s: shutdown returns success", label);
	expect_int("keep", ret, MLAN_STATUS_SUCCESS, name);
	snprintf(name, sizeof(name),
		 "%s: shutdown skips wlan_free_priv of uninitialized privs",
		 label);
	expect_int("change", free_priv_calls, 0, name);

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

/* The failure surfaces in mlan_main_process(), which drops the return value
 * of wlan_get_hw_spec_complete(); MOAL learns about it only through the
 * init-fw-complete callback. */
static void check_hw_spec_complete(int inject, const char *label)
{
	char name[160];
	mlan_status ret;

	setup(2);
	if (inject)
		fail_slot = &privs[1].link_snapshot_lock;
	ret = wlan_get_hw_spec_complete(&adapter);
	snprintf(name, sizeof(name), "%s: hw spec callback once", label);
	expect_int("keep", hw_spec_cb_calls, 1, name);
	snprintf(name, sizeof(name), "%s: wlan_init_interface reaches wmm init",
		 label);
	expect_int("keep", init_interface_calls, 1, name);
	if (inject) {
		snprintf(name, sizeof(name), "%s: returns failure", label);
		expect_int("keep", ret, MLAN_STATUS_FAILURE, name);
		snprintf(name, sizeof(name), "%s: init-fw-complete reported once",
			 label);
		expect_int("change", init_fw_complete_calls, 1, name);
		snprintf(name, sizeof(name),
			 "%s: init-fw-complete reports failure", label);
		expect_int("change", init_fw_complete_status,
			   MLAN_STATUS_FAILURE, name);
		snprintf(name, sizeof(name), "%s: hw_status NotReady", label);
		expect_int("change",
			   adapter.hw_status == WlanHardwareStatusNotReady, 1,
			   name);
	} else {
		snprintf(name, sizeof(name), "%s: returns success", label);
		expect_int("keep", ret, MLAN_STATUS_SUCCESS, name);
		snprintf(name, sizeof(name), "%s: no init-fw-complete here",
			 label);
		expect_int("keep", init_fw_complete_calls, 0, name);
		snprintf(name, sizeof(name), "%s: hw_status ready", label);
		expect_int("keep", adapter.hw_status == WlanHardwareStatusReady,
			   1, name);
	}
	wlan_free_lock_list(&adapter);
	release_all();
}

/* Issue #136: wlan_init_interface() allocates the interfaces that
 * mlan_register() did not create. Interface 0 exists; interfaces 1 and 2 are
 * active. With alloc_fail_at 1, interface 1 is allocated and zero-filled
 * (priv_num 2) and interface 2's allocation fails before
 * wlan_init_priv_fw() prepares interface 1's locks and lists. */
static void check_new_interface(int fail, const char *label)
{
	char name[160];
	mlan_status ret;

	setup(1);
	adapter.bss_attr[1].active = MTRUE;
	adapter.bss_attr[1].bss_type = MLAN_BSS_TYPE_STA;
	adapter.bss_attr[2].active = MTRUE;
	adapter.bss_attr[2].bss_type = MLAN_BSS_TYPE_STA;
	if (fail)
		alloc_fail_at = 1;
	ret = wlan_get_hw_spec_complete(&adapter);
	snprintf(name, sizeof(name), "%s: interfaces counted", label);
	expect_int("keep", adapter.priv_num, fail ? 2 : 3, name);
	if (fail) {
		snprintf(name, sizeof(name), "%s: returns failure", label);
		expect_int("keep", ret, MLAN_STATUS_FAILURE, name);
		snprintf(name, sizeof(name), "%s: stops before wmm init", label);
		expect_int("keep", init_interface_calls, 0, name);
		snprintf(name, sizeof(name), "%s: init-fw-complete reports failure",
			 label);
		expect_int("keep",
			   init_fw_complete_calls == 1 &&
				   init_fw_complete_status ==
					   MLAN_STATUS_FAILURE,
			   1, name);
		snprintf(name, sizeof(name), "%s: hw_status NotReady", label);
		expect_int("change",
			   adapter.hw_status == WlanHardwareStatusNotReady, 1,
			   name);
		ret = mlan_shutdown_fw(&adapter);
		snprintf(name, sizeof(name),
			 "%s: shutdown skips wlan_free_priv", label);
		expect_int("change", free_priv_calls, 0, name);
	} else {
		snprintf(name, sizeof(name), "%s: returns success", label);
		expect_int("keep", ret, MLAN_STATUS_SUCCESS, name);
		snprintf(name, sizeof(name), "%s: no init-fw-complete here",
			 label);
		expect_int("keep", init_fw_complete_calls, 0, name);
		snprintf(name, sizeof(name), "%s: hw_status ready", label);
		expect_int("keep", adapter.hw_status == WlanHardwareStatusReady,
			   1, name);
	}
	mlan_unregister(&adapter);
	snprintf(name, sizeof(name),
		 "%s: unregister frees the allocated interfaces", label);
	expect_int("keep", heap_frees, fail ? 1 : 2, name);
	snprintf(name, sizeof(name), "%s: no interface memory left", label);
	expect_int("keep", heap_count, 0, name);
	snprintf(name, sizeof(name), "%s: cleanup frees no NULL lock", label);
	expect_int("keep", null_frees, 0, name);
	release_all();
}

int main(void)
{
	check_new_interface(1, "interface 2 allocation fails");
	check_new_interface(0, "new interfaces allocated");
	check_secondary_failure(&privs[1].link_snapshot_lock,
				"link_snapshot_lock of interface 1");
	check_secondary_failure(&privs[1].rx_pkt_lock,
				"rx_pkt_lock of interface 1");
	check_success(2, "two interfaces");
	check_success(1, "one interface");
	check_hw_spec_complete(1, "hw spec complete, lock failure");
	check_hw_spec_complete(0, "hw spec complete, success");

	printf("priv-lock host test: %d change check(s), %d keep check(s), %d failure(s)\n",
	       change_checks, keep_checks, failures);
	return failures ? 1 : 0;
}
