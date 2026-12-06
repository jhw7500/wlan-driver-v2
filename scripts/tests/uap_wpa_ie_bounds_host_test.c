/* Host test for issue #151, uAP layer.
 *
 * When user space starts an AP, woal_find_wpa_ies() of
 * mlinux/moal_uap_cfg80211.c looks for an RSN element and a WPA element in
 * the beacon tail and hands each one to woal_check_rsn_ie() or
 * woal_check_wpa_ie().  Those read the group cipher, the pairwise cipher list
 * and the AKM list of the element.  The runner copies the three functions
 * verbatim out of the source file; this file supplies the few names they use
 * of the kernel and of moal_main.h.
 *
 * Each scenario builds a tail that holds one RSN or WPA element and ends with
 * it, and passes the tail to woal_find_wpa_ies().  An element whose pairwise
 * count announces more suites than the element holds yields no pairwise
 * cipher: the check returns MFALSE before it reads the list.  An element whose
 * list fits keeps the pairwise ciphers it lists, also when the AKM list behind
 * it does not fit.
 *
 * The runner builds the test twice.
 *  - guard build: the tail is followed by GUARD bytes that each hold the CCMP
 *    suite type, so a read of a pairwise suite behind the element turns on
 *    the CCMP bit.
 *  - address sanitizer build (UAP_WPA_TEST_NO_GUARD): the tail has its exact
 *    size, so the sanitizer stops the test at the first read beyond it.
 *
 * [change] checks fail on the code before the fix.  [keep] checks hold on
 * both.
 *
 * With one argument the test runs only the scenario of that name.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mlan_decl.h"
#include "mlan_ioctl.h"
#include "mlan_ieee.h"

#ifdef UAP_WPA_TEST_NO_GUARD
#define GUARD 0
#else
#define GUARD 8
#endif

/* ---- what the copied functions use of the kernel and of moal_main.h ---- */
typedef t_u8 u8;
/* The host is little-endian like the target, so the field is read as is. */
#define woal_le16_to_cpu(x) (x)

/* As in the product's DEBUG_LEVEL1 build, a message evaluates its arguments. */
static void shim_print(const char *format, ...)
{
	(void)format;
}
#define PRINTM(level, ...) shim_print(__VA_ARGS__)

#include "woal_check_rsn_ie.inc"
#include "woal_check_wpa_ie.inc"
#include "woal_find_wpa_ies.inc"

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
		printf("PASS uap-wpa [%s]: %s: %s = %ld\n", kind, scenario,
		       name, actual);
	} else {
		printf("FAIL uap-wpa [%s]: %s: %s = %ld, expected %ld\n", kind,
		       scenario, name, actual, expected);
		failures++;
	}
}

static void harness_error(const char *scenario, const char *what)
{
	printf("HARNESS uap-wpa: %s: %s\n", scenario, what);
	harness_errors++;
}

/* ---- building one element ---- */
enum kind { KIND_RSN, KIND_WPA };

#define MAX_ELEM 64

struct elem {
	enum kind kind;
	t_u8 bytes[MAX_ELEM];
	int len; /* bytes written so far, header included */
};

static const t_u8 rsn_oui[3] = {0x00, 0x0f, 0xac};
static const t_u8 wpa_oui[3] = {0x00, 0x50, 0xf2};

static void put_byte(struct elem *e, t_u8 byte)
{
	if (e->len < MAX_ELEM)
		e->bytes[e->len] = byte;
	e->len++;
}

static void put_suite(struct elem *e, t_u8 type)
{
	const t_u8 *oui = e->kind == KIND_RSN ? rsn_oui : wpa_oui;

	put_byte(e, oui[0]);
	put_byte(e, oui[1]);
	put_byte(e, oui[2]);
	put_byte(e, type);
}

/* Element ID, length (set by finish_elem()), the WPA OUI and type, version 1,
 * a CCMP group cipher and the pairwise count.
 */
static void start_elem(struct elem *e, enum kind kind, t_u16 count)
{
	e->kind = kind;
	e->len = 0;
	put_byte(e, kind == KIND_RSN ? RSN_IE : VENDOR_SPECIFIC_221);
	put_byte(e, 0);
	if (kind == KIND_WPA) {
		put_byte(e, 0x00);
		put_byte(e, 0x50);
		put_byte(e, 0xf2);
		put_byte(e, 0x01);
	}
	put_byte(e, 0x01);
	put_byte(e, 0x00);
	put_suite(e, WPA_CIPHER_AES_CCM);
	put_byte(e, (t_u8)(count & 0xff));
	put_byte(e, (t_u8)(count >> 8));
}

static void finish_elem(const char *scenario, struct elem *e)
{
	if (e->len > MAX_ELEM || e->len - 2 > 0xff)
		harness_error(scenario, "element does not fit the builder");
	else
		e->bytes[1] = (t_u8)(e->len - 2);
}

