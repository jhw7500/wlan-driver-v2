/* Host test for issue #147, mlinux layer.
 *
 * Seven functions of mlinux/moal_uap_cfg80211.c, moal_sta_cfg80211.c and
 * moal_cfg80211.c read elements that user space hands to cfg80211.  The
 * runner copies them verbatim out of the source files.  This file supplies
 * the few names they use of the kernel and of moal_main.h and stands in for
 * the functions they call.  vendor_ie_oui_len_host_test.h describes the
 * scenarios and the two builds.
 */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mlan_decl.h"
#include "mlan_ioctl.h"
#include "mlan_ieee.h"

#include "vendor_ie_oui_len_host_test.h"

/* ---- what the copied functions use of the kernel and of moal_main.h ---- */
typedef t_u8 u8;
#define KERNEL_VERSION(a, b, c) (((a) << 16) + ((b) << 8) + (c))
/* the product's kernel, so that the same branches are compiled */
#define CFG80211_VERSION_CODE KERNEL_VERSION(6, 6, 3)
#define fallthrough __attribute__((__fallthrough__))
#define WLAN_EID_ERP_INFO 42
#define NL80211_BAND_6GHZ 3
#define IE_MASK_WPS 0x0001
#define IE_MASK_P2P 0x0002
#define IE_MASK_WFD 0x0004
#define IE_MASK_VENDOR 0x0008
#define IE_MASK_EXTCAP 0x0010
enum { MOAL_NO_WAIT, MOAL_IOCTL_WAIT, MOAL_IOCTL_WAIT_TIMEOUT };
enum ext_mod_params { EXT_HOST_MLME };

typedef struct {
	t_u16 fw_bands;
} moal_handle;

struct shim_channel {
	int band;
};

typedef struct {
	moal_handle *phandle;
	t_u8 bss_type;
	t_u8 bss_started;
	struct {
		struct shim_channel *chan;
	} chan;
} moal_private;

/* As in the product's DEBUG_LEVEL1 build, a message evaluates its arguments,
 * so a message that prints bytes of an element reads them.
 */
static void shim_print(const char *format, ...)
{
	(void)format;
}
#define PRINTM(level, ...) shim_print(__VA_ARGS__)
#define ENTER()
#define LEAVE()
#define DBG_HEXDUMP(level, title, buf, len)                                    \
	do {                                                                   \
	} while (0)

/* ---- stand-ins for the functions that the copied functions call ---- */
static int wpa_checks;
static int wps_cfgs;
static int gen_ie_sets;
static int registrar_checks;
static int multi_ap_cfgs;
static t_u8 multi_ap_flag;

/* Same contract as the driver's: never copy more than dest_size. */
static t_void *moal_memcpy_ext(t_void *pmoal, t_void *pdest, const t_void *psrc,
			       t_u32 num, t_u32 dest_size)
{
	if (pdest && psrc && num && dest_size)
		memcpy(pdest, psrc, num < dest_size ? num : dest_size);
	return pdest;
}

static t_u8 woal_check_rsn_ie(const IEEEtypes_Rsn_t *rsn_ie,
			      mlan_uap_bss_param *sys_config)
{
	return MTRUE;
}

static t_u8 woal_check_wpa_ie(const IEEEtypes_Wpa_t *wpa_ie,
			      mlan_uap_bss_param *sys_config)
{
	wpa_checks++;
	return MTRUE;
}

static int woal_wps_cfg(moal_private *priv, int enable)
{
	wps_cfgs++;
	return 0;
}

static mlan_status woal_multi_ap_cfg(moal_private *priv, t_u8 wait_option,
				     t_u8 flag, t_u16 peer_aid)
{
	multi_ap_cfgs++;
	multi_ap_flag = flag;
	return MLAN_STATUS_SUCCESS;
}

static mlan_status woal_set_hotspotcfg(moal_private *priv, t_u8 wait_option,
				       t_u32 hotspotcfg)
{
	return MLAN_STATUS_SUCCESS;
}

