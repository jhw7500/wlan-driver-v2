/* Host regression test for issue #141.
 *
 * wlan_update_nonTx_bss_desc() allocates the beacon buffer of a
 * non-transmitted BSSID profile and then walks the profile's elements.  When
 * a length check rejects the profile, the function must release that buffer
 * and stop pnew_entry->pbeacon_buf from pointing at it.  Before #141 the
 * buffer was lost, one per rejected profile.
 *
 * mlan/mlan_scan.c is included whole so that the test can enter at the static
 * wlan_parse_multi_bssid_ie() with the raw bytes of a Multiple BSSID element
 * (EID 71).  Production functions the test does not reach are dropped at link
 * time.
 *
 * The allocator below tracks every block and never reuses an address within
 * a case.  Its free rejects NULL, an address it did not hand out and a second
 * free of one block.  The parent beacon buffer is a static array outside that
 * heap, so freeing it is counted as a foreign free.
 *
 * [change] checks fail on the pre-#141 code.  [keep] checks hold on both and
 * guard behaviour that must not move.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Relax the three warnings that mlan_scan.c trips under the runner's flags. */
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wunused-variable"
#pragma GCC diagnostic ignored "-Wunused-but-set-variable"
#include "mlan_scan.c"
#pragma GCC diagnostic pop

#define MAX_BLOCKS 32
#define MAX_ALLOC_CALLS 16
#define UPDATE_ALLOC_CALL 4

static int failures;
static int change_checks;
static int keep_checks;

static void expect_long(const char *kind, const char *scenario, long actual,
			long expected, const char *name)
{
	if (kind[0] == 'c')
		change_checks++;
	else
		keep_checks++;
	if (actual == expected) {
		printf("PASS mbssid-leak [%s]: %s: %s = %ld\n", kind, scenario,
		       name, actual);
	} else {
		printf("FAIL mbssid-leak [%s]: %s: %s = %ld, expected %ld\n",
		       kind, scenario, name, actual, expected);
		failures++;
	}
}

/* ---- tracked allocator ---- */
struct block {
	t_u8 *ptr;
	t_u32 size;
	int live;
};

static struct block blocks[MAX_BLOCKS];
static int block_count;
static t_u32 alloc_sizes[MAX_ALLOC_CALLS];
static int alloc_calls;
static int fail_alloc_call;
static int injected_failures;
static int harness_errors;
static int null_frees;
static int foreign_frees;
static int double_frees;

/* State of a BSS descriptor at the moment production frees it. */
static int desc_frees;
static t_u8 *desc_pbeacon_buf;
static t_u32 desc_beacon_buf_size;

static mlan_status t_malloc(t_void *pmoal, t_u32 size, t_u32 flag,
			    t_u8 **ppbuf)
{
	t_u8 *buf;

	*ppbuf = MNULL;
	if (alloc_calls < MAX_ALLOC_CALLS)
		alloc_sizes[alloc_calls] = size;
	alloc_calls++;
	if (alloc_calls == fail_alloc_call) {
		injected_failures++;
		return MLAN_STATUS_FAILURE;
	}
	buf = malloc(size ? size : 1);
	if (!buf || block_count >= MAX_BLOCKS) {
		free(buf);
		harness_errors++;
		return MLAN_STATUS_FAILURE;
	}
	/* moal_malloc() zeroes a MLAN_MEM_DEF block; the fill keeps the test
	 * from relying on that.
	 */
	__builtin_memset(buf, 0xa5, size ? size : 1);
	blocks[block_count].ptr = buf;
	blocks[block_count].size = size;
	blocks[block_count].live = 1;
	block_count++;
	*ppbuf = buf;
	return MLAN_STATUS_SUCCESS;
}

static mlan_status t_mfree(t_void *pmoal, t_u8 *pbuf)
{
	int i;

	if (!pbuf) {
		null_frees++;
		return MLAN_STATUS_FAILURE;
	}
	for (i = 0; i < block_count; i++) {
		if (blocks[i].ptr != pbuf)
			continue;
		if (!blocks[i].live) {
			double_frees++;
			return MLAN_STATUS_FAILURE;
		}
		if (blocks[i].size == sizeof(BSSDescriptor_t)) {
			BSSDescriptor_t *desc = (BSSDescriptor_t *)pbuf;

			desc_frees++;
			desc_pbeacon_buf = desc->pbeacon_buf;
			desc_beacon_buf_size = desc->beacon_buf_size;
		}
		/* The memory stays until the case ends, so that no later
		 * allocation in this case can get the same address.
		 */
		blocks[i].live = 0;
		return MLAN_STATUS_SUCCESS;
	}
	foreign_frees++;
	return MLAN_STATUS_FAILURE;
}

