/* Host test for issue #143.
 *
 * Both scan parsers of mlan/mlan_scan.c, wlan_interpret_bss_desc_with_ie()
 * and wlan_update_nonTx_bss_desc(), read the fields of an OWE transition
 * vendor element (OUI 50:6f:9a, type 0x1c) at fixed offsets from the start of
 * the element: the transition BSSID at 6, the SSID length at 12 and the SSID
 * at 13.  This test feeds them elements that are too short to hold those
 * fields and checks that nothing from beyond the element reaches the BSS
 * descriptor.
 *
 * Both parsers ignore an OWE transition element that is too short for the
 * SSID it declares, or whose SSID length is 0 or above 32: the entry keeps
 * OWE transition mode 0, the parser still reports success and the elements
 * behind it are parsed.  The test checks that as well.
 *
 * mlan/mlan_scan.c is included whole so that the test can call the static
 * parsers.  The first one is called directly with the bytes of one scan
 * response entry.  The second one is entered through
 * wlan_parse_multi_bssid_ie(), which builds its input from a parent beacon
 * and a non-transmitted BSSID profile.  Production functions the test does
 * not reach are dropped at link time.
 *
 * The runner builds the test twice.
 *  - guard build: every buffer a parser reads is followed by GUARD bytes that
 *    hold GUARD_BYTE, a valid transition SSID length.  A read that lands
 *    there does not harm the test process and goes on to copy, so the checks
 *    can count the bytes that came from beyond the element and from beyond
 *    the buffer.
 *  - address sanitizer build (OWE_TEST_NO_GUARD): the buffers have their
 *    exact size, so the sanitizer stops the test at the first read beyond
 *    one.
 *
 * [change] checks fail on the code before #143.  [keep] checks hold on both.
 *
 * With one argument the test runs only the scenario of that name.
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

#ifdef OWE_TEST_NO_GUARD
#define GUARD 0
#else
#define GUARD 64
#endif
#define GUARD_BYTE 0x20

#define MAX_BLOCKS 16
#define OWE_FIELDS_OFFSET (sizeof(IEEEtypes_Header_t) + 4)
#define GOOD_SSID "owe-net"
#define GOOD_SSID_LEN 7
/* the 32 SSID bytes put_owe() writes for OWE_SSID_LEN_32 */
#define MAX_SSID "ABCDEFGHIJKLMNOPQRSTUVWXYZABCDEF"
/* The descriptor's transition BSSID and SSID bytes hold this before a parser
 * runs, so that the checks can tell which of them the parser wrote.  No input
 * of this test contains the value.
 */
#define UNTOUCHED 0xee

static int failures;
static int change_checks;
static int keep_checks;
static int harness_errors;

static void expect_long(const char *kind, const char *scenario, long actual,
			long expected, const char *name)
{
	if (kind[0] == 'c')
		change_checks++;
	else
		keep_checks++;
	if (actual == expected) {
		printf("PASS owe-len [%s]: %s: %s = %ld\n", kind, scenario, name,
		       actual);
	} else {
		printf("FAIL owe-len [%s]: %s: %s = %ld, expected %ld\n", kind,
		       scenario, name, actual, expected);
		failures++;
	}
}

/* ---- buffers with a guard behind them ---- */
struct block {
	t_u8 *ptr;
	t_u32 size;
};

static struct block blocks[MAX_BLOCKS];
static int block_count;

/* The BSS descriptor of the non-transmitted profile, as it was when the
 * generator freed it.  It is freed on both the accepted and the rejected path.
 */
static int desc_frees;
static BSSDescriptor_t freed_desc;

static t_u8 *guarded_alloc(t_u32 size, t_u8 fill)
{
	t_u8 *buf;

	if (block_count >= MAX_BLOCKS) {
		harness_errors++;
		return MNULL;
	}
	buf = malloc(size + GUARD);
	if (!buf) {
		harness_errors++;
		return MNULL;
	}
	__builtin_memset(buf, fill, size);
#if GUARD
	__builtin_memset(buf + size, GUARD_BYTE, GUARD);
#endif
	blocks[block_count].ptr = buf;
	blocks[block_count].size = size;
	block_count++;
	return buf;
}

static mlan_status t_malloc(t_void *pmoal, t_u32 size, t_u32 flag,
			    t_u8 **ppbuf)
{
	/* moal_malloc() zeroes a MLAN_MEM_DEF block; the fill keeps the test
	 * from relying on that.
	 */
	*ppbuf = guarded_alloc(size, 0xa5);
	return *ppbuf ? MLAN_STATUS_SUCCESS : MLAN_STATUS_FAILURE;
}

