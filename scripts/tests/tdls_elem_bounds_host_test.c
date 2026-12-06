/* Host test for issue #152.
 *
 * wlan_process_tdls_action_frame() of mlan/mlan_sta_rx.c reads the elements
 * of a TDLS setup request, response or confirm that the station received and
 * keeps what it finds in the station entry of the peer.  Nine of its element
 * branches read a fixed size: HT capabilities, HT operation, 20/40 BSS
 * coexistence, QoS info, link identifier, VHT capabilities, VHT operation,
 * AID, and the extension ID of an extension element.  The runner copies the
 * function verbatim out of the source file.
 *
 * Each scenario sends a setup confirm whose element list holds one or two
 * elements of one branch to a station entry whose every byte is PREFILL.
 *  - <branch>-short-<n>: one element with an n-byte body, shorter than what
 *    the branch reads, as the last element.  The entry keeps its bytes: the
 *    field of the branch and the flag it turns on (is_11n_enabled,
 *    is_11ac_enabled, is_wmm_enabled, is_11ax_enabled) stay PREFILL.
 *  - <branch>-full: one element with the body length of the standard.  The
 *    entry takes it.
 *  - <branch>-longer: one element one byte longer than that.  The entry
 *    takes it.
 *  - <branch>-short-then-full: an element one byte short, then a full one.
 *    The entry takes the full one: a short element does not end the list.
 *
 * The body lengths of the standard are written here as numbers rather than
 * taken from the driver's structures, so a structure that differs from the
 * standard shows in the full and longer scenarios and in a [keep] check.
 *
 * The runner builds the test twice.
 *  - guard build: GUARD bytes follow the frame, each holding the extension ID
 *    of HE capabilities.  A read behind a short element copies them into the
 *    entry, and a read of the extension ID behind an empty extension element
 *    takes the HE capabilities branch.
 *  - address sanitizer build (TDLS_ELEM_TEST_NO_GUARD): the frame has its
 *    exact size, so the sanitizer stops the test at the first read behind it.
 *
 * [change] checks fail on the code before the fix.  [keep] checks hold on
 * both.
 *
 * With one argument the test runs only the scenario of that name.
 */
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mlan.h"
#include "mlan_util.h"
#include "mlan_join.h"
#include "mlan_fw.h"
#include "mlan_main.h"

#include "wlan_process_tdls_action_frame.inc"

#ifdef TDLS_ELEM_TEST_NO_GUARD
#define GUARD 0
#else
/* more than the longest fixed read behind an empty element: 28 bytes of HT
 * capabilities
 */
#define GUARD 32
#endif

#define PREFILL 0xa5
#define ELEMENT_HDR_LEN 2
#define MAX_BODY 32
/* A TDLS setup confirm up to its elements: the Ethernet header, payload type,
 * category, action, status code and dialog token.
 */
#define TDLS_CONFIRM_HDR_LEN (sizeof(EthII_Hdr_t) + 6)

/* ---- what the copied function uses of the rest of mlan ---- */
static mlan_adapter adapter;
static mlan_private priv;
/* the station entry of the peer that sent the TDLS frame */
static sta_node peer;

sta_node *wlan_add_station_entry(mlan_private *pmpriv, t_u8 *mac)
{
	return &peer;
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

/* ---- checks ---- */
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
		printf("PASS tdls-elem [%s]: %s: %s = %ld\n", kind, scenario,
		       name, actual);
	} else {
		printf("FAIL tdls-elem [%s]: %s: %s = %ld, expected %ld\n",
		       kind, scenario, name, actual, expected);
		failures++;
	}
}

static void harness_error(const char *scenario, const char *what)
{
	printf("HARNESS tdls-elem: %s: %s\n", scenario, what);
	harness_errors++;
}

/* ---- the nine branches ---- */
enum copy {
	/* the branch copies the driver's structure of the element */
	COPY_STRUCT,
	/* the branch keeps the first body byte (QoS info) */
	COPY_BYTE,
	/* the branch reads the extension ID and, for HE capabilities, copies
	 * the element up to its length
	 */
	COPY_HE_CAP,
};

struct branch {
	const char *name;
	t_u8 id;
	/* body length of the shortest element of the standard */
	int std_body;
	/* body length of the driver's structure, -1 for none */
	int struct_body;
	const char *field_name;
	size_t field_off;
	size_t field_size;
	/* the flag the branch turns on, NULL and -1 for none */
	const char *flag_name;
	int flag_off;
	enum copy copy;
};

