/* Host test for issues #145 and #151.
 *
 * Both scan parsers of mlan/mlan_scan.c, wlan_interpret_bss_desc_with_ie()
 * and wlan_update_nonTx_bss_desc(), tell vendor elements apart by the four
 * bytes behind the element header, the OUI and the OUI type, and the first
 * one copies those four bytes into the entry's vendor OUI list when it does
 * not know them.  This test feeds them vendor elements that are shorter than
 * four bytes and checks that nothing from behind such an element decides how
 * it is recorded.  Both parsers ignore such an element and go on with the
 * next one.
 *
 * It also checks the SSID element of wlan_update_nonTx_bss_desc(): taking the
 * profile's SSID clears the entry's SSID field and nothing else, so the OWE
 * transition BSSID that lies behind that field keeps its value.
 *
 * For #151 it checks the pairwise cipher lookup that the compatibility check
 * makes on a recorded WPA or RSN element: is_wpa_oui_present(),
 * is_rsn_oui_present() and is_rsn_oui_present_in_wpa_ie().  An element that
 * does not hold its group cipher, its pairwise count and every pairwise suite
 * that count announces carries no suite for them.
 *
 * mlan/mlan_scan.c is included whole so that the test can call the static
 * parsers.  The first one is called directly with the bytes of one scan
 * response entry.  The second one is entered through
 * wlan_parse_multi_bssid_ie(), which builds its input from a parent beacon
 * and a non-transmitted BSSID profile.  Production functions the test does
 * not reach are dropped at link time.
 *
 * The runner builds the test twice.
 *  - guard build: every buffer whose elements a parser walks is followed by
 *    GUARD bytes, so a read that lands there does not harm the test process.
 *    A scenario sets them to the rest of the OUI and OUI type that its short
 *    element begins.  For the WPA OUI the parser then records a WPA element,
 *    which shows the read.
 *  - address sanitizer build (SCAN_TEST_NO_GUARD): the buffers have their
 *    exact size, so the sanitizer stops the test at the first read beyond
 *    one.
 *
 * [change] checks fail on the code before the fix they belong to (#145 or
 * #151).  [keep] checks hold on both.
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

#ifdef SCAN_TEST_NO_GUARD
#define GUARD 0
#else
#define GUARD 8
#endif

#define MAX_BLOCKS 16
/* the OUI and the OUI type: what the parsers read of a vendor element */
#define OUI_TYPE_LEN 4
#define PROFILE_SSID_LEN 8
#define OWE_SSID "owe-net"
#define OWE_SSID_LEN 7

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
		printf("PASS scan-elem [%s]: %s: %s = %ld\n", kind, scenario,
		       name, actual);
	} else {
		printf("FAIL scan-elem [%s]: %s: %s = %ld, expected %ld\n",
		       kind, scenario, name, actual, expected);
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

/* What the guard behind every buffer holds in the guard build. */
static t_u8 beyond[8];

/* The BSS descriptor of the non-transmitted profile, as it was when the
 * generator freed it.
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
	__builtin_memcpy(buf + size, beyond, GUARD);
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
static const t_u8 rate_values[] = {0x82, 0x84, 0x8b, 0x96};
static const t_u8 wpa_body[OUI_TYPE_LEN] = {0x00, 0x50, 0xf2, 0x01};
static const t_u8 wmm_info_body[] = {0x00, 0x50, 0xf2, 0x02, 0x00, 0x01, 0x00};
static const t_u8 osen_body[OUI_TYPE_LEN] = {0x50, 0x6f, 0x9a, 0x12};
/* an OUI and OUI type that neither parser knows */
static const t_u8 other_body[OUI_TYPE_LEN] = {0xaa, 0xbb, 0xcc, 0xdd};
static const t_u8 owe_body[] = {0x50, 0x6f, 0x9a, 0x1c, /* OUI, type */
				0x02, 0x50, 0x43, 0x20, 0x30, 0x11, /* BSSID */
				OWE_SSID_LEN, 'o', 'w', 'e', '-', 'n', 'e', 't'};

struct elems {
	t_u8 bytes[96];
	t_u32 len;
};

static void add_elem(struct elems *list, t_u8 id, const t_u8 *body, t_u8 len)
{
	if (list->len + sizeof(IEEEtypes_Header_t) + len > sizeof(list->bytes)) {
		harness_errors++;
		return;
	}
	list->bytes[list->len++] = id;
	list->bytes[list->len++] = len;
	if (len)
		__builtin_memcpy(list->bytes + list->len, body, len);
	list->len += len;
}

static t_u8 *put_list(t_u8 *pos, const struct elems *list)
{
	if (list && list->len)
		__builtin_memcpy(pos, list->bytes, list->len);
	return pos + (list ? list->len : 0);
}

static t_u8 *put_header(t_u8 *pos, t_u8 id, t_u8 len)
{
	*pos++ = id;
	*pos++ = len;
	return pos;
}

static t_u8 *put_ssid(t_u8 *pos, t_u8 len, char first)
{
	t_u8 i;

	pos = put_header(pos, SSID, len);
	for (i = 0; i < len; i++)
		*pos++ = (t_u8)(first + (i % 26));
	return pos;
}

static t_u8 *put_rates(t_u8 *pos)
{
	pos = put_header(pos, SUPPORTED_RATES, sizeof(rate_values));
	__builtin_memcpy(pos, rate_values, sizeof(rate_values));
	return pos + sizeof(rate_values);
}

/* The bytes behind a buffer that ends with the first n bytes of oui_type. */
static void complete_beyond(const t_u8 *oui_type, int n)
{
	__builtin_memset(beyond, 0, sizeof(beyond));
	__builtin_memcpy(beyond, oui_type + n, OUI_TYPE_LEN - n);
}

/* ---- what one parser run produced ---- */
static struct {
	mlan_status ret;
	BSSDescriptor_t desc;
	const t_u8 *ie; /* the elements as the parser read them */
	t_u32 ie_len;
} out;

static mlan_adapter adapter;
static mlan_private priv;
static BSSDescriptor_t scan_table[MRVDRV_MAX_BSSID_LIST];
static t_u8 scan_store[DEFAULT_SCAN_BEACON_BUFFER];

static void reset_case(void)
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
	/* with the capability the parsers also try the OWE transition OUI */
	adapter.fw_cap_info = FW_CAPINFO_EMBEDDED_OWE_SUPPORT;
	priv.adapter = &adapter;
}