static int live_blocks(void)
{
	int i, live = 0;

	for (i = 0; i < block_count; i++)
		live += blocks[i].live;
	return live;
}

static t_void *t_memset(t_void *pmoal, t_void *pmem, t_u8 byte, t_u32 num)
{
	return __builtin_memset(pmem, byte, num);
}

static t_void *t_memcpy(t_void *pmoal, t_void *pdest, const t_void *psrc,
			t_u32 num)
{
	return __builtin_memcpy(pdest, psrc, num);
}

/* Same contract as moal_memcpy_ext(): never copy more than dest_size. */
static t_void *t_memcpy_ext(t_void *pmoal, t_void *pdest, const t_void *psrc,
			    t_u32 num, t_u32 dest_size)
{
	if (pdest && psrc && num && dest_size)
		__builtin_memcpy(pdest, psrc, num < dest_size ? num : dest_size);
	return pdest;
}

static t_void *t_memmove(t_void *pmoal, t_void *pdest, const t_void *psrc,
			 t_u32 num)
{
	return __builtin_memmove(pdest, psrc, num);
}

static t_s32 t_memcmp(t_void *pmoal, const t_void *pmem1, const t_void *pmem2,
		      t_u32 num)
{
	return __builtin_memcmp(pmem1, pmem2, num);
}

/* The profiles below carry no 802.11h element; a call would be a surprise. */
static int process_11h_calls;

mlan_status wlan_11h_process_bss_elem(mlan_adapter *pmadapter,
				      wlan_11h_bss_info_t *p11h_bss_info,
				      const t_u8 *pelement)
{
	process_11h_calls++;
	return MLAN_STATUS_SUCCESS;
}

/* ---- the scanned AP: a parent beacon with one non-transmitted profile ---- */
static const t_u8 parent_bssid[MLAN_MAC_ADDR_LENGTH] = {0x00, 0x50, 0x43,
							0x20, 0x30, 0x10};
static const t_u8 rate_values[] = {0x82, 0x84, 0x8b, 0x96, 0x0c,
				   0x12, 0x18, 0x24, 0x30, 0x48,
				   0x60, 0x6c, 0x16, 0x2c, 0x42};

static t_u8 parent_beacon[512];
static BSSDescriptor_t parent;
static IEEEtypes_MultiBSSID_t *parent_mbssid;

static mlan_adapter adapter;
static mlan_private priv;
static BSSDescriptor_t scan_table[MRVDRV_MAX_BSSID_LIST];
static t_u8 scan_store[DEFAULT_SCAN_BEACON_BUFFER];

static t_u8 *put_header(t_u8 *pos, t_u8 id, t_u8 len)
{
	*pos++ = id;
	*pos++ = len;
	return pos;
}

static t_u8 *put_ssid(t_u8 *pos, t_u8 len)
{
	t_u8 i;

	pos = put_header(pos, SSID, len);
	for (i = 0; i < len; i++)
		*pos++ = 'a' + (i % 26);
	return pos;
}

static t_u8 *put_rates(t_u8 *pos, t_u8 len)
{
	t_u8 i;

	pos = put_header(pos, SUPPORTED_RATES, len);
	for (i = 0; i < len; i++)
		*pos++ = rate_values[i % sizeof(rate_values)];
	return pos;
}

/* Parent beacon: fixed fields, SSID, Supported Rates, DS Parameter Set, then
 * one Multiple BSSID element whose only subelement is a non-transmitted BSSID
 * profile of {capability, SSID, Supported Rates, BSSID index 1}, then ERP.
 */
