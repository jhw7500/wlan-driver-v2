/* Host regression test for the antcfg physical-only contract (issue #133).
 *
 * Links the production RF_ANTENNA command-response handler and checks that a
 * response - SET or GET - leaves the advertised-NSS intent (user_htstream)
 * alone.  MLAN_OID_ANT_NSS_CFG (antcfgnss) is the only runtime input for that
 * intent (issue #41).  Expected values are literals, not derived from the
 * implementation under test.
 *
 * [change] checks fail on the pre-#133 handler, which rewrote the intent
 * nibbles from the antenna mask bit counts on a SET response.  [keep] checks
 * hold on both and guard behaviour that must not move.
 */
#include <stdio.h>
#include <string.h>

#include "mlan.h"
#include "mlan_util.h"
#include "mlan_join.h"
#include "mlan_fw.h"
#include "mlan_main.h"

#define ZERO(object) __builtin_memset(&(object), 0, sizeof(object))

static int failures;
static int change_checks;
static int keep_checks;

static void expect_hex(const char *kind, t_u32 actual, t_u32 expected,
		       const char *name)
{
	if (kind[0] == 'c')
		change_checks++;
	else
		keep_checks++;
	if (actual == expected) {
		printf("PASS rf-antenna [%s]: %s = 0x%04X\n", kind, name,
		       actual);
	} else {
		printf("FAIL rf-antenna [%s]: %s = 0x%04X, expected 0x%04X\n",
		       kind, name, actual, expected);
		failures++;
	}
}

static void respond(mlan_private *priv, t_u16 action_tx, t_u16 tx_mode,
		    t_u16 action_rx, t_u16 rx_mode, mlan_ioctl_req *ioctl)
{
	HostCmd_DS_COMMAND resp;

	ZERO(resp);
	resp.params.antenna.action_tx = wlan_cpu_to_le16(action_tx);
	resp.params.antenna.tx_antenna_mode = wlan_cpu_to_le16(tx_mode);
	resp.params.antenna.action_rx = wlan_cpu_to_le16(action_rx);
	resp.params.antenna.rx_antenna_mode = wlan_cpu_to_le16(rx_mode);
	wlan_ret_802_11_rf_antenna(priv, &resp, ioctl);
}

static void expect_intent_kept(mlan_private *priv, t_u16 intent,
			       t_u16 action_tx, t_u16 tx_mode,
			       t_u16 action_rx, t_u16 rx_mode,
			       const char *kind, const char *name)
{
	priv->adapter->user_htstream = intent;
	respond(priv, action_tx, tx_mode, action_rx, rx_mode, MNULL);
	expect_hex(kind, priv->adapter->user_htstream, intent, name);
}

static void test_set_responses(mlan_private *priv)
{
	expect_intent_kept(priv, 0x1111, HostCmd_ACT_SET_TX, 0x0303,
			   HostCmd_ACT_SET_RX, 0x0303, "change",
			   "SET 0x303/0x303 keeps antcfgnss 0x1111");
	expect_intent_kept(priv, 0x2121, HostCmd_ACT_SET_TX, 0x0303,
			   HostCmd_ACT_SET_RX, 0x0303, "change",
			   "SET 0x303/0x303 keeps antcfgnss 0x2121");
	expect_intent_kept(priv, 0x2121, HostCmd_ACT_SET_TX, 0x0101,
			   HostCmd_ACT_SET_RX, 0x0101, "change",
			   "SET 0x101/0x101 keeps antcfgnss 0x2121");
	expect_intent_kept(priv, 0x2222, HostCmd_ACT_SET_TX, 0x0101,
			   HostCmd_ACT_GET_RX, 0x0303, "change",
			   "Tx-only SET 0x101 keeps intent 0x2222");
	expect_intent_kept(priv, 0x2222, HostCmd_ACT_GET_TX, 0x0303,
			   HostCmd_ACT_SET_RX, 0x0101, "change",
			   "Rx-only SET 0x101 keeps intent 0x2222");
}

static void test_get_response(mlan_private *priv)
{
	expect_intent_kept(priv, 0x2121, HostCmd_ACT_GET_TX, 0x0101,
			   HostCmd_ACT_GET_RX, 0x0101, "keep",
			   "GET 0x101/0x101 keeps intent 0x2121");
}

static void test_ioctl_mirror(mlan_private *priv)
{
	mlan_ioctl_req ioctl;
	mlan_ds_radio_cfg radio;

	ZERO(ioctl);
	ZERO(radio);
	ioctl.pbuf = (t_u8 *)&radio;
	priv->adapter->user_htstream = 0x1111;
	respond(priv, HostCmd_ACT_SET_TX, 0x0303, HostCmd_ACT_SET_RX, 0x0101,
		&ioctl);
	expect_hex("keep", radio.param.ant_cfg.tx_antenna, 0x0303,
		   "SET response reports Tx mask 0x303");
	expect_hex("keep", radio.param.ant_cfg.rx_antenna, 0x0101,
		   "SET response reports Rx mask 0x101");
	expect_hex("change", radio.param.ant_cfg.user_htstream, 0x1111,
		   "SET response reports unchanged intent 0x1111");

	ZERO(radio);
	priv->adapter->user_htstream = 0x2121;
	respond(priv, HostCmd_ACT_GET_TX, 0x0303, HostCmd_ACT_GET_RX, 0x0303,
		&ioctl);
	expect_hex("keep", radio.param.ant_cfg.tx_antenna, 0x0303,
		   "GET response reports Tx mask 0x303");
	expect_hex("keep", radio.param.ant_cfg.user_htstream, 0x2121,
		   "GET response reports intent 0x2121");
}

int main(void)
{
	mlan_adapter adapter;
	mlan_private priv;

	ZERO(adapter);
	ZERO(priv);
	priv.adapter = &adapter;
	adapter.feature_control = FEATURE_CTRL_STREAM_2X2;
	adapter.card_type = CARD_TYPE_9098;

	/* Premise: the 2x2 88W9098 branch that carried the derivation. */
	if (!IS_STREAM_2X2(adapter.feature_control) ||
	    !IS_CARD9098(adapter.card_type)) {
		printf("FAIL rf-antenna: fixture does not select the 2x2 9098 branch\n");
		return 1;
	}
	printf("premise: feature_control=0x%X card_type=0x%X (2x2 9098)\n",
	       (unsigned)adapter.feature_control, (unsigned)adapter.card_type);

	test_set_responses(&priv);
	test_get_response(&priv);
	test_ioctl_mirror(&priv);

	printf("rf-antenna host test: %d change check(s), %d keep check(s), %d failure(s)\n",
	       change_checks, keep_checks, failures);
	return failures ? 1 : 0;
}
