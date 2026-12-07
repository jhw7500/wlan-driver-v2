/* Host test for issue #156.
 *
 * The extension branch of wlan_process_tdls_action_frame() in
 * mlan/mlan_sta_rx.c keeps the HE operation element of a TDLS setup frame that
 * the station received in the station entry of the peer: he_op, an
 * IEEEtypes_HeOp_t with a 16-byte body.  wlan_cmd_tdls_oper() in
 * mlan/mlan_sta_cmd.c later writes that copy into the HE operation TLV of the
 * TDLS config link command.  The runner copies both functions verbatim out of
 * the source files.
 *
 * Each scenario sends a setup confirm whose element list holds an HE operation
 * element with an n-byte body and then an AID element to a zeroed station
 * entry, and then builds the config link command for that entry.
 *  - he-op-<n>: the frame is the same after the receive as before; the AID
 *    element reaches the entry; the entry keeps the first min(n, 16) bytes of
 *    the body and that length; the HE operation TLV of the command declares
 *    the bytes it holds, and the TDLS idle timeout TLV follows right behind
 *    them.
 *
 * 6 and 16 are the shortest and the longest body of the standard: the fixed
 * part, and the fixed part with every optional field
 * (ieee80211_he_oper_size() of the kernel).  17 and 30 are longer.  The body
 * length of 16 is written here as a number rather than taken from the driver's
 * structures; two [keep] checks compare it with them.
 *
 * [change] checks fail on the code before the fix: they are the checks of the
 * scenarios whose body is longer than 16.  [keep] checks hold on both.
 *
 * With one argument the test runs only the scenario of that name.
 */
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mlan.h"
#include "mlan_join.h"
#include "mlan_util.h"
#include "mlan_fw.h"
#include "mlan_main.h"
#include "mlan_wmm.h"
#include "mlan_11n.h"
#include "mlan_11ac.h"
#include "mlan_11ax.h"

#include "wlan_process_tdls_action_frame.inc"
#include "wlan_cmd_tdls_oper.inc"

/* longest HE operation body of the standard */
#define HE_OP_BODY 16
#define ELEMENT_HDR_LEN 2
#define TLV_HDR_LEN 4
#define MAX_BODY 255
#define AID_BODY 2
/* A TDLS setup confirm up to its elements: the Ethernet header, payload type,
 * category, action, status code and dialog token.
 */
#define TDLS_CONFIRM_HDR_LEN (sizeof(EthII_Hdr_t) + 6)

/* ---- what the copied functions use of the rest of mlan ---- */
static mlan_adapter adapter;
static mlan_private priv;
/* the station entry of the peer that sent the TDLS frame */
static sta_node peer;

sta_node *wlan_add_station_entry(mlan_private *pmpriv, t_u8 *mac)
{
	return &peer;
}

sta_node *wlan_get_station_entry(mlan_private *priv, t_u8 *mac)
{
	return &peer;
}

/* Called for a setup request only.  The test sends a setup confirm. */
t_void wlan_hold_tdls_packets(pmlan_private pmpriv, t_u8 *mac)
{
}

/* The config link command calls these only for an entry that holds HT or VHT
 * capabilities.  The entry here holds neither.
 */
void wlan_fill_ht_cap_tlv(mlan_private *priv, MrvlIETypes_HTCap_t *pht_cap,
			  t_u16 band, t_u8 fill)
{
}

void wlan_fill_vht_cap_tlv(mlan_private *priv, MrvlIETypes_VHTCap_t *pvht_cap,
			   t_u16 bands, t_u8 flag, t_u8 bw_80p80)
{
}

t_u16 wlan_fill_he_cap_tlv(mlan_private *pmpriv, t_u16 band,
			   MrvlIEtypes_Extension_t *phe_cap, t_u8 flag)
{
	return 0;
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

static void t_write_u16(void *dest, t_u16 val)
{
	__builtin_memcpy(dest, &val, sizeof(val));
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
		printf("PASS tdls-he-op [%s]: %s: %s = %ld\n", kind, scenario,
		       name, actual);
	} else {
		printf("FAIL tdls-he-op [%s]: %s: %s = %ld, expected %ld\n",
		       kind, scenario, name, actual, expected);
		failures++;
	}
}

