/*
 * A WCN3990 on SNOC brought to "firmware ready" (board/wifi3990.h): the exchange of
 * tmp/wifi3990/wifi3990_skeleton.c, in this tree's idiom -- error strings out (board/
 * panel_s6e3fa9.c), the QMI helpers of sys/board/qmi.h driven as board/wlfw.c drives them
 * (ask(), the handlers, the waits), the regulators of board/regulator.h voted by name.
 *
 * The order, as the skeleton proved it against recording fakes: rails in board order and the
 * XO clock, then the modem's transport (board/mpss.c's hakios_mpss_qrtr(), NULL until the
 * modem link is up) and the WLFW lookup (0x45, version 1, instance 0), indications registered
 * (0x20), host capabilities (0x34), the MSA regions asked for (0x2D) and checked against the
 * board's region before the hypervisor is handed it, MSA ready asked (0x2E), capabilities
 * (0x24, whose board id -- or 0xff when it gives none, board/wlfw.c's fallback -- names the
 * board data), the "MSA ready" indication waited for (0x2B), the board data down in pieces
 * (0x25, board/wlfw.c's send_file chunking), and "firmware ready" (0x21). Rollback is the
 * exact reverse: the MSA memory given back first (when it was assigned, below), transport
 * released, XO off, rails off in reverse, a rail whose vote failed
 * with its address already set (*asked, board/regulator.h) withdrawn first, as it may be in
 * force.
 *
 * Not wired here, honestly: the XO clock and the hypervisor assignment have no call in this
 * tree to make, so they are the weak hooks of board/wifi3990.h, defaulting to "xo not wired"
 * / "hyp assign not wired" / "hyp release not wired" -- until whoever has that mechanism
 * overrides them, on() stops at
 * the XO and rolls the rails back. No SMC and no clock register are written here to invent
 * the difference.
 *
 * The rails are the board's four named supplies (board->wifi.supply[0..3]: vdd-cx-mx, the
 * 1.8 V, the 1.3 V, the 3.3 V channel) at 752, 1800, 1304 and 3312 mV -- the a71 stock's
 * numbers; ath10k asks 800 mV for cx-mx and the discrepancy is not resolved here. An empty
 * supply name (board.h's "not said") refuses before any vote.
 *
 * The message descriptions are ath10k's (tools/mk-wlfw3990.sh, at build time); without them
 * this compiles to the refusal below, board/wlfw.c's pattern.
 */
#include <kern/clock.h>
#include <libkern/libkern.h>
#include <sys/board/input.h>
#include <sys/board/qmi.h>

#include "board.h"
#include "regulator.h"
#include "wifi3990.h"
#include "log.h"
#include "mmio.h"
#include <mach/vm_param.h>
#include <vm/vm_kern.h>
#include <vm/vm_kern_xnu.h>	/* kmem_alloc_contig (board/dwc3.c) */
#include "kernel.h"		/* kvtophys (board/dwc3.c, board/wifi3990_platform.c) */

#if !__has_include("wlfw_wcn3990.h")

const char *
hakios_wifi3990_on(void)
{
	return "the exchange is not built in: ath10k's message descriptions were not there when this kernel was built "
	    "(tools/mk-wlfw3990.sh, then build again)";
}

const char *
hakios_wifi3990_off(void)
{
	return NULL;
}

void
hakios_wifi3990_quiesce(void)
{
}

const char *
hakios_wifi3990_xo_enable(void)
{
	return "xo not wired";
}

void
hakios_wifi3990_xo_disable(void)
{
}

const char *
hakios_wifi3990_hyp_assign(__unused uint64_t address, __unused uint32_t size)
{
	return "hyp assign not wired";
}

const char *
hakios_wifi3990_hyp_release(__unused uint64_t address, __unused uint32_t size)
{
	return "hyp release not wired";
}

const uint8_t *
hakios_wifi3990_bdf(const char *name, uint64_t *size)
{
	return hakios_wifi_file(name, size);
}

#else

#define HAKIOS_QMI_NO_KERNEL_CONNECT
#include "wlfw_wcn3990.h"

#define TIMEOUT_MS	10000	/* a request's answer, and each indication's wait (board/wlfw.c's 10 s) */
#define BDF_TYPE_ELF	0	/* ATH11K_QMI_BDF_TYPE_ELF: ath10k itself leaves bdf_type unset, the same 0 */
#define CLIENT_ID	0x4b4e454cu	/* ath10k qmi.c's ATH10K_QMI_CLIENT_ID */

/* the modem's QRTR (board/mpss.c): NULL until the modem link is up */
extern const struct hakios_qrtr_ops *hakios_mpss_qrtr(void);