static int fixed_part(enum kind kind)
{
	return kind == KIND_RSN ? (int)sizeof(IEEEtypes_Rsn_t) :
				  (int)sizeof(IEEEtypes_Wpa_t);
}

/* ---- running one tail ---- */
struct outcome {
	t_u8 found;
	t_u8 pairwise;
	t_u8 group;
	t_u8 key_mgmt;
	t_u8 protocol;
};

/* The tail is the element alone, so the buffer ends where the element ends. */
static int run_elem(const char *scenario, const struct elem *e,
		    struct outcome *out)
{
	mlan_uap_bss_param sys_config;
	t_u8 *tail;

	if (e->len > MAX_ELEM || e->bytes[1] + 2 != e->len) {
		harness_error(scenario, "element length byte does not match");
		return -1;
	}
	tail = malloc(e->len + GUARD);
	if (!tail) {
		harness_error(scenario, "out of memory");
		return -1;
	}
	memcpy(tail, e->bytes, e->len);
#if GUARD
	memset(tail + e->len, WPA_CIPHER_AES_CCM, GUARD);
#endif
	memset(&sys_config, 0, sizeof(sys_config));
	out->found = woal_find_wpa_ies(tail, e->len, &sys_config);
	out->pairwise = e->kind == KIND_RSN ?
				sys_config.wpa_cfg.pairwise_cipher_wpa2 :
				sys_config.wpa_cfg.pairwise_cipher_wpa;
	out->group = sys_config.wpa_cfg.group_cipher;
	out->key_mgmt = (t_u8)sys_config.key_mgmt;
	out->protocol = (t_u8)sys_config.protocol;
	free(tail);
	return 0;
}

/* The scenario is about a pairwise list that does not fit the element: check
 * that the element built for it really announces more than it holds, and that
 * the guard covers every suite type the old code reads.
 */
static int list_overruns(const char *scenario, const struct elem *e,
			 int count)
{
	int room = e->len - fixed_part(e->kind);

	if (room >= count * (int)sizeof(wpa_suite)) {
		harness_error(scenario, "pairwise list fits the element");
		return 0;
	}
	if (count * (int)sizeof(wpa_suite) - room > GUARD && GUARD) {
		harness_error(scenario, "pairwise list reaches past the guard");
		return 0;
	}
	return 1;
}

static const char *pairwise_name(enum kind kind)
{
	return kind == KIND_RSN ? "pairwise_cipher_wpa2" :
				  "pairwise_cipher_wpa";
}

/* ---- scenarios ---- */

/* One CCMP pairwise suite and one PSK AKM suite. */
static void well_formed(const char *scenario, int kind)
{
	struct elem e;
	struct outcome out;

	start_elem(&e, kind, 1);
	put_suite(&e, WPA_CIPHER_AES_CCM);
	put_byte(&e, 0x01); /* AKM count */
	put_byte(&e, 0x00);
	put_suite(&e, RSN_AKM_PSK);
	finish_elem(scenario, &e);
	if (run_elem(scenario, &e, &out))
		return;
	expect_long("keep", scenario, out.found, MTRUE, "woal_find_wpa_ies()");
	expect_long("keep", scenario, out.pairwise, CIPHER_AES_CCMP,
		    pairwise_name(kind));
	expect_long("keep", scenario, out.group, CIPHER_AES_CCMP,
		    "group_cipher");
	expect_long("keep", scenario, out.key_mgmt, KEY_MGMT_PSK, "key_mgmt");
	expect_long("keep", scenario, out.protocol,
		    kind == KIND_RSN ? PROTOCOL_WPA2 : PROTOCOL_WPA,
		    "protocol");
}

/* Two pairwise suites, TKIP and CCMP, that fill their room exactly. */
static void two_pairwise(const char *scenario, int kind)
{
	struct elem e;
	struct outcome out;

	start_elem(&e, kind, 2);
	put_suite(&e, WPA_CIPHER_TKIP);
	put_suite(&e, WPA_CIPHER_AES_CCM);
	put_byte(&e, 0x01);
	put_byte(&e, 0x00);
	put_suite(&e, RSN_AKM_PSK);
	finish_elem(scenario, &e);
	if (run_elem(scenario, &e, &out))
		return;
	expect_long("keep", scenario, out.found, MTRUE, "woal_find_wpa_ies()");
	expect_long("keep", scenario, out.pairwise,
		    CIPHER_TKIP | CIPHER_AES_CCMP, pairwise_name(kind));
}

/* The element ends right after a TKIP pairwise list that fits it: the AKM list
 * is missing.  The check fails on the AKM list, as before, and the pairwise
 * cipher it read stays.
 */