static void harness_error(const char *scenario, const char *what)
{
	printf("HARNESS tdls-he-op: %s: %s\n", scenario, what);
	harness_errors++;
}

/* ---- the received frame ---- */

/* Body byte i of the HE operation element: the extension ID, then a pattern
 * that holds no zero byte.
 */
static t_u8 he_op_byte(int i)
{
	return i == 0 ? HE_OPERATION : (t_u8)(0x10 + i);
}

/* A setup confirm that carries an HE operation element with a body of body
 * bytes and then an AID element.  The buffer ends where the AID element ends.
 */
static t_u8 *build_confirm(int body, t_u32 *frame_len)
{
	const t_u32 len = TDLS_CONFIRM_HDR_LEN + ELEMENT_HDR_LEN + body +
			  ELEMENT_HDR_LEN + AID_BODY;
	t_u8 *frame = calloc(1, len);
	t_u8 *pos;
	int i;

	if (!frame)
		return NULL;
	frame[sizeof(EthII_Hdr_t)] = 2; /* payload type: TDLS */
	frame[sizeof(EthII_Hdr_t) + 1] = 0x0c; /* category: TDLS */
	frame[sizeof(EthII_Hdr_t) + 2] = TDLS_SETUP_CONFIRM;
	pos = frame + TDLS_CONFIRM_HDR_LEN;
	*pos++ = EXTENSION;
	*pos++ = (t_u8)body;
	for (i = 0; i < body; i++)
		*pos++ = he_op_byte(i);
	*pos++ = AID_INFO;
	*pos++ = AID_BODY;
	*pos++ = 0x34;
	*pos++ = 0x12;
	*frame_len = len;
	return frame;
}

/* ---- the config link command ---- */
static union {
	HostCmd_DS_COMMAND cmd;
	t_u8 raw[4096];
} cmdbuf;

static t_u16 le16_at(const t_u8 *p)
{
	return (t_u16)(p[0] | p[1] << 8);
}

/* The HE operation TLV of the command: the extension TLV whose body starts
 * with the extension ID of HE operation.  The TLVs follow the two bytes of
 * the capability.
 */
static const t_u8 *find_he_op_tlv(const t_u8 *pos, const t_u8 *end)
{
	pos += sizeof(t_u16);
	while (pos + TLV_HDR_LEN <= end) {
		t_u16 type = le16_at(pos);
		t_u16 len = le16_at(pos + 2);

		if (type == EXTENSION && len >= 1 &&
		    pos[TLV_HDR_LEN] == HE_OPERATION)
			return pos;
		pos += TLV_HDR_LEN + len;
	}
	return NULL;
}