#define FIELD(f) #f, offsetof(sta_node, f), sizeof(((sta_node *)0)->f)
#define FLAG(f) #f, (int)offsetof(sta_node, f)
#define NO_FLAG NULL, -1
#define BODY(t) ((int)sizeof(t) - (int)sizeof(IEEEtypes_Header_t))

static const struct branch branches[] = {
	{"ht-cap", HT_CAPABILITY, 26, BODY(IEEEtypes_HTCap_t), FIELD(HTcap),
	 FLAG(is_11n_enabled), COPY_STRUCT},
	{"ht-op", HT_OPERATION, 22, BODY(IEEEtypes_HTInfo_t), FIELD(HTInfo),
	 NO_FLAG, COPY_STRUCT},
	{"bss-coex", BSSCO_2040, 1, BODY(IEEEtypes_2040BSSCo_t),
	 FIELD(BSSCO_20_40), NO_FLAG, COPY_STRUCT},
	{"qos-info", QOS_INFO, 1, -1, FIELD(qos_info), FLAG(is_wmm_enabled),
	 COPY_BYTE},
	{"link-id", LINK_ID, 18, BODY(IEEEtypes_LinkIDElement_t),
	 FIELD(link_ie), NO_FLAG, COPY_STRUCT},
	{"vht-cap", VHT_CAPABILITY, 12, BODY(IEEEtypes_VHTCap_t),
	 FIELD(vht_cap), FLAG(is_11ac_enabled), COPY_STRUCT},
	{"vht-op", VHT_OPERATION, 5, BODY(IEEEtypes_VHTOprat_t),
	 FIELD(vht_oprat), NO_FLAG, COPY_STRUCT},
	{"aid", AID_INFO, 2, BODY(IEEEtypes_AID_t), FIELD(aid_info), NO_FLAG,
	 COPY_STRUCT},
	{"extension", EXTENSION, 1, BODY(IEEEtypes_Extension_t),
	 FIELD(tdls_he_cap), FLAG(is_11ax_enabled), COPY_HE_CAP},
};

/* ---- building and sending a frame ---- */

/* Body byte i of an element: for an extension element the extension ID of HE
 * capabilities first, then a pattern that no PREFILL byte matches.
 */
static t_u8 body_byte(const struct branch *b, int i)
{
	if (b->copy == COPY_HE_CAP && i == 0)
		return HE_CAPABILITY;
	return (t_u8)(0x10 + i);
}

static t_u8 *put_element(t_u8 *pos, const struct branch *b, int body)
{
	int i;

	*pos++ = b->id;
	*pos++ = (t_u8)body;
	for (i = 0; i < body; i++)
		*pos++ = body_byte(b, i);
	return pos;
}

/* Send a setup confirm that carries the element list to an entry whose every
 * byte is PREFILL.  The frame buffer ends where the list ends.
 */
static int send_confirm(const char *scenario, const t_u8 *list, t_u32 len)
{
	const t_u32 frame_len = TDLS_CONFIRM_HDR_LEN + len;
	t_u8 *frame = malloc(frame_len + GUARD);

	if (!frame) {
		harness_error(scenario, "out of memory");
		return -1;
	}
	__builtin_memset(frame, 0, TDLS_CONFIRM_HDR_LEN);
	frame[sizeof(EthII_Hdr_t)] = 2; /* payload type: TDLS */
	frame[sizeof(EthII_Hdr_t) + 1] = 0x0c; /* category: TDLS */
	frame[sizeof(EthII_Hdr_t) + 2] = TDLS_SETUP_CONFIRM;
	__builtin_memcpy(frame + TDLS_CONFIRM_HDR_LEN, list, len);
#if GUARD
	__builtin_memset(frame + frame_len, HE_CAPABILITY, GUARD);
#endif
	__builtin_memset(&peer, PREFILL, sizeof(peer));
	wlan_process_tdls_action_frame(&priv, frame, frame_len);
	free(frame);
	return 0;
}

/* ---- what the entry holds ---- */
static const t_u8 *field_of(const struct branch *b)
{
	return (const t_u8 *)&peer + b->field_off;
}

static long flag_of(const struct branch *b)
{
	return ((const t_u8 *)&peer)[b->flag_off];
}

static long field_untouched(const struct branch *b)
{
	const t_u8 *field = field_of(b);
	size_t i;

	for (i = 0; i < b->field_size; i++)
		if (field[i] != PREFILL)
			return 0;
	return 1;
}