/* The first vendor element with exactly this body among the elements the
 * parser read.
 */
static const t_u8 *find_vendor(const t_u8 *body, t_u8 len)
{
	t_u32 offset = 0, total;

	while (offset + sizeof(IEEEtypes_Header_t) <= out.ie_len) {
		total = sizeof(IEEEtypes_Header_t) + out.ie[offset + 1];
		if (offset + total > out.ie_len)
			break;
		if (out.ie[offset] == VENDOR_SPECIFIC_221 &&
		    out.ie[offset + 1] == len &&
		    !__builtin_memcmp(out.ie + offset +
					      sizeof(IEEEtypes_Header_t),
				      body, len))
			return out.ie + offset;
		offset += total;
	}
	return MNULL;
}

static long ends_buffer(const t_u8 *elem)
{
	return elem && elem + sizeof(IEEEtypes_Header_t) + elem[1] ==
			       out.ie + out.ie_len;
}

/* Offset of an element from the start of the beacon the parser read: the
 * fixed fields come first.  The descriptor records its elements that way, and
 * the offsets still hold after the scan table has moved its pointers.
 */
static long beacon_offset(const t_u8 *elem)
{
	return elem ? (long)(elem - (out.ie - BEACON_FIX_SIZE)) : -1;
}

static long followed_by(const t_u8 *elem, t_u8 id)
{
	const t_u8 *next;

	if (!elem)
		return 0;
	next = elem + sizeof(IEEEtypes_Header_t) + elem[1];
	return next < out.ie + out.ie_len && *next == id;
}

/* ---- wlan_interpret_bss_desc_with_ie(): one legacy scan response entry ----
 *
 * {beacon size}{BSSID}{RSSI}{timestamp, interval, capability}
 * [SSID]{mid}[Supported Rates][DS Parameter Set]{last}
 *
 * The entry ends where the buffer ends.
 */
static void run_main(const struct elems *mid, const struct elems *last)
{
	const t_u32 ie_offset = 2 + MLAN_MAC_ADDR_LENGTH + 1 + BEACON_FIX_SIZE;
	t_u8 ie[2 * sizeof(mid->bytes) + 64];
	t_u8 *pos = ie, *buf, *cursor;
	t_u32 ie_len, beacon_size, total, left;

	pos = put_ssid(pos, 6, 'a');
	pos = put_list(pos, mid);
	pos = put_rates(pos);
	pos = put_header(pos, DS_PARAM_SET, 1);
	*pos++ = 36;
	pos = put_list(pos, last);
	ie_len = (t_u32)(pos - ie);

	reset_case();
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
	out.ret = wlan_interpret_bss_desc_with_ie(&adapter, &out.desc, &cursor,
						  &left, MFALSE);
	out.ie = buf + ie_offset;
	out.ie_len = ie_len;
}

/* ---- wlan_update_nonTx_bss_desc(): through the Multiple BSSID element ----
 *
 * Parent beacon: fixed fields, {front}, SSID, {mid}, Supported Rates, DS
 * Parameter Set, one Multiple BSSID element, ERP, {parent_last}.  The
 * Multiple BSSID element has one non-transmitted BSSID profile of
 * {capability, SSID, Supported Rates, BSSID index 1, {profile_last}}.
 *
 * wlan_gen_new_ie() goes through the parent's elements in order.  Where the
 * profile has elements with the same ID it takes all of those instead, and at
 * the end it appends the profile's elements whose ID the parent does not
 * have.  The result is copied into a buffer of exactly its size, which is
 * what the parser reads.
 */