/* cx-mx at the a71 stock's 752 mV, not ath10k's 800 (this file's head) */
static const uint32_t rail_mv[4] = { 752, 1800, 1304, 3312 };
static const char *const rail_problem[4] = {
	"vdd-cx-mx could not be switched on", "the 1.8 V rail could not be switched on",
	"the 1.3 V rail could not be switched on", "the 3.3 V rail could not be switched on",
};

/* ---- the hooks, defaulting to not wired (board/lx.c's weak pattern; this file's head) ---------- */

__attribute__((weak)) const char *
hakios_wifi3990_xo_enable(void)
{
	return "xo not wired";
}

__attribute__((weak)) void
hakios_wifi3990_xo_disable(void)
{
}

__attribute__((weak)) const char *
hakios_wifi3990_hyp_assign(__unused uint64_t address, __unused uint32_t size)
{
	return "hyp assign not wired";
}

__attribute__((weak)) const char *
hakios_wifi3990_hyp_release(__unused uint64_t address, __unused uint32_t size)
{
	return "hyp release not wired";
}

__attribute__((weak)) const uint8_t *
hakios_wifi3990_bdf(const char *name, uint64_t *size)
{
	return hakios_wifi_file(name, size);	/* board/wifi.c: a file of fw/ in the small image, in place */
}

/* ---- state -------------------------------------------------------------------------------------- */

static enum { RADIO_OFF, RADIO_ON } radio_state = RADIO_OFF;
static bool leaving, xo_on, handle_open;
static bool hyp_assigned;			/* the MSA memory is handed over, to be given back */
static uint64_t hyp_addr;			/* what was assigned (recorded after it succeeds) */
static uint32_t hyp_size;
static volatile bool server_seen, server_gone, msa_ready_seen, fw_ready_seen;
static const struct hakios_board *radio_board;	/* the board last asked to be turned on */
static uint32_t asked[4];				/* RPMh addresses, board/regulator.h */
static struct qmi_handle handle;

static bool
is_leaving(void)
{
	return __atomic_load_n(&leaving, __ATOMIC_SEQ_CST);
}

/* the rails' names: the board's four supplies (this file's head) */
static const char *
rail_name(const struct hakios_board *board, unsigned index)
{
	return board->wifi.supply[index];
}

/*
 * What a board must say for this radio, checked before anything is touched: a rail that is
 * not named (an empty supply name, board/board.h's "not said") is refused as it stands,
 * not guessed at.
 */
static const char *
radio_validate(const struct hakios_board *board)
{
	if (board == NULL) {
		return "no board is described";
	}
	if (board->wifi.radio_model != 2) {
		return "this board has no WCN3990 on SNOC";
	}
	if (board->wifi.msa_memory == 0 || board->wifi.msa_memory_size == 0) {
		return "no MSA region is described for the WCN3990";
	}
	for (unsigned i = 0; i < 4; i++) {
		if (board->wifi.supply[i][0] == '\0') {
			return "a named Wi-Fi rail is not said";
		}
	}
	if (board->wifi.board_data == NULL || board->wifi.board_data[0] == '\0') {
		return "no board data file is named";
	}
	return NULL;
}

/*
 * The firmware's MSA regions must lie inside the board's region (the skeleton's check, as
 * icnss does it): counted, sized, and whole. Checked before the hypervisor is handed the
 * region, so a region outside never reaches it.
 */
static bool
regions_inside(uint64_t base, uint32_t size, const struct wlfw_memory_region_info_s_v01 *region, uint32_t count)
{
	uint64_t end = base + size;

	if (region == NULL || size == 0 || end < base || count == 0 || count > QMI_WLFW_MAX_MEM_REG_V01) {
		return false;
	}
	for (uint32_t i = 0; i < count; i++) {
		if (region[i].size == 0 || region[i].region_addr < base || region[i].region_addr + region[i].size < region[i].region_addr ||
		    region[i].region_addr + region[i].size > end) {
			return false;
		}
	}
	return true;
}

/* ---- the QMI exchange, board/wlfw.c's shape without its log -------------------------------------- */

static int
radio_new_server(struct qmi_handle *qmi, struct qmi_service *service)
{
	int error = hakios_qmi_connect(qmi->sock, service->node, service->port);

	server_seen = error == 0;
	return error;
}

static void
radio_del_server(__unused struct qmi_handle *qmi, __unused struct qmi_service *service)
{
	server_gone = true;
}

static void
radio_msa_ready(__unused struct qmi_handle *qmi, __unused struct sockaddr_qrtr *sq, __unused struct qmi_txn *txn,
    __unused const void *decoded)
{
	msa_ready_seen = true;
}

static void
radio_fw_ready(__unused struct qmi_handle *qmi, __unused struct sockaddr_qrtr *sq, __unused struct qmi_txn *txn,
    __unused const void *decoded)
{
	fw_ready_seen = true;
}