static mlan_status woal_set_get_gen_ie(moal_private *priv, t_u32 action,
				       const t_u8 *ie, t_u8 *get_ie,
				       int *ie_len, t_u8 wait_option)
{
	gen_ie_sets++;
	return MLAN_STATUS_SUCCESS;
}

static int woal_11ax_cfg(moal_private *priv, t_u8 action,
			 mlan_ds_11ax_he_cfg *he_cfg, t_u8 wait_option)
{
	return 0;
}

static mlan_status woal_set_11d(moal_private *priv, t_u8 wait_option,
				t_u8 enable)
{
	return MLAN_STATUS_SUCCESS;
}

static t_u8 woal_find_ie(const t_u8 *ie, int len, const t_u8 *spec_ie,
			 int spec_len)
{
	return MFALSE;
}

static t_u8 moal_extflg_isset(moal_handle *handle, enum ext_mod_params idx)
{
	return MFALSE;
}

static t_u8 is_selected_registrar_on(const t_u8 *ie, int len)
{
	registrar_checks++;
	return MTRUE;
}

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wsign-compare"
#include "woal_find_wpa_ies.inc"
#include "woal_set_wmm_ies.inc"
#include "woal_cfg80211_assoc_ies_cfg.inc"
#include "woal_find_wps_ie_in_probereq.inc"
#include "woal_get_specific_ie.inc"
#include "woal_filter_beacon_ies.inc"
#include "woal_is_selected_registrar_on.inc"
#pragma GCC diagnostic pop

#define WPA_OUI_TYPE {0x00, 0x50, 0xf2, 0x01}
#define WMM_OUI_TYPE {0x00, 0x50, 0xf2, 0x02}
#define WPS_OUI_TYPE {0x00, 0x50, 0xf2, 0x04}
/* body length of a WMM parameter element, the only one woal_set_wmm_ies()
 * takes
 */
#define WMM_PARAM_BODY_LEN (sizeof(IEEEtypes_WmmParameter_t) - ELEMENT_HDR_LEN)
#define MULTIAP_OUI_TYPE {0x50, 0x6f, 0x9a, 0x1b}
/* body length of the shortest Multi-AP element that holds the flag: the
 * vendor header behind the element header, then the flag
 */
#define MULTIAP_BODY_LEN                                                       \
	(sizeof(IEEEtypes_VendorHeader_t) - ELEMENT_HDR_LEN + 1)
#define MULTIAP_FLAG 0x80

static moal_handle handle;
static struct shim_channel channel;
static moal_private priv = {.phandle = &handle, .chan = {&channel}};

static void check_find_wpa_ies(const char *scenario, enum shape shape,
			       t_u8 body_len, t_u8 *ie, t_u32 len)
{
	static mlan_uap_bss_param sys_config;
	const char *kind = shape == SHAPE_SHORT ? "change" : "keep";
	long expected = shape == SHAPE_SHORT ? 0 : 1;
	t_u8 found;

	memset(&sys_config, 0, sizeof(sys_config));
	wpa_checks = 0;
	found = woal_find_wpa_ies(ie, (int)len, &sys_config);
	expect_long(kind, scenario, wpa_checks, expected,
		    "elements taken for a WPA element");
	expect_long(kind, scenario, found, expected, "woal_find_wpa_ies()");
}

/* The function takes a WMM element only when it has the size of a WMM
 * parameter element, which a short element never has.  The guard build
 * therefore shows nothing for a short element; the sanitizer build shows the
 * read behind it.
 */
static void check_set_wmm_ies(const char *scenario, enum shape shape,
			      t_u8 body_len, t_u8 *ie, t_u32 len)
{
	static mlan_uap_bss_param sys_config;

	memset(&sys_config, 0, sizeof(sys_config));
	woal_set_wmm_ies(&priv, ie, (int)len, &sys_config);
	expect_long("keep", scenario, sys_config.uap_host_based_config,
		    shape == SHAPE_SHORT ? MFALSE : MTRUE,
		    "uap_host_based_config");
}