struct nontx_input {
	struct elems front;
	struct elems mid;
	struct elems parent_last;
	struct elems profile_last;
	/* the parent's descriptor has the OWE transition fields that the
	 * first parser takes from a parent beacon with OWE_SSID
	 */
	int parent_in_transition;
};

static t_u8 parent_beacon[512];
static BSSDescriptor_t parent;
static IEEEtypes_MultiBSSID_t *parent_mbssid;

static void build_parent(const struct nontx_input *in)
{
	t_u8 *pos = parent_beacon;
	t_u8 *mbssid_len, *profile_len, *profile, *parent_ssid;

	__builtin_memset(parent_beacon, 0, sizeof(parent_beacon));
	pos += BEACON_FIX_SIZE;
	pos = put_list(pos, &in->front);
	parent_ssid = pos + sizeof(IEEEtypes_Header_t);
	pos = put_ssid(pos, MRVDRV_MAX_SSID_LENGTH, 'A');
	pos = put_list(pos, &in->mid);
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
	pos = put_ssid(pos, PROFILE_SSID_LEN, 'a');
	pos = put_rates(pos);
	pos = put_header(pos, MBSSID_INDEX, 1);
	*pos++ = 1;
	pos = put_list(pos, &in->profile_last);
	*profile_len = (t_u8)(pos - profile);
	*mbssid_len = (t_u8)(1 + 2 + (pos - profile));

	pos = put_header(pos, ERP_INFO, 1);
	*pos++ = 0;
	pos = put_list(pos, &in->parent_last);

	/* the new entry starts as a copy of the parent's descriptor */
	__builtin_memset(&parent, 0, sizeof(parent));
	__builtin_memcpy(parent.mac_address, bssid, sizeof(bssid));
	parent.ssid.ssid_len = MRVDRV_MAX_SSID_LENGTH;
	__builtin_memcpy(parent.ssid.ssid, parent_ssid,
			 MRVDRV_MAX_SSID_LENGTH);
	parent.channel = 36;
	parent.multi_bssid_ap = MULTI_BSSID_AP;
	if (in->parent_in_transition) {
		parent.owe_transition_mode = OWE_TRANS_MODE_OPEN;
		__builtin_memcpy(parent.trans_mac_address, trans_bssid,
				 sizeof(trans_bssid));
		parent.trans_ssid.ssid_len = OWE_SSID_LEN;
		__builtin_memcpy(parent.trans_ssid.ssid, OWE_SSID,
				 OWE_SSID_LEN);
	}
	parent.pbeacon_buf = parent_beacon;
	parent.beacon_buf_size = (t_u32)(pos - parent_beacon);
}

/* Returns the number of entries added to the scan table. */
static t_u32 run_nontx(const struct nontx_input *in)
{
	const struct block *beacon;
	t_u32 added = 0;

	build_parent(in);
	reset_case();
	wlan_parse_multi_bssid_ie(&priv, &parent, parent_mbssid, &added);

	if (desc_frees != 1 || !block_count) {
		harness_errors++;
		return added;
	}
	__builtin_memcpy(&out.desc, &freed_desc, sizeof(out.desc));
	/* The last allocation is the buffer wlan_update_nonTx_bss_desc() made
	 * for the new entry: the fixed fields, then the elements it parses.
	 */
	beacon = &blocks[block_count - 1];
	if (beacon->size <= BEACON_FIX_SIZE ||
	    out.desc.beacon_buf_size != beacon->size) {
		harness_errors++;
		return added;
	}
	out.ie = beacon->ptr + BEACON_FIX_SIZE;
	out.ie_len = beacon->size - BEACON_FIX_SIZE;
	return added;
}

/* ---- scenarios ---- */

/* A vendor element with the first n bytes of an OUI and OUI type, last in
 * the entry.  In the guard build the bytes behind the buffer complete them.
 */
static void main_short_last(const char *scenario, int n, const t_u8 *oui_type)
{
	struct elems last = {0};

	add_elem(&last, VENDOR_SPECIFIC_221, oui_type, (t_u8)n);
	complete_beyond(oui_type, n);
	run_main(MNULL, &last);
	expect_long("keep", scenario, ends_buffer(find_vendor(oui_type, n)), 1,
		    "the short vendor element ends the buffer the parser read");
	expect_long("keep", scenario, out.ret == MLAN_STATUS_SUCCESS, 1,
		    "parser reports success");
	expect_long("keep", scenario, out.desc.channel, 36,
		    "channel from the DS element");
}

static void main_short_wpa_last(const char *scenario, int n)
{
	main_short_last(scenario, n, wpa_body);
	expect_long("change", scenario, out.desc.pwpa_ie != MNULL, 0,
		    "WPA element recorded");
}

static void main_short_other_last(const char *scenario, int n)
{
	main_short_last(scenario, n, other_body);
	expect_long("change", scenario, out.desc.vendor_oui_count, 0,
		    "entries in the vendor OUI list");
}