static const struct qmi_ops radio_ops = { .new_server = radio_new_server, .del_server = radio_del_server };
static const struct qmi_msg_handler radio_handlers[] = {
	{ QMI_INDICATION, QMI_WLFW_MSA_READY_IND_V01, wlfw_msa_ready_ind_msg_v01_ei,
	  sizeof(struct wlfw_msa_ready_ind_msg_v01), radio_msa_ready },
	{ QMI_INDICATION, QMI_WLFW_FW_READY_IND_V01, wlfw_fw_ready_ind_msg_v01_ei,
	  sizeof(struct wlfw_fw_ready_ind_msg_v01), radio_fw_ready },
	{ 0 },
};

/*
 * One request and its reply, board/wlfw.c's ask() reduced to its answer: the reply is preset
 * to failure (a reply without its result is not success, its field zeroed by the caller), and
 * true means the firmware said success. Whoever asks says what refusing it means.
 */
static bool
ask(int message, size_t largest, const struct qmi_elem_info *request_ei, const void *request,
    const struct qmi_elem_info *reply_ei, void *reply)
{
	struct qmi_response_type_v01 *result = reply;
	struct qmi_txn txn;
	int ret;

	result->result = QMI_RESULT_FAILURE_V01;
	result->error = QMI_ERR_MALFORMED_MSG_V01;
	ret = qmi_txn_init(&handle, &txn, reply_ei, reply);
	if (ret >= 0) {
		ret = qmi_send_request(&handle, NULL, &txn, message, largest, request_ei, request);
		if (ret < 0) {
			qmi_txn_cancel(&txn);
		} else {
			ret = hakios_qmi_txn_wait_ms(&txn, TIMEOUT_MS);
		}
	}
	return ret >= 0 && result->result == QMI_RESULT_SUCCESS_V01;
}

static bool
wait_seen(volatile bool *seen, uint32_t unites)
{
	for (uint32_t i = 0; i < unites && !*seen && !server_gone; i++) {
		delay_for_interval(1, NSEC_PER_MSEC);
	}
	return *seen;
}

/*
 * The board data in pieces, board/wlfw.c's send_file chunking (down to "what is left" as the
 * total, one structure reused): the bytes are the provider hook's (board/wifi3990.h), the
 * file stock icnss2's board-id naming (0xff: bdwlan.bin, >=0x100: bdwlan.%03x, else
 * bdwlan.b%02x). NULL: what went wrong.
 */
static const char *
send_board_data(uint32_t board_id)
{
	static struct wlfw_bdf_download_req_msg_v01 request;
	struct wlfw_bdf_download_resp_msg_v01 reply;
	const uint8_t *data;
	const char *want = "bdwlan.bin";
	char name[24];
	uint64_t size = 0;
	uint32_t left;

	if (board_id >= 0x100) {
		snprintf(name, sizeof(name), "bdwlan.%03x", board_id);
		want = name;
	} else if (board_id != 0xff) {
		snprintf(name, sizeof(name), "bdwlan.b%02x", board_id);
		want = name;
	}
	data = hakios_wifi3990_bdf(want, &size);
	/* ponytail: stock has no fallback (a missing variant aborts); ours falls back to the
	 * generic bdwlan.bin because the A71 CAP board_id is unproven yet. Remove the fallback
	 * when the CAP board_id is proven on device. */
	if (data == NULL && board_id != 0xff) {
		data = hakios_wifi3990_bdf("bdwlan.bin", &size);
	}
	if (data == NULL || size < 4 || size > 256 * 1024) {
		return "the board data is not in the small image";
	}
	bzero(&request, sizeof(request));
	for (left = (uint32_t)size; left > 0; request.seg_id++) {
		request.valid = 1;
		request.file_id_valid = 1;
		request.file_id = (enum wlfw_cal_temp_id_enum_v01)board_id;
		request.total_size_valid = 1;
		request.total_size = left;
		request.seg_id_valid = 1;
		request.data_valid = 1;
		request.bdf_type = BDF_TYPE_ELF;
		request.bdf_type_valid = 1;
		request.end_valid = 1;
		request.end = left <= QMI_WLFW_MAX_DATA_SIZE_V01;
		request.data_len = request.end ? left : QMI_WLFW_MAX_DATA_SIZE_V01;
		memcpy(request.data, data, request.data_len);
		bzero(&reply, sizeof(reply));
		if (!ask(QMI_WLFW_BDF_DOWNLOAD_REQ_V01, WLFW_BDF_DOWNLOAD_REQ_MSG_V01_MAX_MSG_LEN,
		    wlfw_bdf_download_req_msg_v01_ei, &request, wlfw_bdf_download_resp_msg_v01_ei, &reply)) {
			return "the board data was refused";
		}
		left -= request.data_len;
		data += request.data_len;
	}
	return NULL;
}

