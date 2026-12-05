/* Host test for issue #147, mlan layer.
 *
 * wlan_check_sta_vendor_ies() and wlan_is_wmm_ie_present() of
 * mlan/mlan_misc.c read the elements of an association request that the
 * micro AP received.  The runner copies both verbatim out of the source file.
 * vendor_ie_oui_len_host_test.h describes the scenarios and the two builds.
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

#define APPLE_OUI_TYPE {0x00, 0x17, 0xf2, 0x0a}
#define WMM_OUI_TYPE {0x00, 0x50, 0xf2, 0x02}

static mlan_adapter adapter;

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

static const struct subject subjects[] = {
	{"wlan_check_sta_vendor_ies", APPLE_OUI_TYPE, OUI_TYPE_LEN,
	 check_sta_vendor_ies, OUI_TYPE_LEN},
	{"wlan_is_wmm_ie_present", WMM_OUI_TYPE, OUI_TYPE_LEN,
	 check_wmm_ie_present, OUI_TYPE_LEN},
};

int main(int argc, char **argv)
{
	adapter.callbacks.moal_memcpy_ext = t_memcpy_ext;
	adapter.callbacks.moal_memcmp = t_memcmp;
	return run_subjects("mlan", subjects,
			    (int)(sizeof(subjects) / sizeof(subjects[0])),
			    argc > 1 ? argv[1] : NULL);
}