/* A vendor element of an OUI without an OUI type, with the Supported Rates
 * element behind it.  The ID of that element, 1, is the OUI type of WPA.  The
 * parser's reads stay inside the buffer, so only the values show them.
 */
static void main_oui_only(const char *scenario, const t_u8 *oui)
{
	struct elems mid = {0};

	add_elem(&mid, VENDOR_SPECIFIC_221, oui, OUI_TYPE_LEN - 1);
	complete_beyond(oui, OUI_TYPE_LEN);
	run_main(&mid, MNULL);
	expect_long("keep", scenario,
		    followed_by(find_vendor(oui, OUI_TYPE_LEN - 1),
				SUPPORTED_RATES),
		    1, "the Supported Rates element follows the vendor element");
	expect_long("keep", scenario, out.ret == MLAN_STATUS_SUCCESS, 1,
		    "parser reports success");
	expect_long("keep", scenario, out.desc.supported_rates[0],
		    rate_values[0],
		    "first rate from the Supported Rates element behind");
	expect_long("keep", scenario, out.desc.channel, 36,
		    "channel from the DS element");
}

static void main_oui_only_wpa(const char *scenario, int unused)
{
	main_oui_only(scenario, wpa_body);
	expect_long("change", scenario, out.desc.pwpa_ie != MNULL, 0,
		    "WPA element recorded");
}

static void main_oui_only_other(const char *scenario, int unused)
{
	main_oui_only(scenario, other_body);
	expect_long("change", scenario, out.desc.vendor_oui_count, 0,
		    "entries in the vendor OUI list");
}

/* Elements that hold an OUI and OUI type are recorded as before.  The last
 * one has nothing but those four bytes and ends the buffer.
 */
static void main_well_formed(const char *scenario, int unused)
{
	struct elems last = {0};

	add_elem(&last, VENDOR_SPECIFIC_221, wpa_body, sizeof(wpa_body));
	add_elem(&last, VENDOR_SPECIFIC_221, wmm_info_body,
		 sizeof(wmm_info_body));
	add_elem(&last, VENDOR_SPECIFIC_221, osen_body, sizeof(osen_body));
	add_elem(&last, VENDOR_SPECIFIC_221, other_body, sizeof(other_body));
	complete_beyond(other_body, OUI_TYPE_LEN);
	run_main(MNULL, &last);
	expect_long("keep", scenario,
		    ends_buffer(find_vendor(other_body, sizeof(other_body))), 1,
		    "the four-byte vendor element ends the buffer the parser read");
	expect_long("keep", scenario, out.ret == MLAN_STATUS_SUCCESS, 1,
		    "parser reports success");
	expect_long("keep", scenario, out.desc.pwpa_ie != MNULL, 1,
		    "WPA element recorded");
	expect_long("keep", scenario, out.desc.wpa_offset,
		    beacon_offset(find_vendor(wpa_body, sizeof(wpa_body))),
		    "offset recorded for the WPA element");
	expect_long("keep", scenario,
		    out.desc.wmm_ie.vend_hdr.element_id == VENDOR_SPECIFIC_221 &&
			    out.desc.wmm_ie.vend_hdr.len ==
				    sizeof(wmm_info_body),
		    1, "WMM element copied");
	expect_long("keep", scenario, out.desc.posen_ie != MNULL, 1,
		    "OSEN element recorded");
	expect_long("keep", scenario, out.desc.osen_offset,
		    beacon_offset(find_vendor(osen_body, sizeof(osen_body))),
		    "offset recorded for the OSEN element");
	expect_long("keep", scenario, out.desc.vendor_oui_count, 1,
		    "entries in the vendor OUI list");
	expect_long("keep", scenario,
		    !__builtin_memcmp(out.desc.vendor_oui, other_body,
				      sizeof(other_body)),
		    1, "the listed OUI and OUI type are the element's");
}

/* A vendor element with the first n bytes of the WPA OUI and OUI type, last
 * in the profile.  The parent has no vendor element, so it also comes last in
 * the buffer the parser reads.
 */
static void nontx_short_wpa_last(const char *scenario, int n)
{
	struct nontx_input in = {0};
	t_u32 added;

	add_elem(&in.profile_last, VENDOR_SPECIFIC_221, wpa_body, (t_u8)n);
	complete_beyond(wpa_body, n);
	added = run_nontx(&in);
	expect_long("keep", scenario, ends_buffer(find_vendor(wpa_body, n)), 1,
		    "the short vendor element ends the buffer the parser read");
	expect_long("keep", scenario, added, 1, "scan table entries");
	expect_long("change", scenario, out.desc.pwpa_ie != MNULL, 0,
		    "WPA element recorded");
}

/* Same as main_oui_only_wpa(): the element comes from the parent beacon and
 * the profile's Supported Rates element follows it.
 */