/* ---- the scenario ---- */
static void he_op(const char *scenario, int body)
{
	const char *kind = body > HE_OP_BODY ? "change" : "keep";
	const int kept = body < HE_OP_BODY ? body : HE_OP_BODY;
	mlan_ds_misc_tdls_oper oper;
	const t_u8 *elem, *aid_elem, *pos, *end, *tlv, *next;
	t_u8 *frame, *before;
	t_u32 frame_len;
	t_u16 tlv_len, cmd_size;

	frame = build_confirm(body, &frame_len);
	before = malloc(frame_len);
	if (!frame || !before) {
		harness_error(scenario, "out of memory");
		free(frame);
		free(before);
		return;
	}
	__builtin_memcpy(before, frame, frame_len);
	elem = before + TDLS_CONFIRM_HDR_LEN;
	aid_elem = elem + ELEMENT_HDR_LEN + body;

	__builtin_memset(&peer, 0, sizeof(peer));
	wlan_process_tdls_action_frame(&priv, frame, frame_len);

	expect_long(kind, scenario, !__builtin_memcmp(frame, before, frame_len),
		    1, "received frame unchanged");
	expect_long(kind, scenario,
		    !__builtin_memcmp(&peer.aid_info, aid_elem,
				      ELEMENT_HDR_LEN + AID_BODY),
		    1, "aid_info takes the element after HE operation");
	expect_long(kind, scenario, peer.he_op.ieee_hdr.len, kept,
		    "he_op.ieee_hdr.len");
	expect_long("keep", scenario,
		    peer.he_op.ieee_hdr.element_id == EXTENSION &&
			    !__builtin_memcmp(&peer.he_op.ext_id,
					      elem + ELEMENT_HDR_LEN, kept),
		    1, "he_op holds the first bytes of the body");

	__builtin_memset(&cmdbuf, 0, sizeof(cmdbuf));
	__builtin_memset(&oper, 0, sizeof(oper));
	oper.tdls_action = WLAN_TDLS_CONFIG_LINK;
	wlan_cmd_tdls_oper(&priv, &cmdbuf.cmd, HostCmd_ACT_GEN_SET, &oper);

	pos = (const t_u8 *)&cmdbuf.cmd.params + sizeof(HostCmd_DS_TDLS_OPER);
	cmd_size = wlan_le16_to_cpu(cmdbuf.cmd.size);
	end = (const t_u8 *)&cmdbuf.cmd + cmd_size;
	if (end <= pos || end > cmdbuf.raw + sizeof(cmdbuf.raw)) {
		harness_error(scenario, "command size out of the buffer");
		goto out;
	}
	tlv = find_he_op_tlv(pos, end);
	if (!tlv) {
		harness_error(scenario, "no HE operation TLV in the command");
		goto out;
	}
	tlv_len = le16_at(tlv + 2);
	expect_long(kind, scenario, tlv_len, kept,
		    "HE operation TLV length");
	expect_long("keep", scenario,
		    !__builtin_memcmp(tlv + TLV_HDR_LEN, elem + ELEMENT_HDR_LEN,
				      kept),
		    1, "HE operation TLV holds the first bytes of the body");
	next = tlv + TLV_HDR_LEN + kept;
	expect_long(kind, scenario,
		    next + TLV_HDR_LEN <= end &&
			    le16_at(next) == TLV_TYPE_TDLS_IDLE_TIMEOUT,
		    1, "idle timeout TLV right behind the bytes the TLV holds");
out:
	free(frame);
	free(before);
}

static int ran;

static void run(const char *only, int body)
{
	char name[32];

	snprintf(name, sizeof(name), "he-op-%d", body);
	if (only && strcmp(only, name))
		return;
	if (body < 1 || body > MAX_BODY) {
		harness_error(name, "body length out of the builder's range");
		return;
	}
	he_op(name, body);
	ran++;
}

int main(int argc, char **argv)
{
	const char *only = argc > 1 ? argv[1] : NULL;
	static const int bodies[] = {6, 16, 17, 30};
	unsigned int i;

	adapter.callbacks.moal_memcpy_ext = t_memcpy_ext;
	adapter.callbacks.moal_memcmp = t_memcmp;
	adapter.callbacks.moal_unaligned_access.moal_write_u16 = t_write_u16;
	priv.adapter = &adapter;

	if (!only) {
		expect_long("keep", "layout",
			    (long)(sizeof(IEEEtypes_HeOp_t) -
				   sizeof(IEEEtypes_Header_t)),
			    HE_OP_BODY, "body length of IEEEtypes_HeOp_t");
		expect_long("keep", "layout",
			    (long)(sizeof(MrvlIEtypes_He_Op_t) -
				   sizeof(MrvlIEtypesHeader_t)),
			    HE_OP_BODY, "body length of MrvlIEtypes_He_Op_t");
	}
	for (i = 0; i < sizeof(bodies) / sizeof(bodies[0]); i++)
		run(only, bodies[i]);
	if (!ran) {
		printf("tdls-he-op host test: no scenario named %s\n",
		       only ? only : "(none)");
		return 2;
	}

	printf("tdls-he-op host test: %d scenario(s), %d failure(s), %d harness error(s), %d change check(s), %d keep check(s)\n",
	       ran, failures, harness_errors, change_checks, keep_checks);
	return failures || harness_errors ? 1 : 0;
}