/*
 * The MSA memory given back, once, when it was assigned: first in the rollback, as stock
 * icnss.c's setup-failure path gives it back before its power-off (err_setup_msa:
 * icnss_assign_msa_perm_all(penv, ICNSS_MSA_PERM_HLOS_ALL), then icnss_hw_power_off(penv),
 * then icnss_clear_server(penv)) -- this tree's off is that shape (no message undoes the
 * exchange; the rails falling stops the firmware). Best effort, as board/panel_s6e3fa9.c's
 * rollback drops its clocks ((void)hakios_dsi_clocks_off(), "the original error wins"): a
 * refusal here must not mask the error that brought us back, nor keep the rails on -- it is
 * swallowed, and the state is cleared before the call, never retried.
 */
static void
radio_hyp_release(void)
{
	if (!hyp_assigned) {
		return;
	}
	hyp_assigned = false;
	(void)hakios_wifi3990_hyp_release(hyp_addr, hyp_size);
}

/* the assignment given back, the transport released, the XO off, the rails in reverse -- one way back, used by all */
static void
radio_rollback(void)
{
	radio_hyp_release();
	if (handle_open) {
		qmi_handle_release(&handle);
		handle_open = false;
	}
	if (xo_on) {
		hakios_wifi3990_xo_disable();
		xo_on = false;
	}
	for (unsigned i = 4; i > 0; i--) {
		hakios_regulator_off(rail_name(radio_board, i - 1), &asked[i - 1], is_leaving());
	}
	radio_state = RADIO_OFF;
}

/*
 * The copy engines, read only (the first step past "firmware ready"): what the firmware left
 * in each pipe's ring registers, printed as found. Nothing written: programming rings needs
 * the driver's own descriptor allocation (mainline ath10k_ce_init_pipe, ce.c), which this tree
 * does not have yet -- the readback is the evidence that step will be judged against.
 * CE0 is at the icnss membase (0x18800000, the a71's live.dts icnss reg) plus its offset in
 * ath10k's wcn3990 register map (hw.c: ce0_base_address 0x240000, +0x1000 a pipe; the ring
 * register offsets are wcn3990_ce_regs, hw.c). ponytail: the base is this chip's DT constant,
 * not a board-profile field (board/wifi {} says no membase); add one when a second board
 * describes this radio with a different base.
 */
#define WCN3990_CE_BASE	0x18800000u	/* icnss membase (live.dts) */
#define WCN3990_CE0	0x00240000u	/* hw.c wcn3990_regs.ce0_base_address */

HAKIOS_DEFINE_SAY(!leaving && ml_get_interrupts_enabled())

static void
ce_probe(void)
{
	for (unsigned i = 0; i < 12; i++) {
		uint32_t pipe = WCN3990_CE_BASE + WCN3990_CE0 + i * 0x1000;
		uint64_t src = rd(pipe) | (uint64_t)rd(pipe + 4) << 32;
		uint64_t dst = rd(pipe + 0x0c) | (uint64_t)rd(pipe + 0x10) << 32;

		say("wifi3990: ce%u src %#llx size %#x dst %#llx size %#x\n", i,
		    (unsigned long long)src, rd(pipe + 8),
		    (unsigned long long)dst, rd(pipe + 0x14));
	}
}

/*
 * The first host rings, programmed (the step after ce_probe's readback): host->target CE0
 * (HTC control streams, 16 src entries) and CE3 (WMI, 32 src entries) -- ath10k's
 * host_ce_config_wlan service map for WCN3990 (snoc.c); CE4 is HTT data, later. Entry
 * counts and 2048-byte max are that table's; descriptors are ce_desc_64 (16 bytes: addr64,
 * nbytes, flags, toeplitz) because wcn3990's hw_params has target_64bit=true (core.c).
 * The rings themselves are zeroed and only the ring registers are programmed, in
 * ath10k_ce_init_src_ring's order (ce.c): base lo/hi (hi masked to 5 bits,
 * CE_DESC_ADDR_HI_MASK), size, ctrl1 dmax (sz_max, GENMASK(15,0)) with src byte-swap
 * cleared (GENMASK(17,17)), src watermarks lowmark 0 / highmark nentries (wm regs
 * 0x4c: low GENMASK(31,16), high GENMASK(15,0); ctrl1 at 0x18 -- wcn3990_ce_regs,
 * hw.c). Read/write indices are not touched (mainline only reads them at init).
 * Descriptors stay empty this round: filling one is the HTIF send, next task (and
 * wcn3990's shadow_reg_support/rri_on_ddr index path is decided there, not here).
 *
 * Storage is the tree's device-visible idiom (board/dwc3.c): one physically contiguous
 * page from kmem_alloc_contig, its device address from kvtophys (kernel.h) -- 16*16 +
 * 32*16 bytes fit one page. ponytail: the page is allocated once and never freed
 * (on() may run again; re-init zeroes and reprograms, as mainline's memset does);
 * the VA is used directly, not an uncached mapping -- with only zeroed descriptors
 * there is nothing for the device to read stale yet; add the flush/uncached map
 * when the first descriptor is filled. No page: said, and nothing is programmed
 * (the firmware's rings, read back by ce_probe, are left as found).
 */