static void nontx_oui_only_wpa(const char *scenario, int unused)
{
	struct nontx_input in = {0};
	t_u32 added;

	add_elem(&in.mid, VENDOR_SPECIFIC_221, wpa_body, OUI_TYPE_LEN - 1);
	complete_beyond(wpa_body, OUI_TYPE_LEN);
	added = run_nontx(&in);
	expect_long("keep", scenario,
		    followed_by(find_vendor(wpa_body, OUI_TYPE_LEN - 1),
				SUPPORTED_RATES),
		    1, "the Supported Rates element follows the vendor element");
	expect_long("keep", scenario, added, 1, "scan table entries");
	expect_long("keep", scenario, out.desc.supported_rates[0],
		    rate_values[0],
		    "first rate from the Supported Rates element behind");
	expect_long("change", scenario, out.desc.pwpa_ie != MNULL, 0,
		    "WPA element recorded");
}

static void nontx_well_formed(const char *scenario, int unused)
{
	struct nontx_input in = {0};
	t_u32 added;

	add_elem(&in.profile_last, VENDOR_SPECIFIC_221, wpa_body,
		 sizeof(wpa_body));
	add_elem(&in.profile_last, VENDOR_SPECIFIC_221, wmm_info_body,
		 sizeof(wmm_info_body));
	add_elem(&in.profile_last, VENDOR_SPECIFIC_221, osen_body,
		 sizeof(osen_body));
	complete_beyond(osen_body, OUI_TYPE_LEN);
	added = run_nontx(&in);
	expect_long("keep", scenario,
		    ends_buffer(find_vendor(osen_body, sizeof(osen_body))), 1,
		    "the four-byte vendor element ends the buffer the parser read");
	expect_long("keep", scenario, added, 1, "scan table entries");
	expect_long("keep", scenario, out.desc.pwpa_ie != MNULL, 1,
		    "WPA element recorded");
	expect_long("keep", scenario, out.desc.wpa_offset,
		    beacon_offset(find_vendor(wpa_body, sizeof(wpa_body))),
		    "offset recorded for the WPA element");
	expect_long("keep", scenario,
		    out.desc.wmm_ie.vend_hdr.element_id == VENDOR_SPECIFIC_221 &&
			    out.desc.wmm_ie.vend_hdr.len ==
				    sizeof(wmm_info_body),
		    1, "WMM element copied");
	expect_long("keep", scenario, out.desc.posen_ie != MNULL, 1,
		    "OSEN element recorded");
	expect_long("keep", scenario, out.desc.osen_offset,
		    beacon_offset(find_vendor(osen_body, sizeof(osen_body))),
		    "offset recorded for the OSEN element");
}

/* What the entry's SSID field has to hold after the profile's SSID element. */
static void expect_profile_ssid(const char *scenario)
{
	t_u8 expected[MRVDRV_MAX_SSID_LENGTH] = {0};
	t_u8 ssid_elem[sizeof(IEEEtypes_Header_t) + PROFILE_SSID_LEN];

	put_ssid(ssid_elem, PROFILE_SSID_LEN, 'a');
	__builtin_memcpy(expected, ssid_elem + sizeof(IEEEtypes_Header_t),
			 PROFILE_SSID_LEN);
	expect_long("keep", scenario, out.desc.ssid.ssid_len, PROFILE_SSID_LEN,
		    "SSID length recorded");
	expect_long("keep", scenario,
		    !__builtin_memcmp(out.desc.ssid.ssid, expected,
				      sizeof(expected)),
		    1,
		    "SSID field is the profile's SSID with zeros behind it");
}

/* The parent is in OWE transition mode and the profile has a vendor element
 * of its own, so wlan_gen_new_ie() leaves the parent's vendor elements out and
 * the parser gets no OWE transition element.  The new entry keeps the
 * transition fields it copied from the parent's descriptor.
 */
static void nontx_ssid_inherited_transition(const char *scenario, int unused)
{
	struct nontx_input in = {0};
	t_u32 added;

	in.parent_in_transition = 1;
	add_elem(&in.parent_last, VENDOR_SPECIFIC_221, owe_body,
		 sizeof(owe_body));
	add_elem(&in.profile_last, VENDOR_SPECIFIC_221, wmm_info_body,
		 sizeof(wmm_info_body));
	__builtin_memset(beyond, 0, sizeof(beyond));
	added = run_nontx(&in);
	expect_long("keep", scenario, added, 1, "scan table entries");
	expect_long("keep", scenario,
		    find_vendor(owe_body, sizeof(owe_body)) == MNULL, 1,
		    "no OWE transition element among the elements the parser read");
	expect_profile_ssid(scenario);
	expect_long("keep", scenario, out.desc.owe_transition_mode,
		    OWE_TRANS_MODE_OPEN, "OWE transition mode kept");
	expect_long("keep", scenario, out.desc.trans_ssid.ssid_len,
		    OWE_SSID_LEN, "transition SSID length kept");
	expect_long("change", scenario,
		    !__builtin_memcmp(out.desc.trans_mac_address, trans_bssid,
				      sizeof(trans_bssid)),
		    1, "transition BSSID is the parent's");
}

/* The parent beacon has its OWE transition element in front of the SSID
 * element, so the parser takes the transition BSSID before the SSID.
 */