static void akm_missing(const char *scenario, int kind)
{
	struct elem e;
	struct outcome out;

	start_elem(&e, kind, 1);
	put_suite(&e, WPA_CIPHER_TKIP);
	finish_elem(scenario, &e);
	if (run_elem(scenario, &e, &out))
		return;
	expect_long("keep", scenario, out.found, MFALSE, "woal_find_wpa_ies()");
	expect_long("keep", scenario, out.pairwise, CIPHER_TKIP,
		    pairwise_name(kind));
}

/* The count says two, the element holds one TKIP suite. */
static void count_over(const char *scenario, int kind)
{
	struct elem e;
	struct outcome out;

	start_elem(&e, kind, 2);
	put_suite(&e, WPA_CIPHER_TKIP);
	finish_elem(scenario, &e);
	if (!list_overruns(scenario, &e, 2) || run_elem(scenario, &e, &out))
		return;
	expect_long("keep", scenario, out.found, MFALSE, "woal_find_wpa_ies()");
	expect_long("change", scenario, out.pairwise, 0, pairwise_name(kind));
}

/* The count says one, the element ends with the count. */
static void list_absent(const char *scenario, int kind)
{
	struct elem e;
	struct outcome out;

	start_elem(&e, kind, 1);
	finish_elem(scenario, &e);
	if (!list_overruns(scenario, &e, 1) || run_elem(scenario, &e, &out))
		return;
	expect_long("keep", scenario, out.found, MFALSE, "woal_find_wpa_ies()");
	expect_long("change", scenario, out.pairwise, 0, pairwise_name(kind));
}

/* The count says one, the element holds the first two bytes of that suite. */
static void partial_suite(const char *scenario, int kind)
{
	struct elem e;
	struct outcome out;

	start_elem(&e, kind, 1);
	put_byte(&e, kind == KIND_RSN ? rsn_oui[0] : wpa_oui[0]);
	put_byte(&e, kind == KIND_RSN ? rsn_oui[1] : wpa_oui[1]);
	finish_elem(scenario, &e);
	if (!list_overruns(scenario, &e, 1) || run_elem(scenario, &e, &out))
		return;
	expect_long("keep", scenario, out.found, MFALSE, "woal_find_wpa_ies()");
	expect_long("change", scenario, out.pairwise, 0, pairwise_name(kind));
}

/* A pairwise count of zero was refused before the fix and still is. */
static void count_zero(const char *scenario, int kind)
{
	struct elem e;
	struct outcome out;

	start_elem(&e, kind, 0);
	put_byte(&e, 0x01);
	put_byte(&e, 0x00);
	put_suite(&e, RSN_AKM_PSK);
	finish_elem(scenario, &e);
	if (run_elem(scenario, &e, &out))
		return;
	expect_long("keep", scenario, out.found, MFALSE, "woal_find_wpa_ies()");
	expect_long("keep", scenario, out.pairwise, 0, pairwise_name(kind));
}

static const struct {
	const char *name;
	void (*run)(const char *scenario, int kind);
	int kind;
} scenarios[] = {
	{"rsn-well-formed", well_formed, KIND_RSN},
	{"wpa-well-formed", well_formed, KIND_WPA},
	{"rsn-two-pairwise", two_pairwise, KIND_RSN},
	{"wpa-two-pairwise", two_pairwise, KIND_WPA},
	{"rsn-akm-missing", akm_missing, KIND_RSN},
	{"wpa-akm-missing", akm_missing, KIND_WPA},
	{"rsn-count-zero", count_zero, KIND_RSN},
	{"wpa-count-zero", count_zero, KIND_WPA},
	{"rsn-count-over", count_over, KIND_RSN},
	{"wpa-count-over", count_over, KIND_WPA},
	{"rsn-list-absent", list_absent, KIND_RSN},
	{"wpa-list-absent", list_absent, KIND_WPA},
	{"rsn-partial-suite", partial_suite, KIND_RSN},
	{"wpa-partial-suite", partial_suite, KIND_WPA},
};

int main(int argc, char **argv)
{
	unsigned int i;
	int ran = 0;

	for (i = 0; i < sizeof(scenarios) / sizeof(scenarios[0]); i++) {
		if (argc > 1 && strcmp(argv[1], scenarios[i].name))
			continue;
		scenarios[i].run(scenarios[i].name, scenarios[i].kind);
		ran++;
	}
	if (!ran) {
		printf("uap-wpa host test: no scenario named %s\n", argv[1]);
		return 2;
	}

	printf("uap-wpa host test (%s build): %d scenario(s), %d failure(s), %d harness error(s), %d change check(s), %d keep check(s)\n",
	       GUARD ? "guard" : "exact-size", ran, failures, harness_errors,
	       change_checks, keep_checks);
	return failures || harness_errors ? 1 : 0;
}