#define CE_RING_PAGE	4096	/* CE0 16 + CE3 32 ce_desc_64 fit one page */

static uint8_t *ce_ring_page;	/* the contig page (board/dwc3.c idiom), once */

/* the page's layout after the two src rings (256 + 512): CE2's dst ring, the tx slot, RRI */
#define CE2_DST_OFF	768	/* CE0 src 256 + CE3 src 512 */
#define CE_TX_OFF	1792	/* + CE2 dst 64*16: one 2048-byte payload (src_sz_max) */
#define CE_RRI_OFF	3840	/* + tx slot: 12 u32 DDR read indices (ath10k_ce_alloc_rri) */

static uint8_t *ce_tx_slot;	/* payload slot in the page, set by ce_init_pipes */
static uint32_t *ce_rri;	/* the DDR read-index block in the page */
static uint64_t ce_tx_phys;	/* its device address */
static unsigned ce_wr_index[4];	/* per-pipe src write index (only CE0/CE3 send) */

static void
ce_init_pipes(void)
{
	/* CE0 host->target HTC ctrl, CE3 host->target WMI (host_ce_config_wlan, snoc.c) */
	static const struct { unsigned pipe, nentries; } want[2] = { { 0, 16 }, { 3, 32 } };
	uint64_t base, cursor_phys;
	uint8_t *cursor;
	vm_offset_t page;

	if (ce_ring_page == NULL) {
		page = 0;
		if (kmem_alloc_contig(kernel_map, &page, CE_RING_PAGE, 0, 0, 0,
		    KMA_KOBJECT | KMA_ZERO | KMA_DATA, VM_KERN_MEMORY_IOKIT) != KERN_SUCCESS) {
			say("wifi3990: ce rings: no contig page: not programmed\n");
			return;
		}
		ce_ring_page = (uint8_t *)page;
	}
	base = kvtophys((vm_offset_t)ce_ring_page);
	if (base == 0) {
		say("wifi3990: ce rings: the page has no physical address: not programmed\n");
		return;
	}
	cursor = ce_ring_page;
	cursor_phys = base;
	for (unsigned i = 0; i < 2; i++) {
		uint32_t pipe = WCN3990_CE_BASE + WCN3990_CE0 + want[i].pipe * 0x1000;
		uint32_t ctrl1, wm;

		memset(cursor, 0, want[i].nentries * 16);	/* 16 = sizeof ce_desc_64 */
		wr(pipe + 0x00, (uint32_t)cursor_phys);
		wr(pipe + 0x04, (uint32_t)(cursor_phys >> 32) & 0x1f);
		wr(pipe + 0x08, want[i].nentries);
		ctrl1 = rd(pipe + 0x18);
		ctrl1 = (ctrl1 & ~0xffffu) | 2048;	/* dmax = src_sz_max */
		wr(pipe + 0x18, ctrl1);
		ctrl1 = rd(pipe + 0x18);
		ctrl1 &= ~(1u << 17);	/* src byte-swap: 0, as mainline */
		wr(pipe + 0x18, ctrl1);
		wm = rd(pipe + 0x4c);
		wm &= ~(0xffffu << 16);	/* src lowmark: 0 */
		wr(pipe + 0x4c, wm);
		wm = rd(pipe + 0x4c);
		wm = (wm & ~0xffffu) | want[i].nentries;	/* src highmark */
		wr(pipe + 0x4c, wm);
		say("wifi3990: ce%u srcbase %#llx size %#x ctrl1 %#x wm %#x (ring zeroed, no descriptor yet)\n",
		    want[i].pipe, (unsigned long long)cursor_phys, rd(pipe + 8), rd(pipe + 0x18), rd(pipe + 0x4c));
		cursor += want[i].nentries * 16;
		cursor_phys += want[i].nentries * 16;
	}

	/* CE2: target->host WMI, 64 dst entries (host_ce_config_wlan, snoc.c) --
	 * ath10k_ce_init_dest_ring's order: base lo, base hi (RMW, hi masked 0x1f), size,
	 * ctrl1 dst byte-swap clear (GENMASK(18,18)), dst watermarks at 0x50 low 0 / high n. */
	{
		uint32_t pipe = WCN3990_CE_BASE + WCN3990_CE0 + 2 * 0x1000;
		uint32_t ctrl1, wm;

		memset(cursor, 0, 64 * 16);	/* cursor is at CE2_DST_OFF after the src loop */
		wr(pipe + 0x0c, (uint32_t)cursor_phys);
		ctrl1 = rd(pipe + 0x10);
		ctrl1 = (ctrl1 & ~0x1fu) | ((uint32_t)(cursor_phys >> 32) & 0x1f);
		wr(pipe + 0x10, ctrl1);
		wr(pipe + 0x14, 64);
		ctrl1 = rd(pipe + 0x18);
		ctrl1 &= ~(1u << 18);	/* dst byte-swap: 0, as mainline */
		wr(pipe + 0x18, ctrl1);
		wm = rd(pipe + 0x50);
		wm &= ~(0xffffu << 16);	/* dst lowmark: 0 */
		wr(pipe + 0x50, wm);
		wm = rd(pipe + 0x50);
		wm = (wm & ~0xffffu) | 64;	/* dst highmark */
		wr(pipe + 0x50, wm);
		say("wifi3990: ce2 dstbase %#llx size %#x ctrl1 %#x wm %#x (ring zeroed)\n",
		    (unsigned long long)cursor_phys, rd(pipe + 0x14), rd(pipe + 0x18), rd(pipe + 0x50));
	}

	/* The DDR read-index block (ath10k_ce_alloc_rri, ce.c): wcn3990's rri_on_ddr holds
	 * each pipe's src read index in DDR (low half) where the send path polls it; the
	 * block's address goes to ce_rri_low/high (membase + 0x24c004/0x24c008) and the ctrl1
	 * upd bit (0x80000, wcn3990_ctrl1_upd) is set per programmed pipe. CE2's dst read
	 * index is not DIS_INTR, so it stays the MMIO current_drri register (0x48). */
	memset(ce_ring_page + CE_RRI_OFF, 0, 12 * 4);
	ce_tx_slot = ce_ring_page + CE_TX_OFF;
	ce_tx_phys = kvtophys((vm_offset_t)ce_tx_slot);
	ce_rri = (uint32_t *)(ce_ring_page + CE_RRI_OFF);
	ce_wr_index[0] = ce_wr_index[3] = 0;
	wr(WCN3990_CE_BASE + 0x0024c004, (uint32_t)kvtophys((vm_offset_t)ce_rri));
	wr(WCN3990_CE_BASE + 0x0024c008, (uint32_t)(kvtophys((vm_offset_t)ce_rri) >> 32) & 0x1f);
	for (unsigned i = 0; i < 3; i++) {
		static const unsigned programmed[3] = { 0, 2, 3 };
		uint32_t pipe = WCN3990_CE_BASE + WCN3990_CE0 + programmed[i] * 0x1000;
		uint32_t ctrl1 = rd(pipe + 0x18);

		wr(pipe + 0x18, ctrl1 | (1u << 19));	/* ctrl1 upd: use the DDR read index */
	}
	say("wifi3990: ce rri %#llx (ddr read indices; upd on ce0 ce2 ce3)\n",
	    (unsigned long long)kvtophys((vm_offset_t)ce_rri));
	say("wifi3990: htif: armed ce0 ce3 (no send yet)\n");
}