static void nontx_ssid_behind_owe(const char *scenario, int unused)
{
	struct nontx_input in = {0};
	t_u32 added;

	add_elem(&in.front, VENDOR_SPECIFIC_221, owe_body, sizeof(owe_body));
	__builtin_memset(beyond, 0, sizeof(beyond));
	added = run_nontx(&in);
	expect_long("keep", scenario, added, 1, "scan table entries");
	expect_long("keep", scenario,
		    followed_by(find_vendor(owe_body, sizeof(owe_body)), SSID),
		    1, "the SSID element follows the OWE transition element");
	expect_profile_ssid(scenario);
	expect_long("keep", scenario, out.desc.owe_transition_mode,
		    OWE_TRANS_MODE_OPEN, "OWE transition mode recorded");
	expect_long("keep", scenario,
		    out.desc.trans_ssid.ssid_len == OWE_SSID_LEN &&
			    !__builtin_memcmp(out.desc.trans_ssid.ssid,
					      OWE_SSID, OWE_SSID_LEN),
		    1, "transition SSID is the element's");
	expect_long("change", scenario,
		    !__builtin_memcmp(out.desc.trans_mac_address, trans_bssid,
				      sizeof(trans_bssid)),
		    1, "transition BSSID is the element's");
}

/* ---- #151: the pairwise cipher lookup on a recorded element ----
 *
 * Each case starts from a complete element and declares a body length that
 * may be shorter.  In the guard build the rest of the complete element stays
 * behind the declared one, so a lookup that reads past the declared length
 * finds the suite it looks for there.  The address sanitizer build allocates
 * the declared element alone.  The configured element lives in the 256-byte
 * array mlan_private.wpa_ie, so there the rest stays behind it in both builds.
 */
#ifdef SCAN_TEST_NO_GUARD
#define KEEP_REST 0
#else
#define KEEP_REST 1
#endif

enum cipher_owner { OWNER_WPA, OWNER_RSN, OWNER_CONFIGURED };

static const char *const suite_names[] = {"WEP40", "TKIP",     "CCMP",
					  "WEP104", "GCMP",   "GCMP-256",
					  "CCMP-256"};

/* body: OUI and OUI type, version, group cipher, pairwise count, CCMP */
static const t_u8 wpa_ccmp[] = {WPA_IE, 16,   0x00, 0x50, 0xf2, 0x01,
				0x01,   0x00, 0x00, 0x50, 0xf2, 0x02,
				0x01,   0x00, 0x00, 0x50, 0xf2, 0x04};
/* the same with two pairwise suites, TKIP and CCMP */
static const t_u8 wpa_tkip_ccmp[] = {
	WPA_IE, 20,   0x00, 0x50, 0xf2, 0x01, 0x01, 0x00, 0x00, 0x50, 0xf2,
	0x02,   0x02, 0x00, 0x00, 0x50, 0xf2, 0x02, 0x00, 0x50, 0xf2, 0x04};
/* body: version, group cipher, pairwise count, CCMP */
static const t_u8 rsn_ccmp[] = {RSN_IE, 12,   0x01, 0x00, 0x00, 0x0f, 0xac,
				0x02,   0x01, 0x00, 0x00, 0x0f, 0xac, 0x04};
static const t_u8 rsn_tkip_ccmp[] = {RSN_IE, 16,   0x01, 0x00, 0x00, 0x0f,
				     0xac,   0x02, 0x02, 0x00, 0x00, 0x0f,
				     0xac,   0x02, 0x00, 0x0f, 0xac, 0x04};

static void check_lookup(const char *scenario, const char *kind, int owner,
			 const t_u8 *full, t_u32 full_len, t_u32 declared_len,
			 t_u32 suite, long expected)
{
	const t_u32 size = sizeof(IEEEtypes_Header_t) + declared_len;
	const t_u32 copy = KEEP_REST ? full_len : size;
	char name[64];
	t_u8 *elem;
	long found;

	reset_case();
	if (size > full_len || full_len > sizeof(priv.wpa_ie)) {
		harness_errors++;
		return;
	}
	if (owner == OWNER_CONFIGURED) {
		__builtin_memcpy(priv.wpa_ie, full, full_len);
		priv.wpa_ie[1] = (t_u8)declared_len;
		/* as wlan_set_wpa_ie_helper() stores it */
		priv.wpa_ie_len = (t_u8)size;
		found = is_rsn_oui_present_in_wpa_ie(&priv, suite);
		snprintf(name, sizeof(name), "is_rsn_oui_present_in_wpa_ie(%s)",
			 suite_names[suite]);
		expect_long(kind, scenario, found, expected, name);
		return;
	}
	__builtin_memset(beyond, 0, sizeof(beyond));
	elem = guarded_alloc(copy, 0);
	if (!elem)
		return;
	__builtin_memcpy(elem, full, copy);
	elem[1] = (t_u8)declared_len;
	if (owner == OWNER_WPA) {
		out.desc.pwpa_ie = (IEEEtypes_VendorSpecific_t *)elem;
		found = is_wpa_oui_present(&adapter, &out.desc, suite);
		snprintf(name, sizeof(name), "is_wpa_oui_present(%s)",
			 suite_names[suite]);
	} else {
		out.desc.prsn_ie = (IEEEtypes_Generic_t *)elem;
		found = is_rsn_oui_present(&adapter, &out.desc, suite);
		snprintf(name, sizeof(name), "is_rsn_oui_present(%s)",
			 suite_names[suite]);
	}
	expect_long(kind, scenario, found, expected, name);
}