static void build_parent(t_u8 ssid_len, t_u8 rates_len)
{
	t_u8 *pos = parent_beacon;
	t_u8 profile_len = 4 + (2 + ssid_len) + (2 + rates_len) + 3;

	__builtin_memset(parent_beacon, 0, sizeof(parent_beacon));
	pos += BEACON_FIX_SIZE;
	pos = put_ssid(pos, 6);
	pos = put_rates(pos, 8);
	pos = put_header(pos, DS_PARAM_SET, 1);
	*pos++ = 36;

	parent_mbssid = (IEEEtypes_MultiBSSID_t *)pos;
	pos = put_header(pos, MULTI_BSSID, 1 + 2 + profile_len);
	*pos++ = 3; /* max BSSID indicator */
	pos = put_header(pos, NONTRANS_BSSID_PROFILE_SUBELEM_ID, profile_len);
	pos = put_header(pos, NONTX_BSSID_CAP, 2);
	*pos++ = 0x01;
	*pos++ = 0x00;
	pos = put_ssid(pos, ssid_len);
	pos = put_rates(pos, rates_len);
	pos = put_header(pos, MBSSID_INDEX, 1);
	*pos++ = 1;

	pos = put_header(pos, ERP_INFO, 1);
	*pos++ = 0;

	__builtin_memset(&parent, 0, sizeof(parent));
	__builtin_memcpy(parent.mac_address, parent_bssid,
			 sizeof(parent_bssid));
	parent.ssid.ssid_len = 6;
	__builtin_memcpy(parent.ssid.ssid, "abcdef", 6);
	parent.channel = 36;
	parent.multi_bssid_ap = MULTI_BSSID_AP;
	parent.pbeacon_buf = parent_beacon;
	parent.beacon_buf_size = (t_u32)(pos - parent_beacon);
}

static void reset_case(void)
{
	int i;

	for (i = 0; i < block_count; i++)
		free(blocks[i].ptr);
	__builtin_memset(blocks, 0, sizeof(blocks));
	__builtin_memset(alloc_sizes, 0, sizeof(alloc_sizes));
	block_count = alloc_calls = fail_alloc_call = injected_failures = 0;
	null_frees = foreign_frees = double_frees = 0;
	desc_frees = 0;
	desc_pbeacon_buf = MNULL;
	desc_beacon_buf_size = 0;
	process_11h_calls = 0;

	__builtin_memset(&adapter, 0, sizeof(adapter));
	__builtin_memset(&priv, 0, sizeof(priv));
	__builtin_memset(scan_table, 0, sizeof(scan_table));
	__builtin_memset(scan_store, 0, sizeof(scan_store));
	adapter.callbacks.moal_malloc = t_malloc;
	adapter.callbacks.moal_mfree = t_mfree;
	adapter.callbacks.moal_memset = t_memset;
	adapter.callbacks.moal_memcpy = t_memcpy;
	adapter.callbacks.moal_memcpy_ext = t_memcpy_ext;
	adapter.callbacks.moal_memmove = t_memmove;
	adapter.callbacks.moal_memcmp = t_memcmp;
	adapter.pscan_table = scan_table;
	adapter.bcn_buf = scan_store;
	adapter.bcn_buf_size = sizeof(scan_store);
	adapter.pbcn_buf_end = scan_store;
	priv.adapter = &adapter;
}

static t_u32 parse(t_u8 ssid_len, t_u8 rates_len, int fail_call)
{
	t_u32 num_in_table = 0;

	build_parent(ssid_len, rates_len);
	reset_case();
	fail_alloc_call = fail_call;
	wlan_parse_multi_bssid_ie(&priv, &parent, parent_mbssid, &num_in_table);
	return num_in_table;
}

/* Checks every scenario shares: nothing lost, nothing freed wrongly. */
static void expect_clean_heap(const char *leak_kind, const char *scenario)
{
	expect_long(leak_kind, scenario, live_blocks(), 0,
		    "allocations still live after the parser returns");
	expect_long("keep", scenario, foreign_frees, 0,
		    "frees of an address the allocator did not hand out");
	expect_long("keep", scenario, double_frees, 0,
		    "second frees of one block");
	expect_long("keep", scenario, harness_errors, 0,
		    "allocator bookkeeping errors");
	expect_long("keep", scenario, process_11h_calls, 0,
		    "802.11h element handler calls");
}

/* The checks below are only as good as the allocator: show that it can report
 * each of the three faults they look for.
 */
static void test_allocator_reports_faults(void)
{
	const char *scenario = "allocator";
	t_u8 *first = MNULL, *second = MNULL;

	build_parent(MRVDRV_MAX_SSID_LENGTH, WLAN_SUPPORTED_RATES);
	reset_case();
	t_malloc(MNULL, 8, MLAN_MEM_DEF, &first);
	t_malloc(MNULL, 8, MLAN_MEM_DEF, &second);
	t_mfree(MNULL, first);
	expect_long("keep", scenario, live_blocks(), 1,
		    "an allocation that is never freed stays counted");
	t_mfree(MNULL, first);
	expect_long("keep", scenario, double_frees, 1,
		    "a second free of one block is rejected");
	t_mfree(MNULL, parent_beacon);
	expect_long("keep", scenario, foreign_frees, 1,
		    "a free of the parent beacon buffer is rejected");
}