/*
 * One host->target send, ready for the caller that does not exist yet (the WMI-ready
 * command, next stage -- nothing here is called this round; the unused attribute is
 * the tree's silence for not-yet-called code, board/mmio.h's rd/wr pattern). The shape
 * is _ath10k_ce_send_nolock_64's (ce.c) with flags 0: the payload is copied into the
 * page's tx slot (ath10k sends a pinned buffer's own address; ours must live where the
 * device can read it), the descriptor at the pipe's write index is filled ce_desc_64-
 * wise -- addr lo word, addr hi word masked to 5 bits with the gather bit (31) clear,
 * nbytes in the lo half of the third word with flags (transfer-id meta) 0 in the hi
 * half, toeplitz word 0 -- both cache lines are flushed to the point of coherence
 * (kernel.h's FlushPoC_DcacheRegion; the wicering round's deferred flush lands here),
 * and the doorbell is the shadow write index: wcn3990's shadow_reg_support puts the
 * new src write index at membase + 0x32000 (CE0) / + 0x3200c (CE3)
 * (shadow_sr_wr_ind_addr, ce.c; snoc write32 is membase-relative). Space is judged
 * against the pipe's DDR read index, mainline's rri_on_ddr poll source.
 */
static __attribute__((unused)) const char *
htif_send(unsigned pipe_id, const void *buf, unsigned length)
{
	static const struct { unsigned pipe, nentries, shadow_off; } src[2] = {
		{ 0, 16, 0x32000 }, { 3, 32, 0x3200c },
	};
	const struct { unsigned pipe, nentries, shadow_off; } *s = NULL;
	uint8_t *ring;
	uint32_t *desc;
	unsigned mask, idx, next;

	if (ce_ring_page == NULL || ce_tx_slot == NULL) {
		return "the CE rings are not programmed";
	}
	for (unsigned i = 0; i < 2; i++) {
		if (src[i].pipe == pipe_id) {
			s = &src[i];
		}
	}
	if (s == NULL) {
		return "not a host-to-target CE pipe";
	}
	if (length == 0 || length > 2048) {	/* src_sz_max, host_ce_config_wlan */
		return "the length is outside the ring's max";
	}
	mask = s->nentries - 1;
	idx = ce_wr_index[pipe_id];
	if (((idx + 1) & mask) == (ce_rri[pipe_id] & mask)) {	/* DDR src read index */
		return "the CE ring is full";
	}
	ring = ce_ring_page + (pipe_id == 0 ? 0 : 256);	/* CE0 ring, then CE3 (ce_init_pipes) */
	memcpy(ce_tx_slot, buf, length);
	desc = (uint32_t *)(ring + idx * 16);	/* 16 = sizeof ce_desc_64 */
	desc[0] = (uint32_t)ce_tx_phys;
	desc[1] = (uint32_t)(ce_tx_phys >> 32) & 0x1f;	/* addr hi; gather bit clear */
	desc[2] = length;	/* nbytes lo16, flags hi16 (transfer 0) */
	desc[3] = 0;	/* toeplitz hash */
	FlushPoC_DcacheRegion((vm_offset_t)ce_tx_slot, length);
	FlushPoC_DcacheRegion((vm_offset_t)desc, 16);
	next = (idx + 1) & mask;
	wr(WCN3990_CE_BASE + s->shadow_off, next);	/* the shadow doorbell */
	ce_wr_index[pipe_id] = next;
	say("wifi3990: htif: ce%u sent %u bytes desc%u shadow-wr %u\n", pipe_id, length, idx, next);
	return NULL;
}