/* The body ends before the end of the pairwise count: no suite. */
static void cipher_wpa_short(const char *scenario, int declared_len)
{
	check_lookup(scenario, "change", OWNER_WPA, wpa_ccmp, sizeof(wpa_ccmp),
		     declared_len, CIPHER_SUITE_CCMP, MLAN_OUI_NOT_PRESENT);
}

static void cipher_rsn_short(const char *scenario, int declared_len)
{
	check_lookup(scenario, "change", OWNER_RSN, rsn_ccmp, sizeof(rsn_ccmp),
		     declared_len, CIPHER_SUITE_CCMP, MLAN_OUI_NOT_PRESENT);
}

static void cipher_configured_short(const char *scenario, int declared_len)
{
	check_lookup(scenario, "change", OWNER_CONFIGURED, rsn_ccmp,
		     sizeof(rsn_ccmp), declared_len, CIPHER_SUITE_CCMP,
		     MLAN_OUI_NOT_PRESENT);
}

/* The count announces two suites and the body holds the first one, TKIP.
 * The element is ignored, so not even TKIP is found.
 */
static void cipher_wpa_count_over(const char *scenario, int suite)
{
	check_lookup(scenario, "change", OWNER_WPA, wpa_tkip_ccmp,
		     sizeof(wpa_tkip_ccmp), sizeof(wpa_tkip_ccmp) - 6, suite,
		     MLAN_OUI_NOT_PRESENT);
}

static void cipher_rsn_count_over(const char *scenario, int suite)
{
	check_lookup(scenario, "change", OWNER_RSN, rsn_tkip_ccmp,
		     sizeof(rsn_tkip_ccmp), sizeof(rsn_tkip_ccmp) - 6, suite,
		     MLAN_OUI_NOT_PRESENT);
}

static void cipher_configured_count_over(const char *scenario, int suite)
{
	check_lookup(scenario, "change", OWNER_CONFIGURED, rsn_tkip_ccmp,
		     sizeof(rsn_tkip_ccmp), sizeof(rsn_tkip_ccmp) - 6, suite,
		     MLAN_OUI_NOT_PRESENT);
}

/* The body ends two bytes into the last of the two suites the count
 * announces, CCMP.
 */
static void cipher_partial_suite(const char *scenario, int owner)
{
	const t_u8 *full = owner == OWNER_WPA ? wpa_tkip_ccmp : rsn_tkip_ccmp;
	const t_u32 len = owner == OWNER_WPA ? sizeof(wpa_tkip_ccmp) :
					       sizeof(rsn_tkip_ccmp);

	check_lookup(scenario, "change", owner, full, len, len - 2 - 2,
		     CIPHER_SUITE_CCMP, MLAN_OUI_NOT_PRESENT);
}

/* The list ends exactly where the body ends. */
static void cipher_exact_fit(const char *scenario, int owner)
{
	const t_u8 *full = owner == OWNER_WPA ? wpa_tkip_ccmp : rsn_tkip_ccmp;
	const t_u32 len = owner == OWNER_WPA ? sizeof(wpa_tkip_ccmp) :
					       sizeof(rsn_tkip_ccmp);

	check_lookup(scenario, "keep", owner, full, len, len - 2,
		     CIPHER_SUITE_TKIP, MLAN_OUI_PRESENT);
	check_lookup(scenario, "keep", owner, full, len, len - 2,
		     CIPHER_SUITE_CCMP, MLAN_OUI_PRESENT);
	check_lookup(scenario, "keep", owner, full, len, len - 2,
		     CIPHER_SUITE_WEP40, MLAN_OUI_NOT_PRESENT);
}

/* A configured element of 256 bytes, the most the driver accepts.  Its
 * length does not fit wpa_ie_len, which then reads 0; the element still
 * holds 61 suites, the last of them CCMP.
 */
static void cipher_configured_full_array(const char *scenario, int unused)
{
	t_u8 full[256];
	t_u32 pos = 0, i;

	full[pos++] = RSN_IE;
	full[pos++] = sizeof(full) - sizeof(IEEEtypes_Header_t);
	full[pos++] = 0x01; /* version */
	full[pos++] = 0x00;
	__builtin_memcpy(full + pos, rsn_oui[CIPHER_SUITE_TKIP], 4);
	pos += 4;
	full[pos++] = 61; /* pairwise count */
	full[pos++] = 0x00;
	for (i = 0; i < 60; i++, pos += 4)
		__builtin_memcpy(full + pos, rsn_oui[CIPHER_SUITE_TKIP], 4);
	__builtin_memcpy(full + pos, rsn_oui[CIPHER_SUITE_CCMP], 4);
	pos += 4;
	full[pos++] = 0x00; /* AKM count */
	full[pos++] = 0x00;
	if (pos != sizeof(full)) {
		harness_errors++;
		return;
	}
	check_lookup(scenario, "keep", OWNER_CONFIGURED, full, sizeof(full),
		     sizeof(full) - sizeof(IEEEtypes_Header_t),
		     CIPHER_SUITE_CCMP, MLAN_OUI_PRESENT);
}

