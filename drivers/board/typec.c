/*
 * The USB Type-C controller: the typec peripheral of a PM6150 ("qcom,typec", registers 0x1500),
 * read once at typec=1 for the CC and power state it reports. Identification and decode only:
 * nothing is written (no power-role command, no orientation mux -- ponytail: the DWC3 lane flip
 * needs the orientation out of this peripheral later, and a PD contract needs the pdphy block
 * beside it; both deferred until a driver takes the port over).
 *
 * Where it is: stock's device tree (stock-dtb.dts:4147-4151) has qcom,typec@1500 under
 * qcom,pm6150@0 -- slave 0, registers 0x1500, so the peripheral is 0 << 8 | 0x15 = 0x015 -- with
 * eight interrupts (or/rid detect, vpd detect, cc state change, vconn over-current, vbus change,
 * attach/detach, legacy cable, try-source/sink detect: stock-dtb.dts:4149-4150). The PD-PHY block
 * beside it (qcom,usb-pdphy@1700, stock-dtb.dts:4176) is not read here.
 *
 * No mainline driver matches the stock compatible: Linux's qcom_pmic_typec matches only
 * qcom,pm8150b-typec and qcom,pmi632-typec (drivers/usb/typec/tcpm/qcom/qcom_pmic_typec.c:167-170;
 * Documentation/devicetree/bindings/usb/qcom,pmic-typec.yaml:16-20). The PM8150B's controller is
 * the same peripheral at the same registers (typec@1500, arch/arm64/boot/dts/qcom/pm8150b.dtsi:61),
 * so the register map below is that driver's (qcom_pmic_typec_port.c), read-only:
 *   TYPE 0x04 / SUBTYPE 0x05 / REVISION1 0x00, the generic peripheral header (board/torch.c:200-202);
 *     the expected type/subtype values are UNKNOWN (no on-disk source reads them for this
 *     peripheral: mainline never does), so they are printed, not gated on
 *   SNK_STATUS 0x06 (:24): the sink's Rp: bit 3 Rp-def, bit 2 1.5 A, bit 1 3 A, bit 0 short
 *   SRC_STATUS 0x08 (:35): the source's detects: bit 3 Rd open, bit 2 Rd with Ra/Vconn,
 *     bit 1 Ra open, bit 0 audio Ra/Ra
 *   STATE_MACHINE_STATUS 0x09 (:44) bit 5 attach/detach; SM_STATUS 0x0A (:47) bit 5 vbus at
 *     vsafe5v, bit 6 vsafe0v
 *   MISC_STATUS 0x0B (:52): bit 7 water detection, bit 6 sink/source mode, bit 5 vbus detected,
 *     bit 4 vbus error, bit 1 CC orientation (set: the active CC is CC2, :219,:438-441), bit 0 attached
 *   LEGACY_CABLE_STATUS 0x0D (:61), U_USB_STATUS 0x0F (:65): printed raw
 *   MODE_CFG 0x44 (:80): bits 2:0 the power-role command (bit 2 source only, bit 1 sink only,
 *     bit 0 disabled), read back and printed with its decoded word
 * The CC names and the active-pin assignment follow its get_cc (:375-447).
 *
 * Nothing here is done unless a boot-arg asks for it, as with the other PMIC drivers:
 *
 *   typec=1   a look, reading only: the arbiter's channel, the peripheral's type/subtype/
 *             revision, the status registers above, and the CC state they decode to
 */
#include <kern/clock.h>
#include <libkern/libkern.h>
#include <mach/mach_types.h>
#include <machine/machine_routines.h>
#include <pexpert/pexpert.h>
#include <sys/board/input.h>	/* hakios_spmi_lock(): one transfer at a time with the other drivers of PMICs */

#include "kernel.h"
#include "board.h"
#include "log.h"

HAKIOS_DEFINE_SAY(ml_get_interrupts_enabled())

#include "mmio.h"
#include "spmi.h"
#include "typec.h"

#define TYPEC_REVISION1		0x00
#define TYPEC_TYPE		0x04	/* expected value UNKNOWN (see the header) */
#define TYPEC_SUBTYPE		0x05	/* expected value UNKNOWN (see the header) */
#define TYPEC_SNK_STATUS	0x06
#define  SNK_RP_SHORT		0x01
#define  SNK_RP_3P0		0x02
#define  SNK_RP_1P5		0x04
#define  SNK_RP_STD		0x08
#define TYPEC_SRC_STATUS	0x08
#define  SRC_RD_OPEN		0x08
#define  SRC_RD_RA_VCONN	0x04
#define  SRC_RA_OPEN		0x02
#define  SRC_AUDIO_RA_RA	0x01
#define TYPEC_SM_STATE		0x09
#define  SM_ATTACH_DETACH	0x20
#define TYPEC_SM_STATUS		0x0a
#define  SM_VBUS_VSAFE5V	0x20
#define  SM_VBUS_VSAFE0V	0x40
#define TYPEC_MISC_STATUS	0x0b
#define  MISC_WATER		0x80
#define  MISC_SNK_SRC_MODE	0x40	/* set: the port is in source mode (mainline's name for the bit) */
#define  MISC_VBUS_DETECT	0x20
#define  MISC_VBUS_ERROR	0x10
#define  MISC_CC_ORIENTATION	0x02	/* set: the active CC is CC2 */
#define  MISC_CC_ATTACHED	0x01
#define TYPEC_LEGACY_STATUS	0x0d
#define TYPEC_U_USB_STATUS	0x0f
#define TYPEC_MODE_CFG		0x44
#define  MODE_CMD_DISABLE	0x01
#define  MODE_CMD_SNK_ONLY	0x02
#define  MODE_CMD_SRC_ONLY	0x04