/* The function hands every vendor element on to the generic element setting,
 * a short one included, and enables a WPS session for a WPS element.
 */
static void check_assoc_ies_cfg(const char *scenario, enum shape shape,
				t_u8 body_len, t_u8 *ie, t_u32 len)
{
	int rc;

	wps_cfgs = 0;
	gen_ie_sets = 0;
	rc = woal_cfg80211_assoc_ies_cfg(&priv, ie, len, MOAL_IOCTL_WAIT);
	expect_long("keep", scenario, rc, 0, "woal_cfg80211_assoc_ies_cfg()");
	expect_long(shape == SHAPE_SHORT ? "change" : "keep", scenario,
		    wps_cfgs, shape == SHAPE_SHORT ? 0 : 1,
		    "WPS sessions enabled");
	expect_long("keep", scenario, gen_ie_sets,
		    shape == SHAPE_SHORT_THEN_FULL ? 2 : 1,
		    "elements handed on");
}

/* The function configures Multi-AP with the flag of a Multi-AP element, the
 * first byte behind the vendor header, and hands the element on like every
 * vendor element.  An element that ends before the flag has none: it
 * configures nothing and is still handed on.
 */
static void check_assoc_ies_cfg_multiap(const char *scenario, enum shape shape,
					t_u8 body_len, t_u8 *ie, t_u32 len)
{
	int rc;

	/* the flag is the last byte of the full element */
	if (shape != SHAPE_SHORT)
		ie[len - 1] = MULTIAP_FLAG;
	multi_ap_cfgs = 0;
	multi_ap_flag = 0;
	gen_ie_sets = 0;
	rc = woal_cfg80211_assoc_ies_cfg(&priv, ie, len, MOAL_IOCTL_WAIT);
	expect_long("keep", scenario, rc, 0, "woal_cfg80211_assoc_ies_cfg()");
	expect_long(shape == SHAPE_SHORT ? "change" : "keep", scenario,
		    multi_ap_cfgs, shape == SHAPE_SHORT ? 0 : 1,
		    "Multi-AP configurations");
	if (shape != SHAPE_SHORT)
		expect_long("keep", scenario, multi_ap_flag, MULTIAP_FLAG,
			    "Multi-AP flag");
	expect_long("keep", scenario, gen_ie_sets,
		    shape == SHAPE_SHORT_THEN_FULL ? 2 : 1,
		    "elements handed on");
}

static void check_find_wps_ie_in_probereq(const char *scenario,
					  enum shape shape, t_u8 body_len,
					  t_u8 *ie, t_u32 len)
{
	int found = woal_find_wps_ie_in_probereq(ie, len);

	expect_long(shape == SHAPE_SHORT ? "change" : "keep", scenario, found,
		    shape == SHAPE_SHORT ? MFALSE : MTRUE,
		    "woal_find_wps_ie_in_probereq()");
}

/* Bytes that a function copied to its output when it was asked for, or left,
 * the vendor elements of no OUI that it knows: all of a short element, none
 * of the full one, whose OUI it knows.
 */
static long expected_out_len(enum shape shape, t_u8 body_len)
{
	if (shape == SHAPE_FULL)
		return 0;
	return ELEMENT_HDR_LEN + body_len;
}

/* What the function copied is the short element itself, byte for byte.  It
 * stands at the head of the list in both shapes that have one.
 */
static void expect_short_element_copied(const char *scenario, enum shape shape,
					t_u8 body_len, const t_u8 *ie,
					const t_u8 *out, t_u16 out_len)
{
	long expected = expected_out_len(shape, body_len);

	if (!expected)
		return;
	expect_long(shape == SHAPE_SHORT ? "change" : "keep", scenario,
		    out_len == expected && !memcmp(out, ie, expected), 1,
		    "copied bytes are the short element's");
}

