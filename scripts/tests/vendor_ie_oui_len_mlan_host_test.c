/* Host test for issue #147, mlan layer.
 *
 * wlan_check_sta_vendor_ies(), wlan_is_wmm_ie_present() and
 * wlan_get_multi_ap_ie() of mlan/mlan_misc.c read the elements of an
 * association request that the micro AP received.
 * wlan_process_tdls_action_frame() of mlan/mlan_sta_rx.c reads the elements of
 * a TDLS setup frame that the station received.  The runner copies the four
 * verbatim out of the source files.  vendor_ie_oui_len_host_test.h describes
 * the scenarios and the two builds.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mlan.h"
#include "mlan_util.h"
#include "mlan_join.h"
#include "mlan_fw.h"
#include "mlan_main.h"

#include "vendor_ie_oui_len_host_test.h"

#include "wlan_check_sta_vendor_ies.inc"
#include "wlan_is_wmm_ie_present.inc"
#include "wlan_get_multi_ap_ie.inc"
#include "wlan_process_tdls_action_frame.inc"

#define APPLE_OUI_TYPE {0x00, 0x17, 0xf2, 0x0a}
#define WMM_OUI_TYPE {0x00, 0x50, 0xf2, 0x02}
#define MULTI_AP_OUI_TYPE {0x50, 0x6f, 0x9a, 0x1b}

/* wlan_get_multi_ap_ie() compares the OUI alone, so the shortest element that
 * it takes holds no more than the OUI
 */
#define OUI_LEN 3
/* body of the shortest WMM element: OUI, OUI type, subtype, version and the
 * QoS info that wlan_process_tdls_action_frame() reads behind the vendor header
 */
#define WMM_INFO_BODY_LEN 7
/* A TDLS setup confirm up to its elements: the Ethernet header, payload type,
 * category, action, status code and dialog token.
 */
#define TDLS_CONFIRM_HDR_LEN (sizeof(EthII_Hdr_t) + 6)

static mlan_adapter adapter;
static mlan_private priv;
/* the station entry of the peer that sent the TDLS frame */
static sta_node tdls_peer;

sta_node *wlan_add_station_entry(mlan_private *pmpriv, t_u8 *mac)
{
	return &tdls_peer;
}

/* Called for a setup request only.  The test sends a setup confirm. */
t_void wlan_hold_tdls_packets(pmlan_private pmpriv, t_u8 *mac)
{
}

/* Same contract as moal_memcpy_ext(): never copy more than dest_size. */
static t_void *t_memcpy_ext(t_void *pmoal, t_void *pdest, const t_void *psrc,
			    t_u32 num, t_u32 dest_size)
{
	if (num > dest_size)
		num = dest_size;
	if (pdest && psrc && num)
		__builtin_memcpy(pdest, psrc, num);
	return pdest;
}

static t_s32 t_memcmp(t_void *pmoal, const t_void *pmem1, const t_void *pmem2,
		      t_u32 num)
{
	return __builtin_memcmp(pmem1, pmem2, num);
}

/* The function marks an Apple station and collects the OUI and OUI type of
 * every vendor element in the station's list.  A short element has neither.
 */
static void check_sta_vendor_ies(const char *scenario, enum shape shape,
				 t_u8 body_len, t_u8 *ie, t_u32 len)
{
	static const t_u8 apple[] = APPLE_OUI_TYPE;
	static sta_node sta;

	__builtin_memset(&sta, 0, sizeof(sta));
	wlan_check_sta_vendor_ies(&adapter, &sta, ie, (t_u16)len);
	if (shape == SHAPE_SHORT) {
		expect_long("change", scenario, sta.is_apple_sta, MFALSE,
			    "is_apple_sta");
		expect_long("change", scenario, sta.vendor_oui_count, 0,
			    "vendor_oui_count");
		return;
	}
	expect_long("keep", scenario, sta.is_apple_sta, MTRUE, "is_apple_sta");
	/* Before #147 the empty element in front put the first four bytes of
	 * the next element into the list.
	 */
	expect_long(shape == SHAPE_FULL ? "keep" : "change", scenario,
		    sta.vendor_oui_count, 1, "vendor_oui_count");
	expect_long(shape == SHAPE_FULL ? "keep" : "change", scenario,
		    !__builtin_memcmp(sta.vendor_oui, apple, sizeof(apple)), 1,
		    "first listed OUI and type are the element's");
}

static void check_wmm_ie_present(const char *scenario, enum shape shape,
				 t_u8 body_len, t_u8 *ie, t_u32 len)
{
	t_u8 found = wlan_is_wmm_ie_present(&adapter, ie, (t_u16)len);

	if (shape == SHAPE_SHORT)
		expect_long("change", scenario, found, MFALSE,
			    "wlan_is_wmm_ie_present()");
	else
		expect_long("keep", scenario, found, MTRUE,
			    "wlan_is_wmm_ie_present()");
}