/* the CC states, named as qcom_pmic_typec_port.c names them (:187-194), plus the shorted sink */
enum { CC_OPEN, CC_RA, CC_RD, CC_RP_DEF, CC_RP_1_5, CC_RP_3_0, CC_RP_SHORT };
static const char * const cc_names[] = { "open", "ra", "rd", "rp-def", "rp-1.5", "rp-3.0", "rp-short" };

/* the last probe sample (typec.h): cc is a cc_names[] index, orient/vbus follow
 * the header. ponytail: single sample at typec=1 boot, never re-read. */
int g_typec_cc = -1;
int g_typec_orient = -1;
int g_typec_vbus = -1;

static struct hakios_spmi arb;
static uint32_t channel;
static uint32_t level;

/* One read, asked again after a dropped transfer (board/vibrator.c's spmi_read). */
static const char *
typec_read(uint8_t reg, uint8_t *bytes, uint32_t n)
{
	const char *problem = NULL;

	for (int tries = 0; tries < 3; tries++) {
		hakios_spmi_lock();
		problem = hakios_spmi_read(hakios_spmi_observer(&arb, channel), reg, bytes, n);
		hakios_spmi_unlock();
		if (problem == NULL || strcmp(problem, SPMI_SAYS_DROPPED) != 0) {
			break;
		}
	}
	return problem;
}

static bool
get(uint8_t reg, uint8_t *value)
{
	const char *problem = typec_read(reg, value, 1);

	if (problem != NULL) {
		say("typec: reading 0x%02x: %s\n", reg, problem);
		return false;
	}
	return true;
}

/* The channel of the typec block: the first, unless a later one is this system's (as rtc.c chooses). */
static bool
find_channel(uint16_t id)
{
	bool found = false;

	for (uint32_t n = 0; n < arb.channels; n++) {
		uint32_t map = hakios_spmi_channel_map(&arb, n), owner;

		if (map == 0 || SPMI_ID_OF(map) != id) {
			continue;
		}
		owner = hakios_spmi_channel_owner(&arb, n);
		say("typec: channel %u is the typec controller (%#x); written by system %u%s\n", n, map, owner,
		    owner == arb.system ? ", which is us" : "");
		if (!found || owner == arb.system) {
			found = true;
			channel = n;
		}
	}
	return found;
}

/*
 * The CC state the status registers decode to, as qcom_pmic_typec_port.c's get_cc does
 * (:392-441): nothing attached is open/open; in source mode the SRC_STATUS detects name the
 * active pin's termination, in sink mode the SNK_STATUS Rp; MISC_STATUS's orientation bit
 * says which pin is the active one (set: CC2). The token line after it is that decode in
 * one line: cc is the active pin's termination, orient the raw MISC_STATUS bit 1,
 * vbus MISC_STATUS bit 5, role MISC_STATUS bit 6 (set: source). Unsourced bits
 * (legacy, u-usb, type/subtype) stay rawhex in the dump above.
 */