/* The memory stays until the case ends, so that the checks can still read a
 * buffer that production has released.
 */
static mlan_status t_mfree(t_void *pmoal, t_u8 *pbuf)
{
	int i;

	for (i = 0; i < block_count; i++) {
		if (blocks[i].ptr != pbuf)
			continue;
		if (blocks[i].size == sizeof(BSSDescriptor_t)) {
			desc_frees++;
			__builtin_memcpy(&freed_desc, pbuf, sizeof(freed_desc));
		}
		return MLAN_STATUS_SUCCESS;
	}
	return MLAN_STATUS_FAILURE;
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

/* No scenario carries an 802.11h element. */
mlan_status wlan_11h_process_bss_elem(mlan_adapter *pmadapter,
				      wlan_11h_bss_info_t *p11h_bss_info,
				      const t_u8 *pelement)
{
	harness_errors++;
	return MLAN_STATUS_SUCCESS;
}

/* ---- element builders ---- */
static const t_u8 bssid[MLAN_MAC_ADDR_LENGTH] = {0x00, 0x50, 0x43,
						 0x20, 0x30, 0x10};
static const t_u8 trans_bssid[MLAN_MAC_ADDR_LENGTH] = {0x02, 0x50, 0x43,
						       0x20, 0x30, 0x11};
static const t_u8 owe_oui_type[4] = {0x50, 0x6f, 0x9a, 0x1c};
static const t_u8 rate_values[] = {0x82, 0x84, 0x8b, 0x96};

enum owe_kind {
	OWE_NONE,
	OWE_GOOD, /* BSSID, SSID length 7, 7 bytes of SSID */
	OWE_SHORT, /* length 4: OUI and type only */
	OWE_NO_SSID_LEN, /* length 10: OUI, type and BSSID only */
	OWE_ONE_SHORT, /* BSSID, SSID length 7, 6 bytes of SSID */
	OWE_TRUNCATED, /* BSSID, SSID length 32, no SSID bytes */
	OWE_SSID_LEN_0, /* BSSID, SSID length 0 */
	OWE_SSID_LEN_32, /* BSSID, SSID length 32, 32 bytes of SSID: the maximum */
	OWE_SSID_LEN_33, /* BSSID, SSID length 33, 33 bytes of SSID */
};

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

static t_u8 *put_rates(t_u8 *pos)
{
	pos = put_header(pos, SUPPORTED_RATES, sizeof(rate_values));
	__builtin_memcpy(pos, rate_values, sizeof(rate_values));
	return pos + sizeof(rate_values);
}

static t_u8 *put_owe(t_u8 *pos, enum owe_kind kind)
{
	t_u8 ssid_len = 0, present = 0, i;

	if (kind == OWE_NONE)
		return pos;
	if (kind == OWE_SHORT) {
		pos = put_header(pos, VENDOR_SPECIFIC_221, sizeof(owe_oui_type));
		__builtin_memcpy(pos, owe_oui_type, sizeof(owe_oui_type));
		return pos + sizeof(owe_oui_type);
	}
	if (kind == OWE_NO_SSID_LEN) {
		pos = put_header(pos, VENDOR_SPECIFIC_221,
				 sizeof(owe_oui_type) + MLAN_MAC_ADDR_LENGTH);
		__builtin_memcpy(pos, owe_oui_type, sizeof(owe_oui_type));
		pos += sizeof(owe_oui_type);
		__builtin_memcpy(pos, trans_bssid, sizeof(trans_bssid));
		return pos + sizeof(trans_bssid);
	}
	if (kind == OWE_GOOD) {
		ssid_len = present = GOOD_SSID_LEN;
	} else if (kind == OWE_ONE_SHORT) {
		ssid_len = GOOD_SSID_LEN;
		present = GOOD_SSID_LEN - 1;
	} else if (kind == OWE_TRUNCATED) {
		ssid_len = MRVDRV_MAX_SSID_LENGTH;
	} else if (kind == OWE_SSID_LEN_32) {
		ssid_len = present = MRVDRV_MAX_SSID_LENGTH;
	} else if (kind == OWE_SSID_LEN_33) {
		ssid_len = present = MRVDRV_MAX_SSID_LENGTH + 1;
	}

	pos = put_header(pos, VENDOR_SPECIFIC_221,
			 sizeof(owe_oui_type) + MLAN_MAC_ADDR_LENGTH + 1 +
				 present);
	__builtin_memcpy(pos, owe_oui_type, sizeof(owe_oui_type));
	pos += sizeof(owe_oui_type);
	__builtin_memcpy(pos, trans_bssid, sizeof(trans_bssid));
	pos += sizeof(trans_bssid);
	*pos++ = ssid_len;
	for (i = 0; i < present; i++)
		*pos++ = kind == OWE_GOOD ? GOOD_SSID[i] : 'A' + (i % 26);
	return pos;
}

/* ---- what one parser run produced ---- */
static struct {
	mlan_status ret;
	BSSDescriptor_t desc;
	const t_u8 *elem; /* the OWE element as the parser saw it */
	const t_u8 *elem_end;
	const t_u8 *buf_end; /* end of the buffer the parser was given */
	/* offset of the 20/40 BSS Coexistence element behind the OWE element
	 * in the buffer wlan_update_nonTx_bss_desc() read, 0 if there is none
	 */
	long behind_offset;
} out;

static mlan_adapter adapter;
static mlan_private priv;
static BSSDescriptor_t scan_table[MRVDRV_MAX_BSSID_LIST];
static t_u8 scan_store[DEFAULT_SCAN_BEACON_BUFFER];

static void reset_case(t_u32 fw_cap_info)
{
	int i;

	for (i = 0; i < block_count; i++)
		free(blocks[i].ptr);
	__builtin_memset(blocks, 0, sizeof(blocks));
	block_count = 0;
	desc_frees = 0;
	__builtin_memset(&freed_desc, 0, sizeof(freed_desc));
	__builtin_memset(&out, 0, sizeof(out));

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
	adapter.fw_cap_info = fw_cap_info;
	priv.adapter = &adapter;
}

static void mark_untouched(BSSDescriptor_t *desc)
{
	__builtin_memset(desc->trans_mac_address, UNTOUCHED,
			 sizeof(desc->trans_mac_address));
	__builtin_memset(desc->trans_ssid.ssid, UNTOUCHED,
			 sizeof(desc->trans_ssid.ssid));
}

/* What the transition BSSID and SSID bytes hold after the same run without an
 * OWE element.  An ignored element has to leave exactly that.  They are not
 * all UNTOUCHED: wlan_update_nonTx_bss_desc() clears the first bytes of the
 * transition BSSID when it takes the profile's SSID.
 */
static struct {
	t_u8 mac[MLAN_MAC_ADDR_LENGTH];
	t_u8 ssid[MRVDRV_MAX_SSID_LENGTH];
} untouched;

static void remember_untouched(void)
{
	t_u32 i;

	__builtin_memcpy(untouched.mac, out.desc.trans_mac_address,
			 sizeof(untouched.mac));
	__builtin_memcpy(untouched.ssid, out.desc.trans_ssid.ssid,
			 sizeof(untouched.ssid));
	/* the marking has to be what the reference run ends with */
	for (i = 0; i < sizeof(untouched.ssid); i++)
		if (untouched.ssid[i] != UNTOUCHED)
			harness_errors++;
	if (untouched.mac[MLAN_MAC_ADDR_LENGTH - 1] != UNTOUCHED)
		harness_errors++;
}

/* 1 when the transition BSSID and SSID bytes are those of the run without an
 * OWE element.
 */
static long fields_untouched(void)
{
	return !__builtin_memcmp(out.desc.trans_mac_address, untouched.mac,
				 sizeof(untouched.mac)) &&
	       !__builtin_memcmp(out.desc.trans_ssid.ssid, untouched.ssid,
				 sizeof(untouched.ssid));
}

#if GUARD
/* Number of bytes of the descriptor's OWE transition fields that the parser
 * took from at or beyond `limit`, given that it read them at the fixed
 * offsets from `elem`.  It does not depend on the transition mode the parser
 * recorded: only bytes that differ from the run without an OWE element count.
 */
static long taken_beyond(const t_u8 *limit)
{
	const t_u8 *mac, *len, *ssid;
	long count = 0;
	t_u32 i;

	if (!out.elem)
		return -1;
	mac = out.elem + OWE_FIELDS_OFFSET;
	len = mac + MLAN_MAC_ADDR_LENGTH;
	ssid = len + 1;
	for (i = 0; i < MLAN_MAC_ADDR_LENGTH; i++)
		count += mac + i >= limit &&
			 out.desc.trans_mac_address[i] != untouched.mac[i] &&
			 out.desc.trans_mac_address[i] == mac[i];
	count += len >= limit && out.desc.trans_ssid.ssid_len &&
		 out.desc.trans_ssid.ssid_len == *len;
	for (i = 0; i < MRVDRV_MAX_SSID_LENGTH; i++)
		count += ssid + i >= limit &&
			 out.desc.trans_ssid.ssid[i] != untouched.ssid[i] &&
			 out.desc.trans_ssid.ssid[i] == ssid[i];
	return count;
}
#endif

/* ---- wlan_interpret_bss_desc_with_ie(): one legacy scan response entry ----
 *
 * {beacon size}{BSSID}{RSSI}{timestamp, interval, capability}
 * [SSID][Supported Rates]{first}[DS Parameter Set]{tail}{last}
 *
 * tail is [ERP][TIM].  The entry ends where the buffer ends.
 */
static void run_main_once(t_u8 ssid_len, enum owe_kind first, int tail,
			  enum owe_kind last, t_u32 fw_cap_info)
{
	const t_u32 ie_offset = 2 + MLAN_MAC_ADDR_LENGTH + 1 + BEACON_FIX_SIZE;
	t_u8 ie[192];
	t_u8 *pos = ie, *owe = MNULL, *buf, *cursor;
	t_u32 ie_len, beacon_size, total, left;

	pos = put_ssid(pos, ssid_len);
	pos = put_rates(pos);
	if (first != OWE_NONE)
		owe = pos;
	pos = put_owe(pos, first);
	pos = put_header(pos, DS_PARAM_SET, 1);
	*pos++ = 36;
	if (tail) {
		pos = put_header(pos, ERP_INFO, 1);
		*pos++ = 0;
		pos = put_header(pos, 5, 4); /* TIM */
		*pos++ = 0;
		*pos++ = 1;
		*pos++ = 0;
		*pos++ = 0;
	}
	if (last != OWE_NONE)
		owe = pos;
	pos = put_owe(pos, last);
	ie_len = (t_u32)(pos - ie);

	reset_case(fw_cap_info);
	beacon_size = ie_offset - 2 + ie_len;
	total = 2 + beacon_size;
	buf = guarded_alloc(total, 0);
	if (!buf)
		return;
	buf[0] = (t_u8)(beacon_size & 0xff);
	buf[1] = (t_u8)(beacon_size >> 8);
	__builtin_memcpy(buf + 2, bssid, sizeof(bssid));
	buf[2 + MLAN_MAC_ADDR_LENGTH] = 0xc8; /* RSSI */
	__builtin_memcpy(buf + ie_offset, ie, ie_len);

	cursor = buf;
	left = total;
	mark_untouched(&out.desc);
	out.ret = wlan_interpret_bss_desc_with_ie(&adapter, &out.desc, &cursor,
						  &left, MFALSE);
	if (owe) {
		out.elem = buf + ie_offset + (owe - ie);
		out.elem_end = out.elem + sizeof(IEEEtypes_Header_t) +
			       out.elem[1];
	}
	out.buf_end = buf + total;
}

/* The same entry without an OWE element first, for fields_untouched(). */
static void run_main(t_u8 ssid_len, enum owe_kind first, int tail,
		     enum owe_kind last, t_u32 fw_cap_info)
{
	run_main_once(ssid_len, OWE_NONE, tail, OWE_NONE, fw_cap_info);
	remember_untouched();
	run_main_once(ssid_len, first, tail, last, fw_cap_info);
}

/* ---- wlan_update_nonTx_bss_desc(): through the Multiple BSSID element ----
 *
 * Parent beacon: fixed fields, SSID, Supported Rates, DS Parameter Set, one
 * Multiple BSSID element, ERP, {after_erp}, {tail}.  The Multiple BSSID
 * element has one non-transmitted BSSID profile of {capability, SSID,
 * Supported Rates, BSSID index 1, {in_profile}}.  tail is a 20/40 BSS
 * Coexistence element, whose offset the parser records.
 *
 * wlan_gen_new_ie() copies the parent's elements in order and then appends
 * the profile's elements that the parent does not have.  The result is
 * copied into a buffer of exactly its size, which is what the parser reads.
 */
static t_u8 parent_beacon[512];
static BSSDescriptor_t parent;
static IEEEtypes_MultiBSSID_t *parent_mbssid;

static void build_parent(enum owe_kind in_profile, enum owe_kind after_erp,
			 int tail)
{
	t_u8 *pos = parent_beacon;
	t_u8 *mbssid_len, *profile_len, *profile;

	__builtin_memset(parent_beacon, 0, sizeof(parent_beacon));
	pos += BEACON_FIX_SIZE;
	pos = put_ssid(pos, 6);
	pos = put_rates(pos);
	pos = put_header(pos, DS_PARAM_SET, 1);
	*pos++ = 36;

	parent_mbssid = (IEEEtypes_MultiBSSID_t *)pos;
	pos = put_header(pos, MULTI_BSSID, 0);
	mbssid_len = pos - 1;
	*pos++ = 3; /* max BSSID indicator */
	pos = put_header(pos, NONTRANS_BSSID_PROFILE_SUBELEM_ID, 0);
	profile_len = pos - 1;
	profile = pos;
	pos = put_header(pos, NONTX_BSSID_CAP, 2);
	*pos++ = 0x01;
	*pos++ = 0x00;
	pos = put_ssid(pos, 8);
	pos = put_rates(pos);
	pos = put_header(pos, MBSSID_INDEX, 1);
	*pos++ = 1;
	pos = put_owe(pos, in_profile);
	*profile_len = (t_u8)(pos - profile);
	*mbssid_len = (t_u8)(1 + 2 + (pos - profile));

	pos = put_header(pos, ERP_INFO, 1);
	*pos++ = 0;
	pos = put_owe(pos, after_erp);
	if (tail) {
		pos = put_header(pos, BSSCO_2040, 1);
		*pos++ = 0;
	}

	__builtin_memset(&parent, 0, sizeof(parent));
	/* the new entry starts as a copy of the parent's descriptor */
	mark_untouched(&parent);
	__builtin_memcpy(parent.mac_address, bssid, sizeof(bssid));
	parent.ssid.ssid_len = 6;
	__builtin_memcpy(parent.ssid.ssid, "abcdef", 6);
	parent.channel = 36;
	parent.multi_bssid_ap = MULTI_BSSID_AP;
	parent.pbeacon_buf = parent_beacon;
	parent.beacon_buf_size = (t_u32)(pos - parent_beacon);
}

/* The first OWE transition element (owe != 0) or the first element with the
 * given ID.
 */
static const t_u8 *find_elem(const t_u8 *ie, t_u32 len, int owe, t_u8 id)
{
	t_u32 offset = 0, total;

	while (offset + sizeof(IEEEtypes_Header_t) <= len) {
		total = sizeof(IEEEtypes_Header_t) + ie[offset + 1];
		if (offset + total > len)
			break;
		if (!owe && ie[offset] == id)
			return ie + offset;
		if (owe && ie[offset] == VENDOR_SPECIFIC_221 &&
		    ie[offset + 1] >= sizeof(owe_oui_type) &&
		    !__builtin_memcmp(ie + offset + sizeof(IEEEtypes_Header_t),
				      owe_oui_type, sizeof(owe_oui_type)))
			return ie + offset;
		offset += total;
	}
	return MNULL;
}

/* Returns the number of entries added to the scan table. */
static t_u32 run_nontx_once(enum owe_kind in_profile, enum owe_kind after_erp,
			    int tail)
{
	const struct block *beacon;
	const t_u8 *behind;
	t_u32 added = 0;

	build_parent(in_profile, after_erp, tail);
	reset_case(FW_CAPINFO_EMBEDDED_OWE_SUPPORT);
	wlan_parse_multi_bssid_ie(&priv, &parent, parent_mbssid, &added);

	__builtin_memcpy(&out.desc, &freed_desc, sizeof(out.desc));
	/* The last allocation is the buffer wlan_update_nonTx_bss_desc() made
	 * for the new entry: the fixed fields, then the elements it parses.
	 */
	if (block_count) {
		beacon = &blocks[block_count - 1];
		if (beacon->size > BEACON_FIX_SIZE) {
			out.elem = find_elem(beacon->ptr + BEACON_FIX_SIZE,
					     beacon->size - BEACON_FIX_SIZE, 1,
					     0);
			behind = find_elem(beacon->ptr + BEACON_FIX_SIZE,
					   beacon->size - BEACON_FIX_SIZE, 0,
					   BSSCO_2040);
			if (behind)
				out.behind_offset = behind - beacon->ptr;
			out.buf_end = beacon->ptr + beacon->size;
		}
	}
	if (out.elem)
		out.elem_end = out.elem + sizeof(IEEEtypes_Header_t) +
			       out.elem[1];
	return added;
}

/* The same beacon without an OWE element first, for fields_untouched(). */
static t_u32 run_nontx(enum owe_kind in_profile, enum owe_kind after_erp,
		       int tail)
{
	run_nontx_once(OWE_NONE, OWE_NONE, tail);
	remember_untouched();
	return run_nontx_once(in_profile, after_erp, tail);
}

/* ---- checks ---- */
static void expect_reached(const char *scenario)
{
	expect_long("keep", scenario, out.elem != MNULL, 1,
		    "the OWE element is in the buffer the parser read");
}

/* An element too short for the fields the parser reads.  buffer_kind is
 * "change" when the element is the last thing in the buffer.
 */
static void expect_nothing_from_outside(const char *scenario,
					const char *buffer_kind)
{
	expect_reached(scenario);
	expect_long("change", scenario, out.desc.owe_transition_mode, 0,
		    "OWE transition mode recorded");
	expect_long("change", scenario, out.desc.trans_ssid.ssid_len, 0,
		    "transition SSID length recorded");
	expect_long("change", scenario, fields_untouched(), 1,
		    "transition BSSID and SSID bytes left as they were");
#if GUARD
	expect_long("change", scenario, taken_beyond(out.elem_end), 0,
		    "bytes taken from beyond the end of the element");
	expect_long(buffer_kind, scenario, taken_beyond(out.buf_end), 0,
		    "bytes taken from beyond the end of the buffer");
#endif
}

/* A well-formed element with the given SSID. */
static void expect_fields_taken(const char *scenario, const char *ssid,
				t_u8 ssid_len)
{
	expect_reached(scenario);
	expect_long("keep", scenario, out.desc.owe_transition_mode,
		    OWE_TRANS_MODE_OPEN, "OWE transition mode recorded");
	expect_long("keep", scenario, out.desc.trans_ssid.ssid_len, ssid_len,
		    "transition SSID length recorded");
	expect_long("keep", scenario,
		    !__builtin_memcmp(out.desc.trans_ssid.ssid, ssid, ssid_len),
		    1, "transition SSID is the element's");
	expect_long("keep", scenario,
		    !__builtin_memcmp(out.desc.trans_mac_address, trans_bssid,
				      sizeof(trans_bssid)),
		    1, "transition BSSID is the element's");
#if GUARD
	expect_long("keep", scenario, taken_beyond(out.elem_end), 0,
		    "bytes taken from beyond the end of the element");
#endif
}

/* ---- scenarios ---- */
static void main_well_formed(const char *scenario)
{
	run_main(6, OWE_GOOD, 0, OWE_NONE, FW_CAPINFO_EMBEDDED_OWE_SUPPORT);
	expect_long("keep", scenario, out.ret == MLAN_STATUS_SUCCESS, 1,
		    "parser reports success");
	expect_fields_taken(scenario, GOOD_SSID, GOOD_SSID_LEN);
	expect_long("keep", scenario, out.desc.channel, 36,
		    "channel from the DS element behind the OWE element");
}

/* The longest SSID the descriptor holds. */
static void main_ssid_len_32(const char *scenario)
{
	run_main(6, OWE_SSID_LEN_32, 0, OWE_NONE,
		 FW_CAPINFO_EMBEDDED_OWE_SUPPORT);
	expect_long("keep", scenario, out.ret == MLAN_STATUS_SUCCESS, 1,
		    "parser reports success");
	expect_fields_taken(scenario, MAX_SSID, MRVDRV_MAX_SSID_LENGTH);
	expect_long("keep", scenario, out.desc.channel, 36,
		    "channel from the DS element behind the OWE element");
}

static void main_capability_off(const char *scenario)
{
	run_main(6, OWE_NONE, 0, OWE_SHORT, 0);
	expect_reached(scenario);
	expect_long("keep", scenario, out.ret == MLAN_STATUS_SUCCESS, 1,
		    "parser reports success");
	expect_long("keep", scenario, out.desc.owe_transition_mode, 0,
		    "OWE transition mode recorded");
	expect_long("keep", scenario, out.desc.trans_ssid.ssid_len, 0,
		    "transition SSID length recorded");
	expect_long("keep", scenario, fields_untouched(), 1,
		    "transition BSSID and SSID bytes left as they were");
}

/* An element too short for its fields, last in the entry. */
static void main_too_short_last(const char *scenario, enum owe_kind kind)
{
	run_main(6, OWE_NONE, 0, kind, FW_CAPINFO_EMBEDDED_OWE_SUPPORT);
	expect_long("keep", scenario, out.ret == MLAN_STATUS_SUCCESS, 1,
		    "parser reports success");
	expect_nothing_from_outside(scenario, "change");
}

static void main_short_last(const char *scenario)
{
	main_too_short_last(scenario, OWE_SHORT);
}

static void main_no_ssid_len_last(const char *scenario)
{
	main_too_short_last(scenario, OWE_NO_SSID_LEN);
}

static void main_one_short_last(const char *scenario)
{
	main_too_short_last(scenario, OWE_ONE_SHORT);
}

static void main_truncated_last(const char *scenario)
{
	main_too_short_last(scenario, OWE_TRUNCATED);
}

/* The bytes behind the short element are the DS, ERP and TIM elements, so the
 * parser's reads stay inside the buffer and only the values show them.
 */
static void main_short_middle(const char *scenario)
{
	run_main(6, OWE_SHORT, 1, OWE_NONE, FW_CAPINFO_EMBEDDED_OWE_SUPPORT);
	expect_long("keep", scenario, out.ret == MLAN_STATUS_SUCCESS, 1,
		    "parser reports success");
	expect_nothing_from_outside(scenario, "keep");
	expect_long("keep", scenario, out.desc.channel, 36,
		    "channel from the DS element behind the OWE element");
}

/* A transition SSID length of 0 or above 32 in an element that is as long as
 * it says.  Before #143 the parser stopped at such an element without
 * reporting a failure, so the DS element behind it went unparsed.
 */
static void main_bad_ssid_len(const char *scenario, enum owe_kind kind)
{
	run_main(6, kind, 0, OWE_NONE, FW_CAPINFO_EMBEDDED_OWE_SUPPORT);
	expect_reached(scenario);
	expect_long("keep", scenario, out.ret == MLAN_STATUS_SUCCESS, 1,
		    "parser reports success");
	expect_long("keep", scenario, out.desc.owe_transition_mode, 0,
		    "OWE transition mode recorded");
	expect_long("keep", scenario, out.desc.trans_ssid.ssid_len, 0,
		    "transition SSID length recorded");
	expect_long("keep", scenario, fields_untouched(), 1,
		    "transition BSSID and SSID bytes left as they were");
	expect_long("change", scenario, out.desc.channel, 36,
		    "channel from the DS element behind the OWE element");
}

static void main_ssid_len_0(const char *scenario)
{
	main_bad_ssid_len(scenario, OWE_SSID_LEN_0);
}

static void main_ssid_len_33(const char *scenario)
{
	main_bad_ssid_len(scenario, OWE_SSID_LEN_33);
}

/* For contrast: an SSID element above 32 bytes fails the whole entry. */
static void main_ssid_element_33(const char *scenario)
{
	run_main(MRVDRV_MAX_SSID_LENGTH + 1, OWE_NONE, 0, OWE_NONE,
		 FW_CAPINFO_EMBEDDED_OWE_SUPPORT);
	expect_long("keep", scenario, out.ret == MLAN_STATUS_SUCCESS, 0,
		    "parser reports success");
}

static void nontx_well_formed(const char *scenario)
{
	t_u32 added = run_nontx(OWE_GOOD, OWE_NONE, 0);

	expect_long("keep", scenario, desc_frees, 1,
		    "BSS descriptors the generator freed");
	expect_long("keep", scenario, added, 1, "scan table entries");
	expect_fields_taken(scenario, GOOD_SSID, GOOD_SSID_LEN);
}

static void nontx_ssid_len_32(const char *scenario)
{
	t_u32 added = run_nontx(OWE_SSID_LEN_32, OWE_NONE, 0);

	expect_long("keep", scenario, added, 1, "scan table entries");
	expect_fields_taken(scenario, MAX_SSID, MRVDRV_MAX_SSID_LENGTH);
}

static void expect_behind_parsed(const char *kind, const char *scenario)
{
	expect_long("keep", scenario, out.behind_offset > 0, 1,
		    "the 20/40 BSS Coexistence element is in the buffer the parser read");
	expect_long(kind, scenario, out.desc.bss_co_2040_offset,
		    out.behind_offset,
		    "offset recorded for the 20/40 BSS Coexistence element behind the OWE element");
}

/* The OWE element comes from the parent beacon and has the 20/40 BSS
 * Coexistence element behind it.
 */
static void nontx_well_formed_parent(const char *scenario)
{
	t_u32 added = run_nontx(OWE_NONE, OWE_GOOD, 1);

	expect_long("keep", scenario, added, 1, "scan table entries");
	expect_fields_taken(scenario, GOOD_SSID, GOOD_SSID_LEN);
	expect_behind_parsed("keep", scenario);
}

/* Same as main_bad_ssid_len(): before #143 the element behind went unparsed. */
static void nontx_bad_ssid_len(const char *scenario, enum owe_kind kind)
{
	t_u32 added = run_nontx(OWE_NONE, kind, 1);

	expect_reached(scenario);
	expect_long("keep", scenario, added, 1, "scan table entries");
	expect_long("keep", scenario, out.desc.owe_transition_mode, 0,
		    "OWE transition mode recorded");
	expect_long("keep", scenario, out.desc.trans_ssid.ssid_len, 0,
		    "transition SSID length recorded");
	expect_long("keep", scenario, fields_untouched(), 1,
		    "transition BSSID and SSID bytes left as they were");
	expect_behind_parsed("change", scenario);
}

static void nontx_ssid_len_0(const char *scenario)
{
	nontx_bad_ssid_len(scenario, OWE_SSID_LEN_0);
}

static void nontx_ssid_len_33(const char *scenario)
{
	nontx_bad_ssid_len(scenario, OWE_SSID_LEN_33);
}

/* An element too short for its fields, last in the profile or in the parent
 * beacon.
 */
static void nontx_too_short(const char *scenario, enum owe_kind in_profile,
			    enum owe_kind after_erp)
{
	t_u32 added = run_nontx(in_profile, after_erp, 0);

	expect_long("keep", scenario, desc_frees, 1,
		    "BSS descriptors the generator freed");
	expect_long("keep", scenario, added, 1, "scan table entries");
	expect_nothing_from_outside(scenario, "change");
}

static void nontx_short_profile_last(const char *scenario)
{
	nontx_too_short(scenario, OWE_SHORT, OWE_NONE);
}

static void nontx_short_parent_last(const char *scenario)
{
	nontx_too_short(scenario, OWE_NONE, OWE_SHORT);
}

static void nontx_no_ssid_len_profile_last(const char *scenario)
{
	nontx_too_short(scenario, OWE_NO_SSID_LEN, OWE_NONE);
}

static void nontx_one_short_profile_last(const char *scenario)
{
	nontx_too_short(scenario, OWE_ONE_SHORT, OWE_NONE);
}

static void nontx_truncated_profile_last(const char *scenario)
{
	nontx_too_short(scenario, OWE_TRUNCATED, OWE_NONE);
}

static const struct {
	const char *name;
	void (*run)(const char *scenario);
} scenarios[] = {
	{"main-well-formed", main_well_formed},
	{"main-ssid-len-32", main_ssid_len_32},
	{"main-capability-off", main_capability_off},
	{"main-ssid-len-0", main_ssid_len_0},
	{"main-ssid-len-33", main_ssid_len_33},
	{"main-ssid-element-33", main_ssid_element_33},
	{"nontx-well-formed", nontx_well_formed},
	{"nontx-well-formed-parent", nontx_well_formed_parent},
	{"nontx-ssid-len-32", nontx_ssid_len_32},
	{"nontx-ssid-len-0", nontx_ssid_len_0},
	{"nontx-ssid-len-33", nontx_ssid_len_33},
	{"main-short-middle", main_short_middle},
	{"main-short-last", main_short_last},
	{"main-no-ssid-len-last", main_no_ssid_len_last},
	{"main-one-short-last", main_one_short_last},
	{"main-truncated-last", main_truncated_last},
	{"nontx-short-profile-last", nontx_short_profile_last},
	{"nontx-short-parent-last", nontx_short_parent_last},
	{"nontx-no-ssid-len-profile-last", nontx_no_ssid_len_profile_last},
	{"nontx-one-short-profile-last", nontx_one_short_profile_last},
	{"nontx-truncated-profile-last", nontx_truncated_profile_last},
};

int main(int argc, char **argv)
{
	unsigned int i;
	int ran = 0;

	for (i = 0; i < sizeof(scenarios) / sizeof(scenarios[0]); i++) {
		if (argc > 1 && strcmp(argv[1], scenarios[i].name))
			continue;
		scenarios[i].run(scenarios[i].name);
		ran++;
	}
	reset_case(0);
	if (!ran) {
		printf("owe-len host test: no scenario named %s\n", argv[1]);
		return 2;
	}

	printf("owe-len host test (%s build): %d scenario(s), %d failure(s), %d harness error(s), %d change check(s), %d keep check(s)\n",
	       GUARD ? "guard" : "exact-size", ran, failures, harness_errors,
	       change_checks, keep_checks);
	return failures || harness_errors ? 1 : 0;
}