/* Whether the field holds what the branch takes of the element at elem. */
static long field_took(const struct branch *b, const t_u8 *elem, int body)
{
	const t_u8 *field = field_of(b);
	size_t n;

	switch (b->copy) {
	case COPY_BYTE:
		return field[0] == elem[ELEMENT_HDR_LEN];
	case COPY_HE_CAP:
		n = ELEMENT_HDR_LEN + body;
		break;
	default:
		n = b->field_size;
		if (n > (size_t)(ELEMENT_HDR_LEN + body))
			n = ELEMENT_HDR_LEN + body;
		break;
	}
	if (n > b->field_size)
		n = b->field_size;
	return !__builtin_memcmp(field, elem, n);
}

static void expect_taken(const char *scenario, const struct branch *b,
			 const t_u8 *elem, int body)
{
	char name[64];

	snprintf(name, sizeof(name), "%s takes the element", b->field_name);
	expect_long("keep", scenario, field_took(b, elem, body), 1, name);
	if (b->flag_off >= 0)
		expect_long("keep", scenario, flag_of(b), 1, b->flag_name);
}

/* ---- scenarios ---- */
static void short_last(const char *scenario, const struct branch *b, int body)
{
	t_u8 list[ELEMENT_HDR_LEN + MAX_BODY];
	char name[64];
	t_u32 len;

	len = (t_u32)(put_element(list, b, body) - list);
	if (send_confirm(scenario, list, len))
		return;
	snprintf(name, sizeof(name), "%s untouched", b->field_name);
	expect_long("change", scenario, field_untouched(b), 1, name);
	if (b->flag_off >= 0)
		expect_long("change", scenario, flag_of(b), PREFILL,
			    b->flag_name);
}

static void full_last(const char *scenario, const struct branch *b, int body)
{
	t_u8 list[ELEMENT_HDR_LEN + MAX_BODY];
	t_u32 len;

	len = (t_u32)(put_element(list, b, body) - list);
	if (send_confirm(scenario, list, len))
		return;
	if (body == b->std_body && b->struct_body >= 0)
		expect_long("keep", scenario, b->struct_body, b->std_body,
			    "body length of the driver's structure");
	expect_taken(scenario, b, list, body);
}

static void short_then_full(const char *scenario, const struct branch *b,
			    int body)
{
	t_u8 list[2 * (ELEMENT_HDR_LEN + MAX_BODY)];
	t_u8 *second;
	t_u32 len;

	second = put_element(list, b, body);
	len = (t_u32)(put_element(second, b, b->std_body) - list);
	if (send_confirm(scenario, list, len))
		return;
	expect_taken(scenario, b, second, b->std_body);
}

static int ran;

static void run(const char *only, const struct branch *b, const char *suffix,
		void (*scenario)(const char *, const struct branch *, int),
		int body)
{
	char name[64];

	snprintf(name, sizeof(name), "%s-%s", b->name, suffix);
	if (only && strcmp(only, name))
		return;
	if (body < 0 || body > MAX_BODY) {
		harness_error(name, "body length out of the builder's range");
		return;
	}
	scenario(name, b, body);
	ran++;
}

int main(int argc, char **argv)
{
	const char *only = argc > 1 ? argv[1] : NULL;
	unsigned int i;
	int body;
	char suffix[32];

	adapter.callbacks.moal_memcpy_ext = t_memcpy_ext;
	adapter.callbacks.moal_memcmp = t_memcmp;
	priv.adapter = &adapter;

	for (i = 0; i < sizeof(branches) / sizeof(branches[0]); i++) {
		const struct branch *b = &branches[i];

		run(only, b, "full", full_last, b->std_body);
		run(only, b, "longer", full_last, b->std_body + 1);
		run(only, b, "short-then-full", short_then_full,
		    b->std_body - 1);
		for (body = 0; body < b->std_body; body++) {
			snprintf(suffix, sizeof(suffix), "short-%d", body);
			run(only, b, suffix, short_last, body);
		}
	}
	if (!ran) {
		printf("tdls-elem host test: no scenario named %s\n",
		       only ? only : "(none)");
		return 2;
	}

	printf("tdls-elem host test (%s build): %d scenario(s), %d failure(s), %d harness error(s), %d change check(s), %d keep check(s)\n",
	       GUARD ? "guard" : "exact-size", ran, failures, harness_errors,
	       change_checks, keep_checks);
	return failures || harness_errors ? 1 : 0;
}