const char *
hakios_wifi3990_on(void)
{
	const struct hakios_board *board = hakios_board();
	const struct hakios_qrtr_ops *transport;
	struct wlfw_ind_register_req_msg_v01 indications;
	struct wlfw_ind_register_resp_msg_v01 indications_reply;
	struct wlfw_host_cap_req_msg_v01 host;
	struct wlfw_host_cap_resp_msg_v01 host_reply;
	struct wlfw_msa_info_req_msg_v01 msa_ask;
	struct wlfw_msa_info_resp_msg_v01 msa;
	struct wlfw_msa_ready_req_msg_v01 ready;
	struct wlfw_msa_ready_resp_msg_v01 ready_reply;
	struct wlfw_cap_req_msg_v01 what = { 0 };
	struct wlfw_cap_resp_msg_v01 target;
	const char *problem;
	uint32_t board_id;
	int ret;

	if (radio_state != RADIO_OFF) {
		return "the WCN3990 is already on";	/* (nothing touched) */
	}
	problem = radio_validate(board);
	if (problem != NULL) {
		return problem;				/* refuse before any vote */
	}
	radio_board = board;
	bzero(asked, sizeof(asked));
	server_seen = server_gone = msa_ready_seen = fw_ready_seen = false;
	xo_on = handle_open = hyp_assigned = false;

	for (unsigned i = 0; i < 4; i++) {
		if (!hakios_regulator_on(rail_name(board, i), rail_mv[i], &asked[i], is_leaving())) {
			if (asked[i] != 0) {	/* set before the send: may be in force */
				hakios_regulator_off(rail_name(board, i), &asked[i], is_leaving());
			}
			radio_rollback();
			return rail_problem[i];
		}
	}
	problem = hakios_wifi3990_xo_enable();
	if (problem != NULL) {
		radio_rollback();
		return problem;
	}
	xo_on = true;

	transport = hakios_mpss_qrtr();
	if (transport == NULL) {
		radio_rollback();
		return "the modem transport is not up";
	}
	ret = hakios_qmi_handle_init_transport(&handle, 8192, &radio_ops, radio_handlers, transport);
	if (ret < 0) {
		radio_rollback();
		return "no handle on the modem transport";
	}
	handle_open = true;
	ret = qmi_add_lookup(&handle, WLFW_SERVICE_ID_V01, WLFW_SERVICE_VERS_V01, 0);
	if (ret < 0 || !wait_seen(&server_seen, 3000)) {
		radio_rollback();
		return "the WLFW service did not appear";
	}

	bzero(&indications, sizeof(indications));
	bzero(&indications_reply, sizeof(indications_reply));
	indications.client_id_valid = 1;
	indications.client_id = CLIENT_ID;
	indications.fw_ready_enable_valid = 1;
	indications.fw_ready_enable = 1;
	indications.msa_ready_enable_valid = 1;
	indications.msa_ready_enable = 1;
	indications.fw_init_done_enable_valid = 1;
	indications.fw_init_done_enable = 1;
	if (!ask(QMI_WLFW_IND_REGISTER_REQ_V01, WLFW_IND_REGISTER_REQ_MSG_V01_MAX_MSG_LEN, wlfw_ind_register_req_msg_v01_ei,
	    &indications, wlfw_ind_register_resp_msg_v01_ei, &indications_reply)) {
		radio_rollback();
		return "the indications could not be registered";
	}

	bzero(&host, sizeof(host));
	bzero(&host_reply, sizeof(host_reply));
	host.bdf_support_valid = 1;
	host.bdf_support = 1;
	host.mem_cfg_mode_valid = 1;
	host.mem_cfg_mode = 0;
	if (!ask(QMI_WLFW_HOST_CAP_REQ_V01, WLFW_HOST_CAP_REQ_MSG_V01_MAX_MSG_LEN, wlfw_host_cap_req_msg_v01_ei, &host,
	    wlfw_host_cap_resp_msg_v01_ei, &host_reply)) {
		radio_rollback();
		return "the host capabilities were refused";
	}

	bzero(&msa_ask, sizeof(msa_ask));
	bzero(&msa, sizeof(msa));
	msa_ask.msa_addr = board->wifi.msa_memory;
	msa_ask.size = board->wifi.msa_memory_size;
	if (!ask(QMI_WLFW_MSA_INFO_REQ_V01, WLFW_MSA_INFO_REQ_MSG_V01_MAX_MSG_LEN, wlfw_msa_info_req_msg_v01_ei, &msa_ask,
	    wlfw_msa_info_resp_msg_v01_ei, &msa)) {
		radio_rollback();
		return "the MSA regions were refused";
	}
	if (!regions_inside(board->wifi.msa_memory, board->wifi.msa_memory_size, msa.mem_region_info, msa.mem_region_info_len)) {
		radio_rollback();
		return "the firmware's MSA regions are outside the board's region";
	}

	problem = hakios_wifi3990_hyp_assign(board->wifi.msa_memory, board->wifi.msa_memory_size);
	if (problem != NULL) {
		radio_rollback();
		return problem;
	}
	/* recorded only now: a failed assignment undoes itself (board/wifi3990_platform.c) and
	 * is never released here; a successful one is released exactly once, by the rollback */
	hyp_addr = board->wifi.msa_memory;
	hyp_size = board->wifi.msa_memory_size;
	hyp_assigned = true;

	bzero(&ready, sizeof(ready));
	bzero(&ready_reply, sizeof(ready_reply));
	if (!ask(QMI_WLFW_MSA_READY_REQ_V01, WLFW_MSA_READY_REQ_MSG_V01_MAX_MSG_LEN, wlfw_msa_ready_req_msg_v01_ei, &ready,
	    wlfw_msa_ready_resp_msg_v01_ei, &ready_reply)) {
		radio_rollback();
		return "MSA ready was refused";
	}

	bzero(&target, sizeof(target));
	if (!ask(QMI_WLFW_CAP_REQ_V01, WLFW_CAP_REQ_MSG_V01_MAX_MSG_LEN, wlfw_cap_req_msg_v01_ei, &what,
	    wlfw_cap_resp_msg_v01_ei, &target)) {
		radio_rollback();
		return "the capabilities were refused";
	}
	board_id = target.board_info_valid ? target.board_info.board_id : 0xff;	/* board/wlfw.c's fallback */

	if (!wait_seen(&msa_ready_seen, TIMEOUT_MS)) {
		radio_rollback();
		return "no MSA ready indication";
	}
	problem = send_board_data(board_id);
	if (problem != NULL) {
		radio_rollback();
		return problem;
	}
	if (!wait_seen(&fw_ready_seen, TIMEOUT_MS)) {
		radio_rollback();
		return "no firmware ready indication";
	}
	ce_probe();	/* read-only: what the firmware left in the CE rings */
	ce_init_pipes();	/* then ours: CE0/CE3 rings zeroed + programmed, descriptors empty (next: HTIF) */
	radio_state = RADIO_ON;
	return NULL;
}

const char *
hakios_wifi3990_off(void)
{
	if (radio_state == RADIO_OFF) {
		return NULL;	/* (idempotent: nothing touched) */
	}
	radio_rollback();
	return NULL;
}

void
hakios_wifi3990_quiesce(void)
{
	__atomic_store_n(&leaving, true, __ATOMIC_SEQ_CST);
	if (radio_state == RADIO_OFF) {
		return;
	}
	/* no send, no wait, no transport release and no hyp release here (board/wifi3990.h):
	 * the XO off and the rails withdrawn without RPMh's lock. The assignment is left in
	 * place (the run is over, as the transport handle is): hyp_assigned is kept, so no
	 * later off releases it -- off is a state-off no-op here -- and a later on() resets
	 * the flag and assigns afresh */
	if (xo_on) {
		hakios_wifi3990_xo_disable();
		xo_on = false;
	}
	for (unsigned i = 4; i > 0; i--) {
		hakios_regulator_off(rail_name(radio_board, i - 1), &asked[i - 1], true);
	}
	radio_state = RADIO_OFF;
}

#endif