/* The function copies the first vendor element of the Wi-Fi Alliance OUI and
 * reports that it found one.  An element shorter than the OUI has none.
 */
static void check_get_multi_ap_ie(const char *scenario, enum shape shape,
				  t_u8 body_len, t_u8 *ie, t_u32 len)
{
	static IEEEtypes_Generic_t copy;
	const t_u32 full = ELEMENT_HDR_LEN + OUI_LEN;
	t_u8 found;

	__builtin_memset(&copy, 0, sizeof(copy));
	found = wlan_get_multi_ap_ie(&adapter, ie, (t_u16)len, &copy);
	if (shape == SHAPE_SHORT) {
		expect_long("change", scenario, found, MFALSE,
			    "wlan_get_multi_ap_ie()");
		expect_long("change", scenario, copy.ieee_hdr.element_id, 0,
			    "element id of the copy");
		return;
	}
	expect_long("keep", scenario, found, MTRUE, "wlan_get_multi_ap_ie()");
	expect_long("keep", scenario,
		    !__builtin_memcmp(&copy, ie + len - full, full), 1,
		    "the copy is the full element");
}

/* The function marks the peer as a WMM station and takes its QoS info from
 * the byte behind the vendor header of a WMM element.  A vendor element that
 * ends before that byte has no QoS info, and one shorter than the OUI and OUI
 * type is no WMM element.
 */
static void check_tdls_action_frame(const char *scenario, enum shape shape,
				    t_u8 body_len, t_u8 *ie, t_u32 len)
{
	const t_u8 qos_info = 0x0f;
	const t_u32 frame_len = TDLS_CONFIRM_HDR_LEN + len;
	t_u8 *frame = malloc(frame_len + GUARD);
	t_u8 *list;

	if (!frame) {
		harness_errors++;
		return;
	}
	__builtin_memset(frame, 0, TDLS_CONFIRM_HDR_LEN);
	frame[sizeof(EthII_Hdr_t)] = 2; /* payload type: TDLS */
	frame[sizeof(EthII_Hdr_t) + 1] = 0x0c; /* category: TDLS */
	frame[sizeof(EthII_Hdr_t) + 2] = TDLS_SETUP_CONFIRM;
	list = frame + TDLS_CONFIRM_HDR_LEN;
	__builtin_memcpy(list, ie, len + GUARD);
	if (shape != SHAPE_SHORT) {
		/* the last byte of the full element is its QoS info */
		list[len - 1] = qos_info;
	}
#if GUARD
	else {
		/* what a read of the QoS info finds behind the short element */
		list[sizeof(IEEEtypes_VendorHeader_t)] = qos_info;
	}
#endif

	__builtin_memset(&tdls_peer, 0, sizeof(tdls_peer));
	wlan_process_tdls_action_frame(&priv, frame, frame_len);
	if (shape == SHAPE_SHORT) {
		expect_long("change", scenario, tdls_peer.is_wmm_enabled,
			    MFALSE, "is_wmm_enabled");
		expect_long("change", scenario, tdls_peer.qos_info, 0,
			    "qos_info");
	} else {
		expect_long("keep", scenario, tdls_peer.is_wmm_enabled, MTRUE,
			    "is_wmm_enabled");
		expect_long("keep", scenario, tdls_peer.qos_info, qos_info,
			    "qos_info");
	}
	free(frame);
}

static const struct subject subjects[] = {
	{"wlan_check_sta_vendor_ies", APPLE_OUI_TYPE, OUI_TYPE_LEN,
	 check_sta_vendor_ies, OUI_TYPE_LEN},
	{"wlan_is_wmm_ie_present", WMM_OUI_TYPE, OUI_TYPE_LEN,
	 check_wmm_ie_present, OUI_TYPE_LEN},
	{"wlan_get_multi_ap_ie", MULTI_AP_OUI_TYPE, OUI_LEN, check_get_multi_ap_ie,
	 OUI_LEN},
	{"wlan_process_tdls_action_frame", WMM_OUI_TYPE, WMM_INFO_BODY_LEN,
	 check_tdls_action_frame, WMM_INFO_BODY_LEN},
};

int main(int argc, char **argv)
{
	adapter.callbacks.moal_memcpy_ext = t_memcpy_ext;
	adapter.callbacks.moal_memcmp = t_memcmp;
	priv.adapter = &adapter;
	return run_subjects("mlan", subjects,
			    (int)(sizeof(subjects) / sizeof(subjects[0])),
			    argc > 1 ? argv[1] : NULL);
}