static const struct {
	const char *name;
	void (*run)(const char *scenario, int arg);
	int arg;
} scenarios[] = {
	{"main-well-formed", main_well_formed, 0},
	{"nontx-well-formed", nontx_well_formed, 0},
	{"main-oui-only-wpa", main_oui_only_wpa, 0},
	{"main-oui-only-other", main_oui_only_other, 0},
	{"nontx-oui-only-wpa", nontx_oui_only_wpa, 0},
	{"nontx-ssid-inherited-transition", nontx_ssid_inherited_transition, 0},
	{"nontx-ssid-behind-owe", nontx_ssid_behind_owe, 0},
	{"main-short-wpa-last-0", main_short_wpa_last, 0},
	{"main-short-wpa-last-1", main_short_wpa_last, 1},
	{"main-short-wpa-last-2", main_short_wpa_last, 2},
	{"main-short-wpa-last-3", main_short_wpa_last, 3},
	{"main-short-other-last-0", main_short_other_last, 0},
	{"main-short-other-last-1", main_short_other_last, 1},
	{"main-short-other-last-2", main_short_other_last, 2},
	{"main-short-other-last-3", main_short_other_last, 3},
	{"nontx-short-wpa-last-0", nontx_short_wpa_last, 0},
	{"nontx-short-wpa-last-1", nontx_short_wpa_last, 1},
	{"nontx-short-wpa-last-2", nontx_short_wpa_last, 2},
	{"nontx-short-wpa-last-3", nontx_short_wpa_last, 3},
	{"cipher-wpa-exact-fit", cipher_exact_fit, OWNER_WPA},
	{"cipher-rsn-exact-fit", cipher_exact_fit, OWNER_RSN},
	{"cipher-configured-exact-fit", cipher_exact_fit, OWNER_CONFIGURED},
	{"cipher-configured-full-array", cipher_configured_full_array, 0},
	{"cipher-wpa-short-4", cipher_wpa_short, 4},
	{"cipher-wpa-short-5", cipher_wpa_short, 5},
	{"cipher-wpa-short-10", cipher_wpa_short, 10},
	{"cipher-wpa-short-11", cipher_wpa_short, 11},
	{"cipher-rsn-short-3", cipher_rsn_short, 3},
	{"cipher-rsn-short-6", cipher_rsn_short, 6},
	{"cipher-rsn-short-7", cipher_rsn_short, 7},
	{"cipher-configured-short-3", cipher_configured_short, 3},
	{"cipher-configured-short-7", cipher_configured_short, 7},
	{"cipher-wpa-count-over-ccmp", cipher_wpa_count_over, CIPHER_SUITE_CCMP},
	{"cipher-wpa-count-over-tkip", cipher_wpa_count_over, CIPHER_SUITE_TKIP},
	{"cipher-rsn-count-over-ccmp", cipher_rsn_count_over, CIPHER_SUITE_CCMP},
	{"cipher-rsn-count-over-tkip", cipher_rsn_count_over, CIPHER_SUITE_TKIP},
	{"cipher-configured-count-over-ccmp", cipher_configured_count_over,
	 CIPHER_SUITE_CCMP},
	{"cipher-configured-count-over-tkip", cipher_configured_count_over,
	 CIPHER_SUITE_TKIP},
	{"cipher-wpa-partial-suite", cipher_partial_suite, OWNER_WPA},
	{"cipher-rsn-partial-suite", cipher_partial_suite, OWNER_RSN},
	{"cipher-configured-partial-suite", cipher_partial_suite,
	 OWNER_CONFIGURED},
};

int main(int argc, char **argv)
{
	unsigned int i;
	int ran = 0;

	for (i = 0; i < sizeof(scenarios) / sizeof(scenarios[0]); i++) {
		if (argc > 1 && strcmp(argv[1], scenarios[i].name))
			continue;
		scenarios[i].run(scenarios[i].name, scenarios[i].arg);
		ran++;
	}
	reset_case();
	if (!ran) {
		printf("scan-elem host test: no scenario named %s\n", argv[1]);
		return 2;
	}

	printf("scan-elem host test (%s build): %d scenario(s), %d failure(s), %d harness error(s), %d change check(s), %d keep check(s)\n",
	       GUARD ? "guard" : "exact-size", ran, failures, harness_errors,
	       change_checks, keep_checks);
	return failures || harness_errors ? 1 : 0;
}