/* Asked for the vendor elements only, the function leaves a WPS element out. */
static void check_get_specific_ie(const char *scenario, enum shape shape,
				  t_u8 body_len, t_u8 *ie, t_u32 len)
{
	t_u8 out[64];
	t_u16 out_len;

	out_len = woal_get_specific_ie(ie, len, out, sizeof(out),
				       IE_MASK_VENDOR);
	expect_long(shape == SHAPE_SHORT ? "change" : "keep", scenario,
		    out_len, expected_out_len(shape, body_len),
		    "bytes copied as vendor elements");
	expect_short_element_copied(scenario, shape, body_len, ie, out,
				    out_len);
}

/* With nothing else to filter, the function drops a WMM element and keeps the
 * other vendor elements.
 */
static void check_filter_beacon_ies(const char *scenario, enum shape shape,
				    t_u8 body_len, t_u8 *ie, t_u32 len)
{
	t_u8 out[64];
	t_u16 out_len;

	out_len = woal_filter_beacon_ies(&priv, ie, len, out, sizeof(out), 0,
					 NULL, 0);
	expect_long(shape == SHAPE_SHORT ? "change" : "keep", scenario,
		    out_len, expected_out_len(shape, body_len),
		    "bytes kept in the beacon elements");
	expect_short_element_copied(scenario, shape, body_len, ie, out,
				    out_len);
}

static void check_is_selected_registrar_on(const char *scenario,
					   enum shape shape, t_u8 body_len,
					   t_u8 *ie, t_u32 len)
{
	const char *kind = shape == SHAPE_SHORT ? "change" : "keep";
	long expected = shape == SHAPE_SHORT ? 0 : 1;
	t_u16 on;

	registrar_checks = 0;
	on = woal_is_selected_registrar_on(ie, len);
	expect_long(kind, scenario, registrar_checks, expected,
		    "elements taken for a WPS element");
	expect_long(kind, scenario, on, expected,
		    "woal_is_selected_registrar_on()");
}

static const struct subject subjects[] = {
	{"woal_find_wpa_ies", WPA_OUI_TYPE, OUI_TYPE_LEN, check_find_wpa_ies,
	 OUI_TYPE_LEN},
	{"woal_set_wmm_ies", WMM_OUI_TYPE, WMM_PARAM_BODY_LEN,
	 check_set_wmm_ies, OUI_TYPE_LEN},
	{"woal_cfg80211_assoc_ies_cfg", WPS_OUI_TYPE, OUI_TYPE_LEN,
	 check_assoc_ies_cfg, OUI_TYPE_LEN},
	{"woal_cfg80211_assoc_ies_cfg_multiap", MULTIAP_OUI_TYPE,
	 MULTIAP_BODY_LEN, check_assoc_ies_cfg_multiap, MULTIAP_BODY_LEN},
	{"woal_find_wps_ie_in_probereq", WPS_OUI_TYPE, OUI_TYPE_LEN,
	 check_find_wps_ie_in_probereq, OUI_TYPE_LEN},
	{"woal_get_specific_ie", WPS_OUI_TYPE, OUI_TYPE_LEN,
	 check_get_specific_ie, OUI_TYPE_LEN},
	{"woal_filter_beacon_ies", WMM_OUI_TYPE, OUI_TYPE_LEN,
	 check_filter_beacon_ies, OUI_TYPE_LEN},
	{"woal_is_selected_registrar_on", WPS_OUI_TYPE, OUI_TYPE_LEN,
	 check_is_selected_registrar_on, OUI_TYPE_LEN},
};

int main(int argc, char **argv)
{
	return run_subjects("moal", subjects,
			    (int)(sizeof(subjects) / sizeof(subjects[0])),
			    argc > 1 ? argv[1] : NULL);
}