static void
show_cc(uint8_t misc, uint8_t snk, uint8_t src)
{
	int cc1 = CC_OPEN, cc2 = CC_OPEN, term = CC_OPEN;
	bool attached = (misc & MISC_CC_ATTACHED) != 0;
	bool on_cc2 = (misc & MISC_CC_ORIENTATION) != 0;

	if (attached) {
		int active = CC_OPEN, other = CC_OPEN;

		if (misc & MISC_SNK_SRC_MODE) {
			switch (src & 0x1f) {
			case SRC_AUDIO_RA_RA:
				active = CC_RA;
				other = CC_RA;
				break;
			case SRC_RD_RA_VCONN:
				active = CC_RD;
				other = CC_RA;
				break;
			default:	/* SRC_RD_OPEN, and what mainline warns on alike */
				active = CC_RD;
				break;
			}
		} else if (snk & SNK_RP_3P0) {
			active = CC_RP_3_0;
		} else if (snk & SNK_RP_1P5) {
			active = CC_RP_1_5;
		} else if (snk & SNK_RP_STD) {
			active = CC_RP_DEF;
		} else if (snk & SNK_RP_SHORT) {
			active = CC_RP_SHORT;
		} else {
			active = CC_RP_DEF;	/* mainline's default (:434-436) */
		}
		term = active;
		if (on_cc2) {
			cc2 = active;
			cc1 = other;
		} else {
			cc1 = active;
			cc2 = other;
		}
	}
	g_typec_cc = term;
	g_typec_orient = attached ? (on_cc2 ? 1 : 0) : -1;
	g_typec_vbus = (misc & MISC_VBUS_DETECT) ? 1 : 0;
	say("typec: cc1 %s, cc2 %s (%s, %s active, %s mode, vbus %s%s)\n",
	    cc_names[cc1], cc_names[cc2], attached ? "attached" : "not attached",
	    on_cc2 ? "cc2" : "cc1", (misc & MISC_SNK_SRC_MODE) ? "source" : "sink",
	    (misc & MISC_VBUS_DETECT) ? "present" : "absent",
	    (misc & MISC_VBUS_ERROR) ? ", vbus error" : "");
	say("typec: cc %s orient %u vbus %s role %s\n", cc_names[term], on_cc2 ? 1u : 0u,
	    (misc & MISC_VBUS_DETECT) ? "on" : "off",
	    (misc & MISC_SNK_SRC_MODE) ? "src" : "snk");
}

int
hakios_typec_orientation(void)
{
	return g_typec_orient;
}

int
hakios_typec_vbus_present(void)
{
	return g_typec_vbus;
}

void
hakios_typec_init(void)
{
	const struct hakios_board *board = hakios_board();
	uint8_t id[2] = { 0, 0 }, revision = 0, snk = 0, src = 0, sm_state = 0, sm = 0;
	uint8_t misc = 0, legacy = 0, uusb = 0, mode = 0;
	uint16_t peripheral;

	if (!PE_parse_boot_argn("typec", &level, sizeof(level)) || level == 0) {
		return;
	}
	if (!hakios_board_has(HAKIOS_HAS_TYPEC_PM6150)) {
		/* every address below is one phone's: not on a board that does not say it is wired the same */
		say("typec: disabled: this board's board.dts lists no \"typec-pm6150\"\n");
		return;
	}
	if (board == NULL || board->spmi.core == 0 || board->spmi.channels == 0) {
		say("typec: disabled: the SoC file's spmi { } does not say where the arbiter and its channels are\n");
		return;
	}
	if (board->typec.peripheral == 0) {
		say("typec: disabled: the board file does not say which peripheral of the PMIC the typec controller is (typec { })\n");
		return;
	}
	peripheral = board->typec.peripheral;
	say("typec: level %u: a look, reading only\n", level);
	if (!hakios_spmi_map(&arb)) {
		say("typec: PMIC arbiter version %#x, not 5, 7 or 8: nothing done\n", arb.version);
		return;
	}
	if (!find_channel(peripheral)) {
		say("typec: no channel of the arbiter is the typec controller (slave %u, registers %#x)\n",
		    peripheral >> 8, (uint32_t)(peripheral & 0xff) << 8);
		return;
	}
	if (typec_read(TYPEC_TYPE, id, 2) == NULL) {
		(void)typec_read(TYPEC_REVISION1, &revision, 1);
		say("typec: the controller says type %#x, subtype %#x, revision %#x (expected type/subtype UNKNOWN: no on-disk source reads them for this peripheral)\n",
		    id[0], id[1], revision);
	}
	(void)get(TYPEC_SNK_STATUS, &snk);
	(void)get(TYPEC_SRC_STATUS, &src);
	(void)get(TYPEC_SM_STATE, &sm_state);
	(void)get(TYPEC_SM_STATUS, &sm);
	(void)get(TYPEC_MISC_STATUS, &misc);
	(void)get(TYPEC_LEGACY_STATUS, &legacy);
	(void)get(TYPEC_U_USB_STATUS, &uusb);
	(void)get(TYPEC_MODE_CFG, &mode);
	say("typec: snk %#x, src %#x, sm-state %#x%s, sm %#x%s%s, misc %#x%s%s%s, legacy %#x, u-usb %#x, mode-cfg %#x (%s)\n",
	    snk, src, sm_state, (sm_state & SM_ATTACH_DETACH) ? " (attach/detach)" : "",
	    sm, (sm & SM_VBUS_VSAFE5V) ? " vsafe5v" : "", (sm & SM_VBUS_VSAFE0V) ? " vsafe0v" : "",
	    misc, (misc & MISC_WATER) ? " water" : "", (misc & MISC_VBUS_DETECT) ? " vbus" : "",
	    (misc & MISC_VBUS_ERROR) ? " vbus-error" : "", legacy, uusb, mode,
	    (mode & MODE_CMD_SRC_ONLY) ? "source only" : (mode & MODE_CMD_SNK_ONLY) ? "sink only" :
	    (mode & MODE_CMD_DISABLE) ? "disabled" : "no role commanded");
	show_cc(misc, snk, src);
	say("typec: done\n");
}