static t_u32 valid_update_alloc_size;

static void test_valid_profile(void)
{
	const char *scenario = "valid profile";
	t_u32 added = parse(MRVDRV_MAX_SSID_LENGTH, WLAN_SUPPORTED_RATES, 0);
	BSSDescriptor_t *stored = &scan_table[0];

	expect_long("keep", scenario, added, 1, "scan table entries");
	expect_long("keep", scenario, alloc_calls, UPDATE_ALLOC_CALL,
		    "allocation calls");
	expect_long("keep", scenario, alloc_sizes[1], sizeof(BSSDescriptor_t),
		    "size of the second allocation (the BSS descriptor)");
	expect_long("keep", scenario, stored->ssid.ssid_len,
		    MRVDRV_MAX_SSID_LENGTH, "stored SSID length");
	expect_long("keep", scenario, stored->mac_address[5], 0x11,
		    "last octet of the stored BSSID");
	expect_long("keep", scenario, stored->multi_bssid_ap,
		    MULTI_BSSID_SUB_AP, "stored multi-BSSID role");
	expect_long("keep", scenario, stored->beacon_buf_size,
		    alloc_sizes[UPDATE_ALLOC_CALL - 1],
		    "stored beacon size (the fourth allocation's size)");
	expect_long("keep", scenario,
		    stored->pbeacon_buf >= scan_store &&
			    stored->pbeacon_buf <
				    scan_store + sizeof(scan_store),
		    1, "stored beacon lies in the adapter's beacon store");
	expect_clean_heap("keep", scenario);
	valid_update_alloc_size = alloc_sizes[UPDATE_ALLOC_CALL - 1];
}

/* A profile that reaches the allocation in wlan_update_nonTx_bss_desc() and
 * is then rejected by a length check.
 */
static void test_rejected_profile(const char *scenario, t_u8 ssid_len,
				  t_u8 rates_len)
{
	t_u32 added = parse(ssid_len, rates_len, 0);

	expect_long("keep", scenario, alloc_calls, UPDATE_ALLOC_CALL,
		    "allocation calls");
	expect_long("keep", scenario, added, 0, "scan table entries");
	expect_long("keep", scenario, desc_frees, 1, "BSS descriptors freed");
	expect_long("change", scenario, desc_pbeacon_buf == MNULL, 1,
		    "freed descriptor's beacon pointer is cleared");
	expect_long("change", scenario, desc_beacon_buf_size, 0,
		    "freed descriptor's beacon size");
	expect_clean_heap("change", scenario);
}

/* The allocation in wlan_update_nonTx_bss_desc() itself fails.  The new
 * descriptor is a copy of the parent's, so its beacon pointer is still the
 * parent's buffer, which production must not free.
 */
static void test_update_alloc_failure(void)
{
	const char *scenario = "beacon buffer allocation failure";
	t_u32 added = parse(MRVDRV_MAX_SSID_LENGTH, WLAN_SUPPORTED_RATES,
			    UPDATE_ALLOC_CALL);

	expect_long("keep", scenario, injected_failures, 1,
		    "injected allocation failures");
	expect_long("keep", scenario, alloc_calls, UPDATE_ALLOC_CALL,
		    "allocation calls");
	expect_long("keep", scenario, alloc_sizes[UPDATE_ALLOC_CALL - 1],
		    valid_update_alloc_size,
		    "size of the failed allocation (the valid profile's fourth)");
	expect_long("keep", scenario, added, 0, "scan table entries");
	expect_long("keep", scenario, desc_frees, 1, "BSS descriptors freed");
	expect_long("keep", scenario, desc_pbeacon_buf == parent_beacon, 1,
		    "freed descriptor still points at the parent beacon buffer");
	expect_clean_heap("keep", scenario);
}

int main(void)
{
	test_allocator_reports_faults();
	test_valid_profile();
	test_rejected_profile("SSID length 33", MRVDRV_MAX_SSID_LENGTH + 1,
			      WLAN_SUPPORTED_RATES);
	test_rejected_profile("Supported Rates length 15",
			      MRVDRV_MAX_SSID_LENGTH, WLAN_SUPPORTED_RATES + 1);
	test_update_alloc_failure();
	reset_case();

	printf("mbssid-leak host test: %d failure(s), %d change check(s), %d keep check(s)\n",
	       failures, change_checks, keep_checks);
	return failures ? 1 : 0;
}
