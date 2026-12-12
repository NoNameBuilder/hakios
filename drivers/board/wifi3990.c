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
 * The XO clock and the hypervisor assignment are wired in board/wifi3990_platform.c (the
 * strong hooks of board/wifi3990.h: the rfclka1 RPMh vote, the MSA SCM assignment). Past
 * "firmware ready" the CE rings are programmed and rx buffers posted (ce_init_pipes), and
 * the HTC/WMI exchange runs poll-only (htc_wmi_exchange): no IRQ is registered here.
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
#include <sys/random.h>
#include <miscfs/devfs/devfs.h>
#include <sys/board/net.h>
#include <sys/conf.h>
#include <sys/kpi_mbuf.h>
#include <sys/uio.h>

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

static void wifi_ce_irq_down(void);	/* CE IRQ detach (defined with the ifnet link) */

/* the assignment given back, the transport released, the XO off, the rails in reverse -- one way back, used by all */
static void
radio_rollback(void)
{
	wifi_ce_irq_down();	/* CE lines before the firmware goes away */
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
static unsigned ce_wr_index[5];	/* per-pipe src write index (only CE0/CE3/CE4 send) */
static uint8_t *ce4_ring;	/* CE4 src ring on page2, set by ce_init_pipes */

/* page2: CE1's dst ring (512*16) plus the rx buffers posted on CE1/CE2 (snoc.c: a dst
 * pipe's buf_sz is its src_sz_max, 2048 here). ponytail: 16 posted buffers a pipe, not
 * the ringful mainline posts (ath10k_snoc_rx_post_pipe); consumed slots are re-posted
 * one-for-one (ce_rx_post), so in flight never exceeds 16 -- raise CE_RX_POST when the
 * HTT data plane (CE1) needs depth. */
#define CE_RX_POST	16
#define CE_RX_SZ	2048
#define CE1_DST_OFF	0
#define CE1_RX_OFF	8192	/* + CE1 dst ring */
#define CE2_RX_OFF	(CE1_RX_OFF + CE_RX_POST * CE_RX_SZ)
/* page2 was exactly full at the CE2 pool end; CE4's src ring (2048*16,
 * host_ce_config_wlan CE4 src_nentries, sz_max 256) extends the one allocation. */
#define CE4_RING_OFF	(CE2_RX_OFF + CE_RX_POST * CE_RX_SZ)
#define CE_RX_PAGE	(CE4_RING_OFF + 2048 * 16)

static uint8_t *ce_rx_page;	/* page2, allocated once like page1 */

struct ce_dst {
	unsigned pipe, nentries;
	uint32_t *ring;		/* ce_desc_64 array */
	uint8_t *bufs;		/* CE_RX_POST buffers of CE_RX_SZ */
	unsigned wr, sw;	/* HW dst write index (posted) / read index (consumed) */
	unsigned posted, taken;	/* pool counters: slot = counter % CE_RX_POST */
};
static struct ce_dst ce_dst[2];	/* CE1 (HTT+HTC rx), then CE2 (HTC ctrl + WMI rx) */

static uint32_t
ce_pipe_base(unsigned pipe)
{
	return WCN3990_CE_BASE + WCN3990_CE0 + pipe * 0x1000;
}

/* __ath10k_ce_rx_post_buf_64 (ce.c): desc addr = buffer PA & CE_DESC_ADDR_MASK
 * (GENMASK(34,0), so the hi word keeps 3 bits), nbytes 0, then the MMIO dst write
 * index (pipe + 0x40, dst_wr_index_addr) advances. No shadow register on the dst side
 * in ce.c (the shadow map in snoc.c is the QMI cfg handed to the firmware). */
static unsigned
ce_rx_post(struct ce_dst *d)
{
	unsigned n = 0;

	while (d->posted - d->taken < CE_RX_POST && ((d->wr + 1) & (d->nentries - 1)) != d->sw) {
		uint32_t *desc = d->ring + d->wr * 4;	/* *16 bytes */
		uint8_t *buf = d->bufs + (d->posted % CE_RX_POST) * CE_RX_SZ;
		uint64_t phys = kvtophys((vm_offset_t)buf);

		if (phys == 0) {
			break;
		}
		desc[0] = (uint32_t)phys;
		desc[1] = (uint32_t)(phys >> 32) & 0x7;
		desc[2] = 0;
		desc[3] = 0;
		FlushPoC_DcacheRegion((vm_offset_t)desc, 16);
		d->wr = (d->wr + 1) & (d->nentries - 1);
		wr(ce_pipe_base(d->pipe) + 0x40, d->wr);
		d->posted++;
		n++;
	}
	return n;
}

/* _ath10k_ce_completed_recv_next_nolock_64 (ce.c): the descriptor at sw_index is
 * complete when its nbytes (word2 lo half) is nonzero -- 0 is the not-yet race guard.
 * Consumed: nbytes cleared, sw_index advances; the caller re-posts the slot. */
static unsigned
ce_rx_next(struct ce_dst *d, const uint8_t **bufp)
{
	uint32_t *desc = d->ring + d->sw * 4;
	unsigned nbytes;

	FlushPoC_DcacheRegion((vm_offset_t)desc, 16);
	nbytes = desc[2] & 0xffffu;
	if (nbytes == 0 || nbytes > CE_RX_SZ) {
		return 0;
	}
	*bufp = d->bufs + (d->taken % CE_RX_POST) * CE_RX_SZ;
	FlushPoC_DcacheRegion((vm_offset_t)*bufp, nbytes);
	desc[2] &= ~0xffffu;
	d->sw = (d->sw + 1) & (d->nentries - 1);
	d->taken++;
	return nbytes;
}

static bool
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
			return false;
		}
		ce_ring_page = (uint8_t *)page;
	}
	base = kvtophys((vm_offset_t)ce_ring_page);
	if (base == 0) {
		say("wifi3990: ce rings: the page has no physical address: not programmed\n");
		return false;
	}
	/* page2 (CE1 ring + CE1/CE2 rx buffers): one contig allocation, dwc3 idiom */
	if (ce_rx_page == NULL) {
		page = 0;
		if (kmem_alloc_contig(kernel_map, &page, CE_RX_PAGE, 0, 0, 0,
		    KMA_KOBJECT | KMA_ZERO | KMA_DATA, VM_KERN_MEMORY_IOKIT) != KERN_SUCCESS) {
			say("wifi3990: ce1: no contig page for the dst ring and rx buffers: not programmed\n");
			return false;
		}
		ce_rx_page = (uint8_t *)page;
	}
	if (kvtophys((vm_offset_t)ce_rx_page) == 0) {
		say("wifi3990: ce1: the rx page has no physical address: not programmed\n");
		return false;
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
	 * ath10k_ce_init_dest_ring's order: memset, adopt the HW read/write indices
	 * (current_drri 0x48 / dst_wr_index 0x40, masked), base lo, base hi (RMW, hi
	 * masked 0x1f), size, ctrl1 dst byte-swap clear (GENMASK(18,18)), dst watermarks
	 * at 0x50 low 0 / high n. Buffers are posted below (ath10k_snoc_rx_post). */
	{
		uint32_t pipe = WCN3990_CE_BASE + WCN3990_CE0 + 2 * 0x1000;
		uint32_t ctrl1, wm;

		memset(cursor, 0, 64 * 16);	/* cursor is at CE2_DST_OFF after the src loop */
		ce_dst[1] = (struct ce_dst){ .pipe = 2, .nentries = 64, .ring = (uint32_t *)cursor,
		    .bufs = ce_rx_page + CE2_RX_OFF, .posted = 0, .taken = 0 };
		ce_dst[1].sw = rd(pipe + 0x48) & 63;
		ce_dst[1].wr = rd(pipe + 0x40) & 63;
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

	/* CE1: target->host HTT + HTC control, 512 dst entries (host_ce_config_wlan,
	 * snoc.c) on page2 -- ath10k_ce_init_dest_ring's order as CE2 above. Its packets
	 * are counted-and-dropped this round (ce1_drain): HTT connects later. */
	{
		uint32_t pipe = WCN3990_CE_BASE + WCN3990_CE0 + 1 * 0x1000;
		uint32_t ctrl1, wm;
		uint64_t phys = kvtophys((vm_offset_t)ce_rx_page);

		memset(ce_rx_page + CE1_DST_OFF, 0, 512 * 16);
		ce_dst[0] = (struct ce_dst){ .pipe = 1, .nentries = 512,
		    .ring = (uint32_t *)(ce_rx_page + CE1_DST_OFF),
		    .bufs = ce_rx_page + CE1_RX_OFF, .posted = 0, .taken = 0 };
		ce_dst[0].sw = rd(pipe + 0x48) & 511;
		ce_dst[0].wr = rd(pipe + 0x40) & 511;
		wr(pipe + 0x0c, (uint32_t)phys);
		ctrl1 = rd(pipe + 0x10);
		ctrl1 = (ctrl1 & ~0x1fu) | ((uint32_t)(phys >> 32) & 0x1f);
		wr(pipe + 0x10, ctrl1);
		wr(pipe + 0x14, 512);
		ctrl1 = rd(pipe + 0x18);
		ctrl1 &= ~(1u << 18);	/* dst byte-swap: 0, as mainline */
		wr(pipe + 0x18, ctrl1);
		wm = rd(pipe + 0x50);
		wm &= ~(0xffffu << 16);	/* dst lowmark: 0 */
		wr(pipe + 0x50, wm);
		wm = rd(pipe + 0x50);
		wm = (wm & ~0xffffu) | 512;	/* dst highmark */
		wr(pipe + 0x50, wm);
		say("wifi3990: ce1 dstbase %#llx size %#x ctrl1 %#x wm %#x (ring zeroed, page2)\n",
		    (unsigned long long)phys, rd(pipe + 0x14), rd(pipe + 0x18), rd(pipe + 0x50));
	}

	/* CE4: host->target HTT, 2048 src entries sz_max 256 DIS_INTR
	 * (host_ce_config_wlan, snoc.c) on page2 -- ath10k_ce_init_src_ring's
	 * order as CE0/CE3 above. HTT rx replies arrive on CE1 (service map:
	 * HTT_DATA_MSG dl_pipe=1), so CE4 has no dst ring. */
	{
		uint32_t pipe = WCN3990_CE_BASE + WCN3990_CE0 + 4 * 0x1000;
		uint32_t ctrl1, wm;
		uint64_t phys = kvtophys((vm_offset_t)(ce_rx_page + CE4_RING_OFF));

		memset(ce_rx_page + CE4_RING_OFF, 0, 2048 * 16);
		ce4_ring = ce_rx_page + CE4_RING_OFF;
		wr(pipe + 0x00, (uint32_t)phys);
		wr(pipe + 0x04, (uint32_t)(phys >> 32) & 0x1f);
		wr(pipe + 0x08, 2048);
		ctrl1 = rd(pipe + 0x18);
		ctrl1 = (ctrl1 & ~0xffffu) | 256;	/* dmax = src_sz_max */
		wr(pipe + 0x18, ctrl1);
		ctrl1 = rd(pipe + 0x18);
		ctrl1 &= ~(1u << 17);	/* src byte-swap: 0, as mainline */
		wr(pipe + 0x18, ctrl1);
		wm = rd(pipe + 0x4c);
		wm &= ~(0xffffu << 16);	/* src lowmark: 0 */
		wr(pipe + 0x4c, wm);
		wm = rd(pipe + 0x4c);
		wm = (wm & ~0xffffu) | 2048;	/* src highmark */
		wr(pipe + 0x4c, wm);
		say("wifi3990: ce4 srcbase %#llx size %#x ctrl1 %#x wm %#x (ring zeroed, page2)\n",
		    (unsigned long long)phys, rd(pipe + 8), rd(pipe + 0x18), rd(pipe + 0x4c));
	}

	/* ath10k_snoc_rx_post (snoc.c), the hif_start step (snoc.c:945): post a buffer
	 * into every free dst slot we have pool for, CE1 and CE2 alike, before the
	 * firmware is asked anything -- the HTC ready message lands in one of these. */
	ce_rx_post(&ce_dst[0]);
	ce_rx_post(&ce_dst[1]);
	say("wifi3990: ce rx posted ce1 %u ce2 %u\n", ce_dst[0].posted, ce_dst[1].posted);

	/* The DDR read-index block (ath10k_ce_alloc_rri, ce.c): wcn3990's rri_on_ddr holds
	 * each pipe's src read index in DDR (low half) where the send path polls it; the
	 * block's address goes to ce_rri_low/high (membase + 0x24c004/0x24c008) and the ctrl1
	 * upd bit (0x80000, wcn3990_ctrl1_upd) is set per programmed pipe. CE2's dst read
	 * index is not DIS_INTR, so it stays the MMIO current_drri register (0x48). */
	memset(ce_ring_page + CE_RRI_OFF, 0, 12 * 4);
	ce_tx_slot = ce_ring_page + CE_TX_OFF;
	ce_tx_phys = kvtophys((vm_offset_t)ce_tx_slot);
	ce_rri = (uint32_t *)(ce_ring_page + CE_RRI_OFF);
	ce_wr_index[0] = ce_wr_index[3] = ce_wr_index[4] = 0;
	wr(WCN3990_CE_BASE + 0x0024c004, (uint32_t)kvtophys((vm_offset_t)ce_rri));
	wr(WCN3990_CE_BASE + 0x0024c008, (uint32_t)(kvtophys((vm_offset_t)ce_rri) >> 32) & 0x1f);
	for (unsigned i = 0; i < 5; i++) {
		static const unsigned programmed[5] = { 0, 1, 2, 3, 4 };
		uint32_t pipe = WCN3990_CE_BASE + WCN3990_CE0 + programmed[i] * 0x1000;
		uint32_t ctrl1 = rd(pipe + 0x18);

		wr(pipe + 0x18, ctrl1 | (1u << 19));	/* ctrl1 upd: use the DDR read index */
	}
	say("wifi3990: ce rri %#llx (ddr read indices; upd on ce0 ce1 ce2 ce3 ce4)\n",
	    (unsigned long long)kvtophys((vm_offset_t)ce_rri));
	say("wifi3990: htif: armed ce0 ce3 ce4\n");
	return ce_dst[0].posted > 0 && ce_dst[1].posted > 0;
}


/*
 * One host->target send, the transport under htc_send_msg below (the HTC/WMI exchange).
 * The shape
 * is _ath10k_ce_send_nolock_64's (ce.c) with flags 0: the payload is copied into the
 * page's tx slot (ath10k sends a pinned buffer's own address; ours must live where the
 * device can read it), the descriptor at the pipe's write index is filled ce_desc_64-
 * wise -- addr lo word, addr hi word masked to 5 bits with the gather bit (31) clear,
 * nbytes in the lo half of the third word with flags (transfer-id meta) 0 in the hi
 * half, toeplitz word 0 -- both cache lines are flushed to the point of coherence
 * (kernel.h's FlushPoC_DcacheRegion; the wicering round's deferred flush lands here),
 * and the doorbell is the shadow write index: wcn3990's shadow_reg_support puts the
 * new src write index at membase + 0x32000 (CE0) / + 0x3200c (CE3) / + 0x32010 (CE4)
 * (shadow_sr_wr_ind_addr, ce.c; snoc write32 is membase-relative). Space is judged
 * against the pipe's DDR read index, mainline's rri_on_ddr poll source.
 */
static const char *
htif_send(unsigned pipe_id, const void *buf, unsigned length)
{
	struct htif_src_tab { unsigned pipe, nentries, shadow_off, maxlen; };
	static const struct htif_src_tab src[3] = {
		{ 0, 16, 0x32000, 2048 }, { 3, 32, 0x3200c, 2048 }, { 4, 2048, 0x32010, 256 },
	};
	const struct htif_src_tab *s = NULL;
	uint8_t *ring;
	uint32_t *desc;
	unsigned mask, idx, next;

	if (ce_ring_page == NULL || ce_tx_slot == NULL) {
		return "the CE rings are not programmed";
	}
	for (unsigned i = 0; i < 3; i++) {
		if (src[i].pipe == pipe_id) {
			s = &src[i];
		}
	}
	if (s == NULL) {
		return "not a host-to-target CE pipe";
	}
	if (pipe_id == 4 && ce4_ring == NULL) {
		return "the CE4 ring is not programmed";
	}
	if (length == 0 || length > s->maxlen) {	/* src_sz_max, host_ce_config_wlan */
		return "the length is outside the ring's max";
	}
	mask = s->nentries - 1;
	idx = ce_wr_index[pipe_id];
	if (((idx + 1) & mask) == (ce_rri[pipe_id] & mask)) {	/* DDR src read index */
		return "the CE ring is full";
	}
	ring = pipe_id == 4 ? ce4_ring : ce_ring_page + (pipe_id == 0 ? 0 : 256);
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

/*
 * The HTC/WMI exchange, poll-only (ath10k core.c's ath10k_core_start order for the
 * NON_BMI firmware; the pktlog connect inside ath10k_htc_start is skipped):
 *   htc_wait_target   -- the target's HTC READY (message 1) on EP0, CE2 in
 *   htt_connect       -- CONNECT_SERVICE HTT_DATA_MSG (0x300) on EP0/CE0
 *   htt_setup         -- after unified-ready: version req, frag bank, rx ring (CE4)
 *   wmi_connect       -- CONNECT_SERVICE WMI_CONTROL (0x100) on EP0/CE0, resp eid
 *   htc_start         -- SETUP_COMPLETE_EX (msg 5) on EP0/CE0 (SNOC: flags 0)
 *   wait svc ready    -- WMI event 1 (service ready, TLV) on the WMI eid, CE2 in
 *   wmi_cmd_init      -- WMI_TLV_INIT_CMDID (1) on the WMI eid, CE3 out, with the
 *                        host memory chunks the service-ready event asked for
 *   wait unified ready-- WMI event 2 (ready) on the WMI eid, CE2 in
 * Completions are polled off the CE2 dst descriptors (ce_rx_next) -- no IRQ handler is
 * registered for this radio in the tree (the 12 CE SPIs of snoc.c are not wired), so
 * the CE wrapper interrupt summary is read once at the end as the htif cause token.
 * Credits (htc.c): EP0's flow is disabled (the pseudo-control connect), the WMI
 * endpoint's is not -- its sends carry NEED_CREDIT_UPDATE; wcn3990's allocation for
 * it is 1 credit (use_fw_tx_credits=false, core.c), counted nowhere here: one send
 * per phase, each waited on, is the poll form of that accounting.
 */
static void
put16(uint8_t *p, unsigned v)
{
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
}

static void
put32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
	p[2] = (uint8_t)(v >> 16);
	p[3] = (uint8_t)(v >> 24);
}

static unsigned
get16(const uint8_t *p)
{
	return p[0] | (p[1] << 8);
}

static uint32_t
get32(const uint8_t *p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint64_t
le64(const uint8_t *p)
{
	return (uint64_t)get32(p) | ((uint64_t)get32(p + 4) << 32);
}

/* WPA2 arithmetic (kernel/lx/src/lx_wpa.c, linked in ath11k.o when the kernel
 * has it: weak stubs here answer refusal when it does not, board/lx.c's
 * pattern copy). Struct verbatim from lx_wpa.h -- the header is not in the
 * kernel tree's include path beside this file. ponytail: local copy, resync
 * if lx_wpa.h changes layout. */
struct lx_wpa {
	unsigned char pmk[32];
	unsigned char own[6], peer[6];
	unsigned char own_nonce[32];
	const unsigned char *rsn;
	unsigned rsn_length;
	unsigned group_cipher;
	const unsigned char *target_rsn;
	unsigned target_rsn_length;
	unsigned char peer_nonce[32];
	unsigned char kck[16], kek[16];
	unsigned char replay[8];
	int answered;
	int have_keys, replay_known;
	unsigned char pairwise[16];
	unsigned char group[32];
	unsigned group_length, group_index;
	unsigned char group_counter[8];
};

__attribute__((weak)) void
lx_wpa_pmk(const unsigned char *passphrase, unsigned passphrase_length,
    const unsigned char *name, unsigned name_length, unsigned char pmk[32])
{
	(void)passphrase; (void)passphrase_length; (void)name; (void)name_length; (void)pmk;
}

__attribute__((weak)) int
lx_wpa_message(struct lx_wpa *wpa, const unsigned char *message, unsigned length,
    unsigned char *reply, unsigned *reply_length, const char **why)
{
	(void)wpa; (void)message; (void)length; (void)reply; (void)reply_length;
	if (why != NULL) {
		*why = "the WPA arithmetic is not linked in";
	}
	return -1;
}

#define LX_WPA_REPLY_MOST	256
#define LX_WPA_ANSWER	1
#define LX_WPA_KEYS	2
#define LX_WPA_GROUP	3
#define LX_WPA_AGAIN	4
#define LX_WPA_REFUSED	-2

#define WMI_MAX_REQS	16	/* WMI_MAX_MEM_REQS (wmi.h) */

/* /dev/hakios-wifi state stages, in exchange order (the node's read index) */
#define WIFI_STAGE_OFF		0
#define WIFI_STAGE_FWREADY	1
#define WIFI_STAGE_SCANNED	2
#define WIFI_STAGE_ASSOC	3
#define WIFI_STAGE_UP		4	/* vdev up: the node is made here */
#define WIFI_STAGE_KEYS		5
#define WIFI_STAGE_BOUND	6

struct htc_ctx {
	bool htc_ready, conn_resp, svc_ready, ready;
	unsigned credit_count, credit_size, max_ep;
	unsigned conn_svc, conn_status, wmi_eid, conn_max;
	uint32_t fw_build, abi0, abi1;
	/* service-ready caps (tag32/33 parse+token only this scope; no
	 * behavior reads them yet -- HT/VHT assoc fill needs AP-side HT/VHT
	 * IE parse first, see report) */
	uint32_t phy_capab, num_rf_chains, fw_ht_cap, fw_vht_cap, fw_vht_mcs;
	uint32_t hal_modes, hal_low2, hal_high2, hal_low5, hal_high5;
	uint32_t eeprom_rd;
	unsigned num_mem_reqs, svc_words, svc_count;
	uint32_t svc_bmap[128];
	struct { uint32_t req_id, unit_size, num_unit_info, num_units; } reqs[WMI_MAX_REQS];
	unsigned nreqs;
	uint8_t mac[6];
	uint32_t ready_status;
	unsigned ce1_seen, dropped;
	bool htt_conn_resp, htt_ver;
	unsigned htt_eid, htt_major, htt_minor, htt_rx_ind, htt_tx_compl, htt_other;
	bool scan_done;
	unsigned scan_events;
	/* scan results (step A): best open AP from mgmt-rx beacon/probe-resp */
	bool ap_have;
	uint8_t ap_bssid[6], ap_ssid[32], ap_supp[8], ap_ext[16];
	unsigned ap_ssid_len, ap_freq, ap_supp_len, ap_ext_len;
	int32_t ap_rssi;
	unsigned ap_printed, mgmt_rx, assoc_resp, ap_candidates;
	uint8_t ap_ht[26], ap_vht[12];	/* chosen AP HT/VHT cap IE bodies (45/191) */
	unsigned ap_ht_len, ap_vht_len;
	unsigned ht_seen, vht_seen, ie_token_count;
	uint8_t ap_htop[22], ap_vhtop[5];	/* chosen AP HT/VHT operation IE bodies (61/192) */
	unsigned ap_htop_len, ap_vhtop_len;
	unsigned ht_op_tokens, vht_op_tokens;
	/* vdev/peer (step B) */
	bool vdev_started, peer_mapped;
	uint32_t vdev_start_status;
	unsigned peer_id_map, htt_peer_map, htt_mgmt_done;
	bool auth_seen, assoc_seen;
	unsigned auth_status, assoc_status, assoc_aid, assoc_capab;
	uint8_t assoc_rates[24];	/* assoc-resp supp+ext rates, verbatim */
	unsigned assoc_rates_len;
	/* WPA2-PSK (board wifi.ssid/psk, both or neither) + data-plane proof */
	bool wpa_mode;
	const char *want_ssid, *want_psk;	/* board strings, plaintext there */
	uint8_t ap_rsn[64];			/* chosen AP's RSN IE, id+len+body */
	unsigned ap_rsn_len, ap_group_cipher;
	unsigned htt_sec_ind, rx_data, eapol_rx;
	bool eapol_have, sec_ind_seen, keys_installed;
	uint8_t eapol_buf[512], own_rsn[22];
	unsigned eapol_len;
	struct lx_wpa wpa;
	/* DHCPv4 lease: bound state named for the future /dev/hakios-wifi
	 * read (next scope copies these; no node this round) */
	uint8_t dhcp_xid[4];
	uint8_t dhcp_ip[4], dhcp_mask[4], dhcp_gw[4], dhcp_dns[4], dhcp_srv[4];
	unsigned dhcp_lease_s, dhcp_rx;
	bool dhcp_bound;		/* an ACK bound ip/mask/gw/dns/lease_s above */
	bool dhcp_offer_seen, dhcp_ack_seen, dhcp_nak_seen;
	uint8_t dhcp_offer_ip[4], dhcp_offer_srv[4];
	unsigned dhcp_offer_lease;
	uint8_t dhcp_pkt[14 + 20 + 8 + 300];	/* discover/request frame, built in place */
	unsigned stage, if_rx, if_tx;		/* state stage (below) + ifnet counters */
	unsigned if_v6_rx, if_v6_tx;		/* IPv6 pass-through counts (node struct is full) */
	bool dhcp_active, ifnet_attached;	/* client running / en0 link attached */
	bool deauth_seen, reconnecting;		/* poll-thread reconnect state */
	unsigned deauth_reason;
	uint64_t roam_last_ms;			/* wifi_now_ms of last roam episode (cooldown) */
	volatile bool ce_wake;			/* handler -> poll wake flag */
	bool ce_irq_up;				/* CE1/CE2 lines attached */
	unsigned ce_irq_count, ce_poll_count, ce1_intid, ce2_intid;
	bool renew_pending;			/* a T1 REQUEST is outstanding */
	uint64_t bound_ms, renew_sent_ms;	/* lease clock (wifi_now_ms) */
};
static struct htc_ctx htc_ctx;
static uint8_t htc_seq[9];	/* per-endpoint HTC seq_no (ath10k_htc_prepare_tx_skb) */
static uint8_t htc_tx_buf[2048];
static uint8_t wmi_init_buf[2048];

static bool htc_host_mem_done;
static struct { uint32_t req_id, size; uint64_t phys; void *va; } host_chunks[WMI_MAX_REQS];
static unsigned n_host_chunks;	/* ponytail: chunks (like the rings) are allocated
				   once and never freed; a second on() reuses them */

static bool
svc_bit(unsigned bit)
{
	unsigned word = bit / 32;

	if (word >= htc_ctx.svc_words) {
		return false;
	}
	return (htc_ctx.svc_bmap[word] >> (bit % 32)) & 1;
}

static const char *
htc_send_msg(unsigned eid, unsigned pipe, const uint8_t *payload, unsigned len)
{
	if (eid >= 9 || len == 0 || len + 8 > 2048) {
		return "the HTC message is outside the tx slot";
	}
	htc_tx_buf[0] = (uint8_t)eid;
	htc_tx_buf[1] = eid != 0 ? 1 : 0;	/* NEED_CREDIT_UPDATE (htc.h tx flags) */
	put16(htc_tx_buf + 2, len);
	htc_tx_buf[4] = 0;
	htc_tx_buf[5] = htc_seq[eid]++;
	htc_tx_buf[6] = htc_tx_buf[7] = 0;
	memcpy(htc_tx_buf + 8, payload, len);
	return htif_send(pipe, htc_tx_buf, len + 8);
}

/* EEPROM rd -> alpha2, generated verbatim from ath regd tables
 * (regd_common.h allCountries/regDomainPairs + regd.h CountryCode,
 * linux-6.12.119). Mirrors __ath_regd_init alpha2 assignment
 * (regd.c:683): rd masked ~WORLDWIDE_ROAMING_FLAG (regd.c:205),
 * COUNTRY_ERD_FLAG values are country codes, others direct
 * regdmn (rd==COUNTRY_ERD_FLAG sanitized to 0x64 first,
 * ath_regd_sanitize regd.c:677); invalid rd
 * (is_eeprom_valid regd.c:551) -> "??" token
 * marker (mainline fails init there). Token-only. */
struct rd_country { uint16_t cc, rd; char iso[3]; };
static const struct rd_country rd_countries[] = {
	{511, 0x00, "DB"},
	{0, 0x10, "CO"},
	{8, 0x37, "AL"},
	{12, 0x5a, "DZ"},
	{32, 0x3b, "AR"},
	{51, 0x30, "AM"},
	{533, 0x37, "AW"},
	{36, 0x3b, "AU"},
	{5000, 0x23, "AU"},
	{40, 0x37, "AT"},
	{31, 0x30, "AZ"},
	{44, 0x3b, "BS"},
	{48, 0x5b, "BH"},
	{50, 0x52, "BD"},
	{52, 0x21, "BB"},
	{112, 0x37, "BY"},
	{56, 0x37, "BE"},
	{5002, 0x30, "BL"},
	{84, 0x55, "BZ"},
	{60, 0x3a, "BM"},
	{68, 0x55, "BO"},
	{70, 0x37, "BA"},
	{76, 0x3b, "BR"},
	{96, 0x5b, "BN"},
	{100, 0x37, "BG"},
	{116, 0x37, "KH"},
	{124, 0x3a, "CA"},
	{5001, 0x14, "CA"},
	{152, 0x5b, "CL"},
	{156, 0x52, "CN"},
	{170, 0x3b, "CO"},
	{188, 0x11, "CR"},
	{191, 0x37, "HR"},
	{196, 0x37, "CY"},
	{203, 0x37, "CZ"},
	{208, 0x37, "DK"},
	{214, 0x10, "DO"},
	{218, 0x11, "EC"},
	{818, 0x36, "EG"},
	{222, 0x11, "SV"},
	{233, 0x37, "EE"},
	{246, 0x37, "FI"},
	{250, 0x37, "FR"},
	{268, 0x30, "GE"},
	{276, 0x37, "DE"},
	{300, 0x37, "GR"},
	{304, 0x37, "GL"},
	{308, 0x3a, "GD"},
	{316, 0x10, "GU"},
	{320, 0x10, "GT"},
	{332, 0x37, "HT"},
	{340, 0x3b, "HN"},
	{344, 0x3b, "HK"},
	{348, 0x37, "HU"},
	{352, 0x37, "IS"},
	{356, 0x5b, "IN"},
	{360, 0x03, "ID"},
	{364, 0x52, "IR"},
	{372, 0x37, "IE"},
	{376, 0x36, "IL"},
	{380, 0x37, "IT"},
	{388, 0x3b, "JM"},
	{392, 0x40, "JP"},
	{393, 0x41, "JP"},
	{394, 0x48, "JP"},
	{395, 0x43, "JP"},
	{396, 0x4a, "JP"},
	{397, 0x4b, "JP"},
	{4006, 0x4c, "JP"},
	{4007, 0x80, "JP"},
	{4008, 0x81, "JP"},
	{4009, 0x82, "JP"},
	{4010, 0x83, "JP"},
	{4011, 0x84, "JP"},
	{4012, 0x85, "JP"},
	{4013, 0x86, "JP"},
	{4014, 0x87, "JP"},
	{4015, 0x88, "JP"},
	{4016, 0x89, "JP"},
	{4017, 0x8a, "JP"},
	{4018, 0x8b, "JP"},
	{4019, 0x8c, "JP"},
	{4020, 0x8d, "JP"},
	{4021, 0x8e, "JP"},
	{4022, 0x8f, "JP"},
	{4023, 0x90, "JP"},
	{4024, 0x91, "JP"},
	{4025, 0xf0, "JP"},
	{4026, 0xf1, "JP"},
	{4027, 0xf2, "JP"},
	{4028, 0xf4, "JP"},
	{4029, 0xf5, "JP"},
	{4030, 0xf8, "JP"},
	{4031, 0xf9, "JP"},
	{4032, 0xfa, "JP"},
	{4033, 0xfb, "JP"},
	{4034, 0xf6, "JP"},
	{4035, 0xf7, "JP"},
	{4036, 0xf3, "JP"},
	{4037, 0xfc, "JP"},
	{4038, 0xfd, "JP"},
	{4039, 0xfe, "JP"},
	{4040, 0xff, "JP"},
	{4041, 0xd0, "JP"},
	{4042, 0xd1, "JP"},
	{4043, 0xd2, "JP"},
	{4044, 0xd3, "JP"},
	{4045, 0xd4, "JP"},
	{4046, 0xd5, "JP"},
	{4047, 0xd6, "JP"},
	{4048, 0xd7, "JP"},
	{4049, 0xd8, "JP"},
	{4050, 0xd9, "JP"},
	{4051, 0xda, "JP"},
	{4052, 0xdb, "JP"},
	{4053, 0xdc, "JP"},
	{4054, 0xdd, "JP"},
	{4057, 0xde, "JP"},
	{4058, 0x92, "JP"},
	{4059, 0x93, "JP"},
	{400, 0x35, "JO"},
	{398, 0x03, "KZ"},
	{404, 0x52, "KE"},
	{408, 0x5e, "KP"},
	{410, 0x5e, "KR"},
	{411, 0x45, "K2"},
	{412, 0x5e, "K3"},
	{413, 0x5f, "K4"},
	{414, 0x36, "KW"},
	{428, 0x37, "LV"},
	{422, 0x03, "LB"},
	{438, 0x37, "LI"},
	{440, 0x37, "LT"},
	{442, 0x37, "LU"},
	{446, 0x21, "MO"},
	{807, 0x37, "MK"},
	{458, 0x11, "MY"},
	{470, 0x37, "MT"},
	{480, 0x37, "MU"},
	{484, 0x10, "MX"},
	{492, 0x30, "MC"},
	{499, 0x37, "ME"},
	{504, 0x42, "MA"},
	{524, 0x52, "NP"},
	{528, 0x37, "NL"},
	{530, 0x37, "AN"},
	{554, 0x3f, "NZ"},
	{558, 0x3a, "NI"},
	{578, 0x37, "NO"},
	{512, 0x3b, "OM"},
	{586, 0x03, "PK"},
	{591, 0x10, "PA"},
	{598, 0x11, "PG"},
	{600, 0x3b, "PY"},
	{604, 0x3b, "PE"},
	{608, 0x3b, "PH"},
	{616, 0x37, "PL"},
	{620, 0x37, "PT"},
	{630, 0x10, "PR"},
	{634, 0x52, "QA"},
	{642, 0x37, "RO"},
	{643, 0x3d, "RU"},
	{682, 0x03, "SA"},
	{688, 0x37, "RS"},
	{891, 0x37, "CS"},
	{702, 0x3b, "SG"},
	{703, 0x37, "SK"},
	{705, 0x37, "SI"},
	{710, 0x3b, "ZA"},
	{724, 0x37, "ES"},
	{144, 0x3b, "LK"},
	{752, 0x37, "SE"},
	{756, 0x37, "CH"},
	{760, 0x03, "SY"},
	{158, 0x50, "TW"},
	{834, 0x52, "TZ"},
	{764, 0x3b, "TH"},
	{780, 0x3b, "TT"},
	{788, 0x36, "TN"},
	{792, 0x36, "TR"},
	{800, 0x3b, "UG"},
	{804, 0x3e, "UA"},
	{784, 0x03, "AE"},
	{826, 0x37, "GB"},
	{840, 0x3a, "US"},
	{841, 0x3a, "US"},
	{843, 0x3a, "US"},
	{842, 0x12, "PS"},
	{858, 0x3b, "UY"},
	{860, 0x3a, "UZ"},
	{862, 0x56, "VE"},
	{704, 0x03, "VN"},
	{887, 0x03, "YE"},
	{716, 0x37, "ZW"},
};
static const uint16_t rd_domains[] = {
	0x00, 0x03, 0x07, 0x08, 0x10, 0x11, 0x12, 0x13,
	0x14, 0x20, 0x21, 0x22, 0x23, 0x30, 0x31, 0x32,
	0x34, 0x35, 0x36, 0x37, 0x39, 0x3a, 0x3b, 0x3d,
	0x3e, 0x3f, 0x40, 0x41, 0x42, 0x43, 0x45, 0x47,
	0x48, 0x49, 0x4a, 0x4b, 0x4c, 0x4d, 0x50, 0x52,
	0x55, 0x56, 0x58, 0x5a, 0x5b, 0x5c, 0x5d, 0x5e,
	0x5f, 0x60, 0x61, 0x62, 0x63, 0x64, 0x65, 0x66,
	0x67, 0x68, 0x69, 0x6a, 0x6b, 0x6c, 0x80, 0x81,
	0x82, 0x83, 0x84, 0x85, 0x86, 0x87, 0x88, 0x89,
	0x8a, 0x8b, 0x8c, 0x8d, 0x8e, 0x8f, 0x90, 0x91,
	0x92, 0x93, 0xd0, 0xd1, 0xd2, 0xd3, 0xd4, 0xd5,
	0xd6, 0xd7, 0xd8, 0xd9, 0xda, 0xdb, 0xdc, 0xdd,
	0xde, 0xf0, 0xf1, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6,
	0xf7, 0xf8, 0xf9, 0xfa, 0xfb, 0xfc, 0xfd, 0xfe,
	0xff,
};

static const struct rd_country *
rd_find_cc(unsigned cc)
{
	unsigned i;

	for (i = 0; i < sizeof(rd_countries) / sizeof(rd_countries[0]); i++) {
		if (rd_countries[i].cc == cc) {
			return &rd_countries[i];
		}
	}
	return NULL;
}

static const struct rd_country *
rd_find_rd(unsigned rd)
{
	unsigned i;

	for (i = 0; i < sizeof(rd_countries) / sizeof(rd_countries[0]); i++) {
		if (rd_countries[i].rd == rd) {
			return &rd_countries[i];
		}
	}
	return NULL;
}

static void
rd_alpha2(unsigned raw, char out[3])
{
	unsigned r = raw & 0xffff & ~0x4000u;
	if (r == 0x8000) {
		r = 0x64;
	}
	unsigned i, valid = 0;
	unsigned cc = 0;
	const struct rd_country *c;

	if (r & 0x8000) {
		valid = rd_find_cc(r & ~0x8000u) != NULL;
	} else {
		for (i = 0; i < sizeof(rd_domains) / sizeof(rd_domains[0]); i++) {
			if (rd_domains[i] == r) {
				valid = 1;
			}
		}
	}
	if (!valid) {
		out[0] = '?';
		out[1] = '?';
		out[2] = 0;
		return;
	}
	if ((r & 0x8000) && rd_find_cc(r & ~0x8000u) != NULL) {
		cc = r & ~0x8000u;
	}
	if (cc == 0 && r == 0) {
		cc = 840;
	}
	if (cc == 0) {
		c = rd_find_rd(r);
	} else {
		c = rd_find_cc(cc);
	}
	out[0] = c ? c->iso[0] : '0';
	out[1] = c ? c->iso[1] : '0';
	out[2] = 0;
}

/* EEPROM regdomain resolution + ath world regdom tables,
 * generated from ath regd (regd.c:30-215 REG_RULE macros and
 * the 5 ath_world_regdom_* compositions, linux-6.12.119).
 * rd_regdmn mirrors the regdmn half of __ath_regd_init
 * (regd.c:683) over rd_alpha2 inputs; rd_world_sel mirrors
 * ath_world_regdomain (regd.c:223) with default _64 (the
 * most restrictive, regd.c:216). rd_chan_flags mirrors
 * map_regdom_flags (reg.c:1586) + no-rule DISABLED
 * (reg.c:2054) for the flags usable() reads; local bit
 * namespace. Rule flags are NL80211_RRF bits
 * (nl80211.h: NO_OFDM 1<<0, NO_IR 1<<7). Token-only. */
#define RD_RRF_NO_OFDM	0x0001
#define RD_RRF_NO_IR		0x0080
#define RD_CH_DISABLED		0x001
#define RD_CH_NO_10MHZ		0x002
#define RD_CH_NO_20MHZ		0x004
#define RD_CH_NO_80MHZ		0x008
#define RD_CH_NO_160MHZ	0x010
#define RD_CH_NO_320MHZ	0x020
#define RD_CH_NO_OFDM		0x040
#define RD_CH_NO_HT40MINUS	0x080
#define RD_CH_NO_HT40PLUS	0x100
struct rd_rule { uint16_t lo, hi, flags; };
static const struct rd_rule rd_rules[] = {
	{2402, 2472, 0x00},
	{2457, 2482, 0x80},
	{2474, 2494, 0x81},
	{5140, 5360, 0x80},
	{5460, 5860, 0x80},
	{5715, 5860, 0x80},
};
struct rd_world { uint8_t n; uint8_t idx[5]; };
static const struct rd_world rd_worlds[] = {
	{5, {0, 1, 2, 3, 4}},
	{4, {0, 1, 3, 5}},
	{3, {0, 3, 5}},
	{3, {0, 3, 4}},
	{4, {0, 1, 3, 4}},
};
/* wiphy channel freqs (ath10k_2ghz/5ghz_channels, mac.c:9532)
 * registered per phy capability (mac.c:10014/10024). */
static const uint16_t rd_freq2g[] = {
	2412, 2417, 2422, 2427, 2432, 2437, 2442, 2447, 2452, 2457, 2462, 2467, 2472, 2484};
static const uint16_t rd_freq5g[] = {
	5180, 5200, 5220, 5240, 5260, 5280, 5300, 5320, 5500,
	5520, 5540, 5560, 5580, 5600, 5620, 5640, 5660, 5680,
	5700, 5720, 5745, 5765, 5785, 5805, 5825, 5845, 5865,
};

static unsigned
rd_regdmn(unsigned raw)
{
	unsigned r = raw & 0xffff & ~0x4000u;
	unsigned cc = 0;
	const struct rd_country *c;

	if (r == 0x8000) {
		r = 0x64;
	}
	if ((r & 0x8000) && rd_find_cc(r & ~0x8000u) != NULL) {
		cc = r & ~0x8000u;
	}
	if (cc == 0 && r == 0) {
		cc = 840;
	}
	if (cc == 0) {
		return r;
	}
	c = rd_find_cc(cc);
	return c ? c->rd : r;
}

static unsigned
rd_world_sel(unsigned regdmn)
{
	switch (regdmn) {
	case 0x60:
	case 0x61:
	case 0x62:
		return 0;
	case 0x63:
	case 0x65:
		return 1;
	case 0x66:
	case 0x69:
		return 3;
	case 0x67:
	case 0x68:
	case 0x6a:
	case 0x6c:
		return 4;
	default:
		return 2;
	}
}

static unsigned
rd_chan_flags(unsigned regdmn, unsigned freq)
{
	const struct rd_world *w = &rd_worlds[rd_world_sel(regdmn)];
	unsigned i, f;

	for (i = 0; i < w->n; i++) {
		const struct rd_rule *r = &rd_rules[w->idx[i]];

		if (freq < r->lo || freq > r->hi) {
			continue;
		}
		f = 0;
		if (r->flags & RD_RRF_NO_OFDM) {
			f |= RD_CH_NO_OFDM;
		}
		return f;
	}
	return RD_CH_DISABLED;
}

static bool
rd_chan_exists(unsigned freq)
{
	unsigned i;

	if (htc_ctx.phy_capab & 0x0002) {
		for (i = 0; i < sizeof(rd_freq2g) / sizeof(rd_freq2g[0]); i++) {
			if (rd_freq2g[i] == freq) {
				return true;
			}
		}
	}
	if (htc_ctx.phy_capab & 0x0001) {
		for (i = 0; i < sizeof(rd_freq5g) / sizeof(rd_freq5g[0]); i++) {
			if (rd_freq5g[i] == freq) {
				return true;
			}
		}
	}
	return false;
}

/* the service-ready payload (after the 4-byte WMI cmd header, still TLVs):
 * ath10k_wmi_tlv_op_pull_svc_rdy_ev (wmi-tlv.c) -- tag 32 the svc-ready struct
 * (fw_build, abi, capabilities, num_mem_reqs at offset 72), tag 16 first the
 * service bitmap, tag 18 an array of tag-34 mem reqs. */
static bool
wmi_parse_svc_ready(const uint8_t *p, unsigned len)
{
	bool have_ev = false, have_bmap = false;
	unsigned off = 0;
	char a2[3];

	htc_ctx.nreqs = 0;
	while (off + 4 <= len) {
		unsigned tag = get16(p + off), tlen = get16(p + off + 2);
		const uint8_t *v = p + off + 4;

		if (off + 4 + tlen > len) {
			return false;
		}
		switch (tag) {
		case 32:	/* WMI_TLV_TAG_STRUCT_SERVICE_READY_EVENT */
			if (tlen < 76) {
				return false;
			}
			htc_ctx.fw_build = get32(v);
			htc_ctx.abi0 = get32(v + 4);
			htc_ctx.abi1 = get32(v + 8);
			/* wmi_tlv_svc_rdy_ev (wmi-tlv.h): abi is 24 B, so
			 * phy_capability @28, num_rf_chains @36, ht_cap_info
			 * @40, vht_cap_info @44, vht_supp_mcs @48; the
			 * num_mem_reqs @72 anchor below confirms the layout. */
			htc_ctx.phy_capab = get32(v + 28);
			htc_ctx.num_rf_chains = get32(v + 36);
			htc_ctx.fw_ht_cap = get32(v + 40);
			htc_ctx.fw_vht_cap = get32(v + 44);
			htc_ctx.fw_vht_mcs = get32(v + 48);
			htc_ctx.num_mem_reqs = get32(v + 72);
			have_ev = true;
			break;
		case 16:	/* WMI_TLV_TAG_ARRAY_UINT32: first is the service bitmap */
			if (!have_bmap) {
				unsigned words = tlen / 4, i;

				if (words > 128) {
					words = 128;
				}
				for (i = 0; i < words; i++) {
					htc_ctx.svc_bmap[i] = get32(v + i * 4);
				}
				htc_ctx.svc_words = words;
				have_bmap = true;
			}
			break;
		case 18:	/* WMI_TLV_TAG_ARRAY_STRUCT of mem reqs (tag 34, 16 B each) */
			{
				unsigned inner = 0;

				while (inner + 4 <= tlen) {
					unsigned itag = get16(v + inner), ilen = get16(v + inner + 2);
					const uint8_t *iv = v + inner + 4;

					if (itag != 34 || ilen < 16 || inner + 4 + ilen > tlen) {
						return false;
					}
					if (htc_ctx.nreqs < WMI_MAX_REQS) {
						htc_ctx.reqs[htc_ctx.nreqs].req_id = get32(iv);
						htc_ctx.reqs[htc_ctx.nreqs].unit_size = get32(iv + 4);
						htc_ctx.reqs[htc_ctx.nreqs].num_unit_info = get32(iv + 8);
						htc_ctx.reqs[htc_ctx.nreqs].num_units = get32(iv + 12);
						htc_ctx.nreqs++;
					}
					inner += 4 + ilen;
				}
			}
			break;
		case 33:	/* WMI_TLV_TAG_STRUCT_HAL_REG_CAPABILITIES (36 B) */
			if (tlen >= 36) {
				/* hal_reg_capabilities (wmi.h): eeprom_rd @0
				 * (mainline pull copies reg->eeprom_rd,
				 * wmi-tlv.c:1372; rd fallback mac.c:9946),
				 * wireless_modes @16, chan ranges @20/@24
				 * (2 GHz), @28/@32 (5 GHz).
				 * Token only: mainline's pull requires this tag
				 * (-EPROTO absent); we stay fail-soft as before. */
				htc_ctx.eeprom_rd = get32(v);
				htc_ctx.hal_modes = get32(v + 16);
				htc_ctx.hal_low2 = get32(v + 20);
				htc_ctx.hal_high2 = get32(v + 24);
				htc_ctx.hal_low5 = get32(v + 28);
				htc_ctx.hal_high5 = get32(v + 32);
			}
			break;
		default:
			break;	/* dbs mode array */
		}
		off += 4 + tlen;
	}
	if (!have_ev || !have_bmap) {
		return false;
	}
	htc_ctx.svc_count = 0;
	for (unsigned w = 0; w < htc_ctx.svc_words; w++) {
		uint32_t x = htc_ctx.svc_bmap[w];

		while (x != 0) {
			htc_ctx.svc_count += x & 1;
			x >>= 1;
		}
	}
	htc_ctx.svc_ready = true;
	rd_alpha2(htc_ctx.eeprom_rd, a2);
	say("wifi3990: wmi: service ready fw-build %#x abi %#x/%u mem-reqs %u services %u ht %#x vht %#x/%#x phy %#x rf %u modes %#x chan %u-%u/%u-%u rd %#x ctry %s\n",
		htc_ctx.fw_build, htc_ctx.abi0, htc_ctx.abi1, htc_ctx.num_mem_reqs, htc_ctx.svc_count,
		htc_ctx.fw_ht_cap, htc_ctx.fw_vht_cap, htc_ctx.fw_vht_mcs,
		htc_ctx.phy_capab, htc_ctx.num_rf_chains, htc_ctx.hal_modes,
		htc_ctx.hal_low2, htc_ctx.hal_high2, htc_ctx.hal_low5,
		htc_ctx.hal_high5, htc_ctx.eeprom_rd, a2);
	return true;
}

static bool
wmi_parse_ready(const uint8_t *p, unsigned len)
{
	unsigned off = 0;

	while (off + 4 <= len) {
		unsigned tag = get16(p + off), tlen = get16(p + off + 2);
		const uint8_t *v = p + off + 4;

		if (off + 4 + tlen > len) {
			return false;
		}
		if (tag == 35) {	/* WMI_TLV_TAG_STRUCT_READY_EVENT: abi, mac, status */
			if (tlen < 34) {
				return false;
			}
			memcpy(htc_ctx.mac, v + 24, 6);
			htc_ctx.ready_status = get32(v + 30);
			htc_ctx.ready = true;
			return true;
		}
		off += 4 + tlen;
	}
	return false;
}

/* WMI mgmt-rx (ath10k_wmi_tlv_op_pull_mgmt_rx_ev): tag44 hdr (channel,
 * snr, rate, phy_mode, buf_len, status, rssi[4]) + tag17 frame. During a
 * scan the firmware delivers beacon/probe-resp frames here (there is no
 * scan-result WMI event in TLV; mac80211 gets them as mgmt rx too). Keep
 * the strongest joinable AP for the join: open mode (no board ssid/psk)
 * the strongest open AP (privacy bit 0x10 clear, named SSID); WPA mode the
 * strongest protected AP whose SSID matches the board's, its RSN IE kept.
 * bssid + ssid + freq + rssi[0] + supported/ext rates IEs copied verbatim
 * for the assoc request. Prints capped at 8 (ponytail: no AP table). */
static void
mgmt_rx_parse(const uint8_t *p, unsigned len)
{
	const uint8_t *hdr = NULL, *frame = NULL;
	unsigned hdr_len = 0, frame_len = 0, off = 0;

	while (off + 4 <= len) {
		unsigned tag = get16(p + off), tl = get16(p + off + 2);

		if (off + 4 + tl > len) {
			return;
		}
		if (tag == 44) {	/* STRUCT_MGMT_RX_HDR */
			hdr = p + off + 4;
			hdr_len = tl;
		} else if (tag == 17) {	/* ARRAY_BYTE: the 802.11 frame */
			frame = p + off + 4;
			frame_len = tl;
		}
		off += 4 + tl;
	}
	if (hdr == NULL || hdr_len < 40 || frame == NULL || frame_len < 24) {
		return;
	}
	htc_ctx.mgmt_rx++;
	{
		unsigned fc = get16(frame);
		unsigned subtype = (fc >> 4) & 0xf;
		unsigned freq = get32(hdr);
		int32_t rssi = (int32_t)get32(hdr + 24);
		uint8_t ssid[32], supp[8], ext[16], rsn[64], ht[26], vht[12];
		uint8_t htop[22], vhtop[5];
		unsigned ssid_len = 0, supp_len = 0, ext_len = 0, rsn_len = 0;
		unsigned ht_len = 0, vht_len = 0, htop_len = 0, vhtop_len = 0, i, io;
		bool privacy;

		if (((fc >> 2) & 3) != 0) {
			return;	/* not management */
		}
		if (subtype == 0) {	/* assoc response (ieee80211_mgmt assoc_resp) */
			htc_ctx.assoc_resp++;
			if (frame_len >= 30 && (!htc_ctx.ap_have ||
			    memcmp(frame + 4, htc_ctx.ap_bssid, 6) == 0)) {
				unsigned io2;

				htc_ctx.assoc_capab = get16(frame + 24);
				htc_ctx.assoc_status = get16(frame + 26);
				htc_ctx.assoc_aid = get16(frame + 28) & 0x3fff;
				htc_ctx.assoc_rates_len = 0;
				for (io2 = 30; io2 + 2 <= frame_len;) {
					unsigned id = frame[io2], ilen = frame[io2 + 1];

					if (io2 + 2 + ilen > frame_len) {
						break;
					}
					if ((id == 1 || id == 50) &&
					    htc_ctx.assoc_rates_len + ilen <= 24) {
						memcpy(htc_ctx.assoc_rates + htc_ctx.assoc_rates_len,
						    frame + io2 + 2, ilen);
						htc_ctx.assoc_rates_len += ilen;
					}
					io2 += 2 + ilen;
				}
				htc_ctx.assoc_seen = true;
			}
			return;
		}
		if (subtype == 11) {	/* auth response (ieee80211_mgmt auth) */
			if (frame_len >= 30 && (!htc_ctx.ap_have ||
			    memcmp(frame + 4, htc_ctx.ap_bssid, 6) == 0) &&
			    get16(frame + 24) == 0 && get16(frame + 26) == 2) {
				htc_ctx.auth_status = get16(frame + 28);
				htc_ctx.auth_seen = true;
			}
			return;
		}
		if (subtype == 12 || subtype == 10) {	/* deauth / disassoc (ieee80211_mgmt: reason le16 @24) */
			if (htc_ctx.stage >= WIFI_STAGE_ASSOC && htc_ctx.ifnet_attached &&
			    frame_len >= 26) {
				unsigned reason = get16(frame + 24);

				htc_ctx.deauth_reason = reason;
				htc_ctx.deauth_seen = true;
				htc_ctx.dhcp_bound = false;
				htc_ctx.renew_pending = false;
				htc_ctx.keys_installed = false;
				htc_ctx.stage = WIFI_STAGE_SCANNED;
				say(subtype == 12 ? "wifi: deauth reason %u\n" :
				    "wifi: disassoc reason %u\n", reason);
				hakios_net_link_state_unit(0, false);	/* link-off (net.c KEV) */
			}
			return;
		}
		if (subtype != 8 && subtype != 5) {	/* beacon / probe resp only */
			return;
		}
		if (frame_len < 36) {
			return;
		}
		privacy = (get16(frame + 32) & 0x10) != 0;	/* capab privacy */
		for (io = 34; io + 2 <= frame_len;) {
			unsigned id = frame[io], ilen = frame[io + 1];

			if (io + 2 + ilen > frame_len) {
				break;
			}
			if (id == 0 && ssid_len == 0) {
				ssid_len = ilen < 32 ? ilen : 32;
				memcpy(ssid, frame + io + 2, ssid_len);
			} else if (id == 1 && supp_len == 0) {
				supp_len = ilen < 8 ? ilen : 8;
				memcpy(supp, frame + io + 2, supp_len);
			} else if (id == 50 && ext_len == 0) {
				ext_len = ilen < 16 ? ilen : 16;
				memcpy(ext, frame + io + 2, ext_len);
			} else if (id == 48 && rsn_len == 0) {
				rsn_len = ilen + 2 < 64 ? ilen + 2 : 64;
				memcpy(rsn, frame + io, rsn_len);
			} else if (id == 45 && ht_len == 0 && ilen >= 26) {
				/* HT Capabilities: 26B body (ieee80211_ht_cap) */
				memcpy(ht, frame + io + 2, 26);
				ht_len = 26;
			} else if (id == 191 && vht_len == 0 && ilen >= 12) {
				/* VHT Capabilities: 12B body (ieee80211_vht_cap) */
				memcpy(vht, frame + io + 2, 12);
				vht_len = 12;
			} else if (id == 61 && htop_len == 0 && ilen >= 22) {
				/* HT Operation: 22B (ieee80211_ht_operation) */
				memcpy(htop, frame + io + 2, 22);
				htop_len = 22;
			} else if (id == 192 && vhtop_len == 0 && ilen >= 5) {
				/* VHT Operation: 5B (ieee80211_vht_operation) */
				memcpy(vhtop, frame + io + 2, 5);
				vhtop_len = 5;
			}
			io += 2 + ilen;
		}
		if (ht_len != 0) {
			htc_ctx.ht_seen++;
		}
		if (vht_len != 0) {
			htc_ctx.vht_seen++;
		}
		if ((ht_len != 0 || vht_len != 0) && htc_ctx.ie_token_count < 8) {
			say("wifi: ht seen %u vht %u\n",
				htc_ctx.ht_seen, htc_ctx.vht_seen);
			htc_ctx.ie_token_count++;
		}
		if (htop_len != 0 && htc_ctx.ht_op_tokens < 8) {
			/* ht_param: sec offset bits0-1 + chan width set bit2 */
			unsigned width = (htop[1] & 0x04) != 0 ||
				(htop[1] & 0x03) != 0 ? 40 : 20;

			say("wifi: ht op chan %u width %u\n", htop[0], width);
			htc_ctx.ht_op_tokens++;
		}
		if (vhtop_len != 0 && htc_ctx.vht_op_tokens < 8) {
			say("wifi: vht op width %u pri %u center %u\n",
				vhtop[0], htop_len != 0 ? htop[0] : 0, vhtop[1]);
			htc_ctx.vht_op_tokens++;
		}
		if (htc_ctx.wpa_mode) {
			unsigned want_len = 0;

			while (htc_ctx.want_ssid[want_len] != '\0') {
				want_len++;
			}
			if (!privacy || rsn_len == 0 || ssid_len != want_len ||
			    memcmp(ssid, htc_ctx.want_ssid, ssid_len) != 0) {
				return;	/* WPA: protected, named, RSN APs only */
			}
		} else if (privacy || ssid_len == 0) {
			return;	/* open, named APs only this round */
		}
		htc_ctx.ap_candidates++;	/* passed the privacy/ssid gate (roam scan count) */
		if (htc_ctx.ap_have && memcmp(frame + 16, htc_ctx.ap_bssid, 6) != 0 &&
		    rssi <= htc_ctx.ap_rssi) {
			return;	/* not stronger than the stored best */
		}
		memcpy(htc_ctx.ap_bssid, frame + 16, 6);	/* addr3 = bssid */
		memcpy(htc_ctx.ap_ssid, ssid, ssid_len);
		htc_ctx.ap_ssid_len = ssid_len;
		memcpy(htc_ctx.ap_supp, supp, supp_len);
		htc_ctx.ap_supp_len = supp_len;
		memcpy(htc_ctx.ap_ext, ext, ext_len);
		htc_ctx.ap_ext_len = ext_len;
		memcpy(htc_ctx.ap_rsn, rsn, rsn_len);
		htc_ctx.ap_rsn_len = rsn_len;
		htc_ctx.ap_group_cipher = rsn_len >= 8 ? rsn[7] : 4;	/* group suite type (lx_80211.c rsn[7] rule) */
		memcpy(htc_ctx.ap_ht, ht, ht_len);
		htc_ctx.ap_ht_len = ht_len;
		memcpy(htc_ctx.ap_vht, vht, vht_len);
		htc_ctx.ap_vht_len = vht_len;
		memcpy(htc_ctx.ap_htop, htop, htop_len);
		htc_ctx.ap_htop_len = htop_len;
		memcpy(htc_ctx.ap_vhtop, vhtop, vhtop_len);
		htc_ctx.ap_vhtop_len = vhtop_len;
		htc_ctx.ap_freq = freq;
		htc_ctx.ap_rssi = rssi;
		htc_ctx.ap_have = true;
		if (htc_ctx.ap_printed < 8) {
			char text[33];

			for (i = 0; i < ssid_len; i++) {
				text[i] = ssid[i] >= 0x20 && ssid[i] < 0x7f ? (char)ssid[i] : '.';
			}
			text[ssid_len] = 0;
			say("wifi3990: ap %s %02x:%02x:%02x:%02x:%02x:%02x ch%u rssi%d\n",
			    text, frame[16], frame[17], frame[18], frame[19], frame[20],
			    frame[21], freq, rssi);
			htc_ctx.ap_printed++;
		}
	}
}

/* one CE2 packet: ath10k_htc_rx_completion_handler (htc.c) -- the HTC header's len
 * counts payload+trailer; the trailer (flags bit1) is credit reports, stripped. */
static void
htc_rx_ce2(const uint8_t *buf, unsigned nbytes)
{
	unsigned eid, flags, len, trailer, plen;
	const uint8_t *payload;

	if (nbytes < 8) {
		htc_ctx.dropped++;
		say("wifi3990: htc: short ce2 packet %u (dropped)\n", nbytes);
		return;
	}
	eid = buf[0];
	flags = buf[1];
	len = get16(buf + 2);
	trailer = (flags & 2) ? buf[4] : 0;
	if (len == 0 || len > nbytes - 8 || trailer > len) {
		htc_ctx.dropped++;
		say("wifi3990: htc: bad ce2 header eid %u len %u got %u (dropped)\n", eid, len, nbytes);
		return;
	}
	payload = buf + 8;
	plen = len - trailer;
	if (plen == 0) {
		return;	/* trailer-only (credit report): mainline drops it too */
	}
	if (eid == 0) {
		unsigned msg;

		if (plen < 2) {
			htc_ctx.dropped++;
			return;
		}
		msg = get16(payload);
		if (msg == 1 && plen >= 8) {	/* HTC_MSG_READY */
			htc_ctx.credit_count = get16(payload + 2);
			htc_ctx.credit_size = get16(payload + 4);
			htc_ctx.max_ep = payload[6];
			htc_ctx.htc_ready = true;
			say("wifi3990: htc: ready credits %u size %u eps %u\n",
			    htc_ctx.credit_count, htc_ctx.credit_size, htc_ctx.max_ep);
		} else if (msg == 3 && plen >= 8) {	/* HTC_MSG_CONNECT_SERVICE_RESP */
			unsigned svc = get16(payload + 2);

			if (svc == 0x300) {	/* HTT_DATA_MSG: separate fields */
				htc_ctx.htt_eid = payload[5];
				htc_ctx.htt_conn_resp = payload[4] == 0;
				say("wifi3990: htc: htt connect status %u eid %u max %u\n",
				    payload[4], payload[5], get16(payload + 6));
			} else {
				htc_ctx.conn_svc = svc;
				htc_ctx.conn_status = payload[4];
				htc_ctx.wmi_eid = payload[5];
				htc_ctx.conn_max = get16(payload + 6);
				htc_ctx.conn_resp = true;
				say("wifi3990: htc: connect svc %#x status %u eid %u max %u\n",
				    htc_ctx.conn_svc, htc_ctx.conn_status, htc_ctx.wmi_eid, htc_ctx.conn_max);
			}
		} else {
			say("wifi3990: htc: ep0 msg %u len %u (ignored)\n", msg, plen);
		}
		return;
	}
	if (htc_ctx.conn_resp && eid == htc_ctx.wmi_eid) {
		unsigned event;

		if (plen < 4) {
			htc_ctx.dropped++;
			return;
		}
		event = get32(payload) & 0xffffff;	/* WMI_CMD_HDR_CMD_ID */
		if (event == 1) {	/* WMI_TLV_SERVICE_READY_EVENTID */
			if (!wmi_parse_svc_ready(payload + 4, plen - 4)) {
				say("wifi3990: wmi: service ready did not parse (len %u)\n", plen);
			}
		} else if (event == 0x3001) {	/* WMI_TLV_SCAN_EVENTID */
			const uint8_t *t = payload + 4;
			unsigned tlen = plen - 4, off = 0;

			while (off + 4 <= tlen) {
				unsigned tag = get16(t + off), tl = get16(t + off + 2);

				if (off + 4 + tl > tlen) {
					break;
				}
				if (tag == 36 && tl >= 4) {	/* STRUCT_SCAN_EVENT */
					unsigned etype = get32(t + off + 4);

					htc_ctx.scan_events++;
					if (etype & 2) {	/* COMPLETED */
						htc_ctx.scan_done = true;
					}
					say("wifi3990: wmi: scan event type %#x\n", etype);
				}
				off += 4 + tl;
			}
		} else if (event == 0x7001) {	/* WMI_TLV_MGMT_RX_EVENTID */
			mgmt_rx_parse(payload + 4, plen - 4);
		} else if (event == 0x5001) {	/* WMI_TLV_VDEV_START_RESP_EVENTID */
			const uint8_t *t = payload + 4;
			unsigned tlen = plen - 4, off = 0;

			while (off + 4 <= tlen) {
				unsigned tag = get16(t + off), tl = get16(t + off + 2);

				if (off + 4 + tl > tlen) {
					break;
				}
				if (tag == 40 && tl >= 16) {	/* VDEV_START_RESPONSE_EVENT */
					htc_ctx.vdev_start_status = get32(t + off + 4 + 12);
					htc_ctx.vdev_started = htc_ctx.vdev_start_status == 0;
				}
				off += 4 + tl;
			}
		} else if (event == 2) {	/* WMI_TLV_READY_EVENTID */
			if (!wmi_parse_ready(payload + 4, plen - 4)) {
				say("wifi3990: wmi: ready did not parse (len %u)\n", plen);
			}
		} else {
			say("wifi3990: wmi: event %u len %u (ignored)\n", event, plen);
		}
		return;
	}
	htc_ctx.dropped++;
	say("wifi3990: htc: rx eid %u len %u (not connected, dropped)\n", eid, plen);
}

static void rx_in_ord_parse(const uint8_t *p, unsigned plen);	/* defined by htt_tx_frame below */
static void wifi_if_input(const uint8_t *buf, unsigned avail, unsigned payload_off,
    unsigned etype, unsigned fc, bool is80211);	/* defined by the ifnet link below */

/* CE1 carries the HTT endpoint (dl_pipe=1, service map): HTC-framed HTT
 * target->host messages. Version-conf (type 0: minor, major) completes the
 * htt_setup wait; rx-ind (1) and tx-compl (7) are counted this round. */
static void
ce1_drain(void)
{
	const uint8_t *buf;
	unsigned n;

	while ((n = ce_rx_next(&ce_dst[0], &buf)) > 0) {
		htc_ctx.ce1_seen++;
		if (htc_ctx.htt_conn_resp && n >= 9 && buf[0] == htc_ctx.htt_eid) {
			unsigned len = get16(buf + 2);
			unsigned trailer = (buf[1] & 2) ? buf[4] : 0;

			if (len >= 1 && get16(buf + 2) + 8 <= n && trailer <= len) {
				const uint8_t *p = buf + 8;
				unsigned plen = len - trailer;

				if (plen >= 1 && p[0] == 0 && plen >= 3) {
					htc_ctx.htt_minor = p[1];
					htc_ctx.htt_major = p[2];
					htc_ctx.htt_ver = true;
					say("wifi3990: htt: version %u.%u\n", p[2], p[1]);
				} else if (plen >= 1 && p[0] == 1) {
					htc_ctx.htt_rx_ind++;
				} else if (plen >= 1 && p[0] == 7) {
					htc_ctx.htt_tx_compl++;
				} else if (plen >= 10 && p[0] == 3) {	/* PEER_MAP */
					htc_ctx.htt_peer_map++;
					if (p[1] == 0 && htc_ctx.ap_have &&
					    memcmp(p + 4, htc_ctx.ap_bssid, 6) == 0) {
						htc_ctx.peer_mapped = true;
						htc_ctx.peer_id_map = get16(p + 2);
					}
				} else if (plen >= 1 && p[0] == 14) {	/* MGMT_TX_COMPLETION */
					htc_ctx.htt_mgmt_done++;
				} else if (plen >= 1 && p[0] == 11) {	/* SEC_IND: a key install completed (mac.c 3 s wait) */
					htc_ctx.htt_sec_ind++;
					htc_ctx.sec_ind_seen = true;
				} else if (p[0] == 18) {	/* RX_IN_ORD_PADDR_IND (LL data path) */
					rx_in_ord_parse(p, plen);
				} else {
					htc_ctx.htt_other++;
				}
			}
		}
		ce_rx_post(&ce_dst[0]);
	}
}

enum htc_wait { WAIT_HTCREADY, WAIT_CONNRESP, WAIT_SVCRDY, WAIT_WMIREADY,
    WAIT_HTTRESP, WAIT_HTTPVER, WAIT_SCANDONE, WAIT_VDEVSTART, WAIT_PEERMAP,
    WAIT_ASSOCPOLL, WAIT_AUTH, WAIT_EAPOL, WAIT_SECIND, WAIT_DHCP };

static bool
htc_wait(enum htc_wait what, unsigned ms)
{
	for (unsigned i = 0;; i++) {
		const uint8_t *buf;
		unsigned n;

		while ((n = ce_rx_next(&ce_dst[1], &buf)) > 0) {
			htc_rx_ce2(buf, n);
			ce_rx_post(&ce_dst[1]);
		}
		ce1_drain();
		switch (what) {
		case WAIT_HTCREADY:
			if (htc_ctx.htc_ready) return true;
			break;
		case WAIT_CONNRESP:
			if (htc_ctx.conn_resp) return true;
			break;
		case WAIT_SVCRDY:
			if (htc_ctx.svc_ready) return true;
			break;
		case WAIT_WMIREADY:
			if (htc_ctx.ready) return true;
			break;
		case WAIT_HTTRESP:
			if (htc_ctx.htt_conn_resp) return true;
			break;
		case WAIT_HTTPVER:
			if (htc_ctx.htt_ver) return true;
			break;
		case WAIT_SCANDONE:
			if (htc_ctx.scan_done) return true;
			break;
		case WAIT_VDEVSTART:
			if (htc_ctx.vdev_started) return true;
			break;
		case WAIT_PEERMAP:
			if (htc_ctx.peer_mapped) return true;
			break;
		case WAIT_ASSOCPOLL:
			if (htc_ctx.assoc_seen) return true;
			break;
		case WAIT_AUTH:
			if (htc_ctx.auth_seen) return true;
			break;
		case WAIT_EAPOL:
			if (htc_ctx.eapol_have) return true;
			break;
		case WAIT_SECIND:
			if (htc_ctx.sec_ind_seen) return true;
			break;
		case WAIT_DHCP:
			if (htc_ctx.dhcp_offer_seen || htc_ctx.dhcp_ack_seen ||
			    htc_ctx.dhcp_nak_seen) return true;
			break;
		}
		if (i >= ms) {
			return false;
		}
		delay_for_interval(1, NSEC_PER_MSEC);
	}
}

/* ath10k_wmi_alloc_host_mem (wmi.c): one chunk a mem req, sized units *
 * round_up(unit_size,4), units derived when num_unit_info flags them
 * (NUM_UNITS_IS_NUM_PEERS: max_peers 33 + 1; NUM_VDEVS: 4 + 1; ACTIVE_PEERS:
 * the peer-caching count when that service is set, else peers + 1). */
static const char *
wmi_host_mem(void)
{
	uint32_t total = 0;

	if (htc_host_mem_done) {
		return NULL;
	}
	if (htc_ctx.num_mem_reqs > WMI_MAX_REQS) {
		return "the firmware asked for too many host memory chunks";
	}
	n_host_chunks = 0;
	for (unsigned i = 0; i < htc_ctx.nreqs; i++) {
		uint32_t units = htc_ctx.reqs[i].num_units;
		uint32_t pool, rounded;
		vm_offset_t page = 0;

		if (htc_ctx.reqs[i].num_unit_info & 4) {
			/* NUM_UNITS_IS_NUM_ACTIVE_PEERS: peer-caching peers (50,
			 * TARGET_10_4_QCACHE_ACTIVE_PEERS, +4 vdevs) + 1, else peers + 1 */
			units = svc_bit(78) ? 55 : 34;
		} else if (htc_ctx.reqs[i].num_unit_info & 2) {
			units = 34;
		} else if (htc_ctx.reqs[i].num_unit_info & 1) {
			units = 5;
		}
		if (units == 0 || units > 4096 || htc_ctx.reqs[i].unit_size == 0 ||
		    htc_ctx.reqs[i].unit_size > 1024 * 1024) {
			continue;
		}
		pool = units * ((htc_ctx.reqs[i].unit_size + 3) & ~3u);
		rounded = (pool + 4095) & ~4095u;
		if (pool > 4 * 1024 * 1024) {
			return "the firmware asked for a host memory chunk that is too large";
		}
		if (kmem_alloc_contig(kernel_map, &page, rounded, 0, 0, 0,
		    KMA_KOBJECT | KMA_ZERO | KMA_DATA, VM_KERN_MEMORY_IOKIT) != KERN_SUCCESS ||
		    page == 0 || kvtophys(page) == 0) {
			return "a host memory chunk could not be allocated";
		}
		host_chunks[n_host_chunks].req_id = htc_ctx.reqs[i].req_id;
		host_chunks[n_host_chunks].size = pool;
		host_chunks[n_host_chunks].phys = kvtophys(page);
		host_chunks[n_host_chunks].va = (void *)page;
		n_host_chunks++;
		total += pool;
	}
	htc_host_mem_done = true;
	say("wifi3990: wmi: host mem %u chunks %u bytes\n", n_host_chunks, total);
	return NULL;
}

/* ath10k_wmi_tlv_op_gen_init (wmi-tlv.c) behind the WMI cmd header (id 1): the
 * INIT_CMD tlv (abi + chunk count), the RESOURCE_CONFIG tlv (44 words,
 * wmi_tlv.h's field order; the WCN3990 values of hw_params/core.c), then the
 * ARRAY_STRUCT tlv of WLAN_HOST_MEMORY_CHUNK tlvs (ptr_high only under the
 * SUPPORT_EXTEND_ADDRESS service, bit 119 -- mainline's condition). */
static unsigned
wmi_build_init(void)
{
	uint8_t *p = wmi_init_buf;
	uint32_t cfg[44];
	uint32_t offload = svc_bit(69) ? 4 : 0;	/* RX_FULL_REORDER */

	cfg[0] = 4;		/* num_vdevs TARGET_TLV_NUM_VDEVS */
	cfg[1] = 33;		/* num_peers hw_params.num_peers */
	cfg[2] = offload;
	cfg[3] = offload;
	cfg[4] = 2;		/* num_peer_keys */
	cfg[5] = 66;		/* num_tids = peers*2 */
	cfg[6] = 16;		/* ast_skid_limit */
	cfg[7] = 0x7;		/* tx_chain_mask */
	cfg[8] = 0x7;		/* rx_chain_mask */
	cfg[9] = 0x64;		/* rx_timeout_pri[0..3] */
	cfg[10] = 0x64;
	cfg[11] = 0x64;
	cfg[12] = 0x28;
	cfg[13] = 1;		/* rx_decap_mode NATIVE_WIFI */
	cfg[14] = 4;		/* scan_max_pending_reqs */
	cfg[15] = 4;		/* bmiss_offload_max_vdev */
	cfg[16] = 4;		/* roam_offload_max_vdev */
	cfg[17] = 8;		/* roam_offload_max_ap_profiles */
	cfg[18] = 0;		/* num_mcast_groups */
	cfg[19] = 0;		/* num_mcast_table_elems */
	cfg[20] = 0;		/* mcast2ucast_mode */
	cfg[21] = 0x400;	/* tx_dbg_log_size */
	cfg[22] = 2;		/* num_wds_entries */
	cfg[23] = 0;		/* dma_burst_size */
	cfg[24] = 0;		/* mac_aggr_delim */
	cfg[25] = 0;		/* rx_skip_defrag_timeout_dup_detection_check */
	cfg[26] = 0;		/* vow_config */
	cfg[27] = 2;		/* gtk_offload_max_vdev */
	cfg[28] = 1056;		/* num_msdu_desc TARGET_TLV_NUM_MSDU_DESC */
	cfg[29] = 2;		/* max_frag_entries */
	cfg[30] = 1;		/* num_tdls_vdevs */
	cfg[31] = 0x20;		/* num_tdls_conn_table_entries */
	cfg[32] = 2;		/* beacon_tx_offload_max_vdev */
	cfg[33] = 5;		/* num_multicast_filter_entries */
	cfg[34] = 22;		/* num_wow_filters TARGET_TLV_NUM_WOW_PATTERNS */
	cfg[35] = 6;		/* num_keep_alive_pattern */
	cfg[36] = 0;		/* keep_alive_pattern_size */
	cfg[37] = 1;		/* max_tdls_concurrent_sleep_sta */
	cfg[38] = 1;		/* max_tdls_concurrent_buffer_sta */
	cfg[39] = 0;		/* wmi_send_separate */
	cfg[40] = 0;		/* num_ocb_vdevs */
	cfg[41] = 0;		/* num_ocb_channels */
	cfg[42] = 0;		/* num_ocb_schedules */
	cfg[43] = 0x200 | (svc_bit(109) ? (1u << 18) : 0);	/* host_capab: MGMT_BUNDLE | TX_ACK_RSSI */

	put32(p, 1);		/* WMI_TLV_INIT_CMDID behind the cmd header */
	p += 4;
	put16(p, 74);		/* WMI_TLV_TAG_STRUCT_INIT_CMD */
	put16(p, 28);
	p += 4;
	put32(p, 0x01000000u);	/* abi_ver0 1.0 */
	put32(p, 53);		/* abi_ver1 */
	put32(p, 0x5f414351u);	/* abi_ver_ns0 */
	put32(p, 0x4c4du);	/* abi_ver_ns1 */
	put32(p, 0);
	put32(p, 0);
	put32(p, n_host_chunks);
	p += 28;
	put16(p, 75);		/* WMI_TLV_TAG_STRUCT_RESOURCE_CONFIG */
	put16(p, 176);
	p += 4;
	for (unsigned i = 0; i < 44; i++) {
		put32(p + i * 4, cfg[i]);
	}
	p += 176;
	put16(p, 18);		/* WMI_TLV_TAG_ARRAY_STRUCT */
	put16(p, n_host_chunks * 20);
	p += 4;
	for (unsigned i = 0; i < n_host_chunks; i++) {
		put16(p, 76);	/* WMI_TLV_TAG_STRUCT_WLAN_HOST_MEMORY_CHUNK */
		put16(p, 16);
		p += 4;
		put32(p, host_chunks[i].req_id);
		put32(p + 4, (uint32_t)host_chunks[i].phys);
		put32(p + 8, host_chunks[i].size);
		put32(p + 12, svc_bit(119) ? (uint32_t)(host_chunks[i].phys >> 32) : 0);
		p += 16;
	}
	return (unsigned)(p - wmi_init_buf);
}

static void
put64(uint8_t *p, uint64_t v)
{
	put32(p, (uint32_t)v);
	put32(p + 4, (uint32_t)(v >> 32));
}

/* HTT setup (ath10k_htt_setup, htt.c; LL/64 tx ops for SNOC): version req,
 * frag-desc bank cfg, rx ring cfg, aggr cfg. Buffers are allocated once and
 * never freed (the rings' rule): the frag bank is 1056 ext descs of 72 B
 * (htt_msdu_ext_desc_64), the rx ring 2048 paddrs + 2048 buffers of 2048 B
 * (HTT_RX_RING_SIZE / HTT_RX_BUF_SIZE). ponytail: no refill logic -- the
 * ring is filled once; fw-written entries surface as rx-ind counts on CE1. */
static uint64_t htt_frag_phys;
static uint8_t *htt_frag_va;
static uint64_t htt_rxring_phys, htt_rxbufs_phys, htt_rxidx_phys;
static uint8_t *htt_rxbufs_va;
static uint64_t htt_txframe_phys;	/* one contig page the tx frag desc points at */
static uint8_t *htt_txframe_va;
#define HTT_TXFRAME_MAX	2048
#define HTT_TXSLOTS	8	/* rotating frame slots + frag descs (stack TX bursts) */
static bool htt_setup_done;

static const char *
htt_setup(void)
{
	uint8_t msg[64];
	vm_offset_t page = 0;
	unsigned i;
	const char *problem;

	if (htt_setup_done) {
		return NULL;
	}
	/* ath10k_htt_h2t_ver_req_msg: hdr type 0 + ver_req pad = 4 B on CE4 */
	bzero(msg, sizeof(msg));
	problem = htc_send_msg(htc_ctx.htt_eid, 4, msg, 4);
	if (problem != NULL) {
		return problem;
	}
	if (!htc_wait(WAIT_HTTPVER, 3000)) {
		return "no HTT version response";
	}
	if (htc_ctx.htt_major != 2 && htc_ctx.htt_major != 3) {
		return "the HTT version is unsupported";
	}
	if (kmem_alloc_contig(kernel_map, &page, 76032, 0, 0, 0,
	    KMA_KOBJECT | KMA_ZERO | KMA_DATA, VM_KERN_MEMORY_IOKIT) != KERN_SUCCESS ||
	    page == 0 || kvtophys(page) == 0) {
		return "the HTT frag bank could not be allocated";
	}
	htt_frag_phys = kvtophys(page);
	htt_frag_va = (uint8_t *)page;
	/* the frames the frag descs point at (mainline: each skb's own data,
	 * not bytes after the HTT desc in the CE4 copy): HTT_TXSLOTS contig
	 * slots, sized for whole ethernet frames the CE4 256 maxlen never
	 * carries. ponytail: rotation only, no tx-completion wait. */
	page = 0;
	if (kmem_alloc_contig(kernel_map, &page, HTT_TXSLOTS * 2048, 0, 0, 0,
	    KMA_KOBJECT | KMA_ZERO | KMA_DATA, VM_KERN_MEMORY_IOKIT) != KERN_SUCCESS ||
	    page == 0 || kvtophys(page) == 0) {
		return "the HTT tx frame buffer could not be allocated";
	}
	htt_txframe_phys = kvtophys(page);
	htt_txframe_va = (uint8_t *)page;
	/* ath10k_htt_send_frag_desc_bank_cfg_64: type 6, 1 bank, desc 72 B,
	 * ids 0..1055 (max_num_pending_tx-1), q_state zero (no peer-flow-control
	 * alloc, htt_tx.c) except record_size 1. */
	bzero(msg, sizeof(msg));
	msg[0] = 6;
	msg[2] = 1;
	msg[3] = 72;
	put64(msg + 4, htt_frag_phys);
	put16(msg + 36, 0);
	put16(msg + 38, 1055);
	msg[60] = 1;
	problem = htc_send_msg(htc_ctx.htt_eid, 4, msg, 64);
	if (problem != NULL) {
		return problem;
	}
	/* ath10k_htt_rx_alloc + _send_rx_ring_cfg_64 */
	page = 0;
	if (kmem_alloc_contig(kernel_map, &page, 2048 * 2048, 0, 0, 0,
	    KMA_KOBJECT | KMA_ZERO | KMA_DATA, VM_KERN_MEMORY_IOKIT) != KERN_SUCCESS ||
	    page == 0 || kvtophys(page) == 0) {
		return "the HTT rx buffers could not be allocated";
	}
	htt_rxbufs_phys = kvtophys(page);
	htt_rxbufs_va = (uint8_t *)page;
	{
		uint8_t *bufs = (uint8_t *)page;
		vm_offset_t ring = 0;

		if (kmem_alloc_contig(kernel_map, &ring, 2048 * 8, 0, 0, 0,
		    KMA_KOBJECT | KMA_ZERO | KMA_DATA, VM_KERN_MEMORY_IOKIT) != KERN_SUCCESS ||
		    ring == 0 || kvtophys(ring) == 0) {
			return "the HTT rx ring could not be allocated";
		}
		htt_rxring_phys = kvtophys(ring);
		for (i = 0; i < 2048; i++) {
			put64((uint8_t *)ring + i * 8, htt_rxbufs_phys + i * 2048);
		}
		FlushPoC_DcacheRegion((vm_offset_t)bufs, 2048 * 2048);
		FlushPoC_DcacheRegion(ring, 2048 * 8);
	}
	page = 0;
	if (kmem_alloc_contig(kernel_map, &page, 4096, 0, 0, 0,
	    KMA_KOBJECT | KMA_ZERO | KMA_DATA, VM_KERN_MEMORY_IOKIT) != KERN_SUCCESS ||
	    page == 0 || kvtophys(page) == 0) {
		return "the HTT rx index could not be allocated";
	}
	htt_rxidx_phys = kvtophys(page);
	/* rx_ring_setup_64: type 2, 1 ring, len 2048, bufsize 2048, all flags,
	 * fw_idx init 0, wcn3990 desc offsets in 4-byte words (htt.c get_offsets) */
	bzero(msg, sizeof(msg));
	msg[0] = 2;
	msg[1] = 1;
	put64(msg + 4, htt_rxidx_phys);
	put64(msg + 12, htt_rxring_phys);
	put16(msg + 20, 2048);
	put16(msg + 22, 2048);
	put16(msg + 24, 0xffff);
	put16(msg + 26, 74);	/* mac80211_hdr (rx_hdr_status) */
	put16(msg + 28, 90);	/* msdu_payload */
	put16(msg + 30, 27);	/* ppdu_start */
	put16(msg + 32, 37);	/* ppdu_end */
	put16(msg + 34, 4);	/* mpdu_start */
	put16(msg + 36, 26);	/* mpdu_end */
	put16(msg + 38, 7);	/* msdu_start */
	put16(msg + 40, 12);	/* msdu_end */
	put16(msg + 42, 1);	/* rx_attention */
	put16(msg + 44, 2);	/* frag_info */
	problem = htc_send_msg(htc_ctx.htt_eid, 4, msg, 48);
	if (problem != NULL) {
		return problem;
	}
	/* ath10k_htt_h2t_aggr_cfg_msg_v2: type 5, ampdu 64, amsdu 3 (defaults) */
	bzero(msg, sizeof(msg));
	msg[0] = 5;
	msg[1] = 64;
	msg[2] = 3;
	problem = htc_send_msg(htc_ctx.htt_eid, 4, msg, 4);
	if (problem != NULL) {
		return problem;
	}
	htt_setup_done = true;
	say("wifi3990: htt: setup done (frag bank %#llx, rx ring %#llx)\n",
	    (unsigned long long)htt_frag_phys, (unsigned long long)htt_rxring_phys);
	return NULL;
}

/* DHCPv4 wire helpers (big-endian; this file's get16/put16 are LE) and the
 * 16-bit one's-complement checksum (cell.c's shape, renamed). */
static unsigned
dhcp_be16(const uint8_t *p)
{
	return (p[0] << 8) | p[1];
}

static uint32_t
dhcp_be32(const uint8_t *p)
{
	return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
	    ((uint32_t)p[2] << 8) | p[3];
}

static void
dhcp_putbe16(uint8_t *p, unsigned v)
{
	p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v;
}

static uint16_t
dhcp_cksum(const uint8_t *data, unsigned length)
{
	uint32_t sum = 0;

	for (unsigned i = 0; i + 1 < length; i += 2) {
		sum += (uint32_t)data[i] << 8 | data[i + 1];
	}
	if (length & 1) {
		sum += (uint32_t)data[length - 1] << 8;
	}
	while (sum >> 16) {
		sum = (sum & 0xffff) + (sum >> 16);
	}
	return (uint16_t)~sum;
}

/* Lease clock in ms (mach_absolute_time, the battery.c/bt_host.c idiom). */
static uint64_t
wifi_now_ms(void)
{
	uint64_t ns;

	absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
	return ns / 1000000;
}

/* DHCP reply parse (RFC 2131): ip points at an IPv4 packet, len its bytes
 * on the wire. Only UDP dst 68, BOOTREPLY, our xid and our chaddr pass;
 * options 53/54/51/1/3/6 are read. OFFER latches the offered yiaddr/server/
 * lease, ACK binds ip/mask/gateway/DNS/lease into the ctx globals (named
 * for the future /dev/hakios-wifi read), NAK latches for the restart. */
static void
dhcp_parse(const uint8_t *ip, unsigned len)
{
	static const uint8_t zeroxid[4] = { 0 };
	unsigned ihl, iplen, avail, mtype = 0, lease = 0;
	const uint8_t *udp, *bp, *opt, *end;
	const uint8_t *srv = NULL, *mask = NULL, *gw = NULL, *dns = NULL, *leasep = NULL;
	unsigned udplen;

	if (len < 20 + 8 + 240 || (ip[0] >> 4) != 4 || ip[9] != 17 ||
	    memcmp(htc_ctx.dhcp_xid, zeroxid, 4) == 0) {
		return;
	}
	ihl = 4 * (ip[0] & 0xf);
	iplen = dhcp_be16(ip + 2);
	if (ihl < 20 || iplen < ihl + 8 || iplen > len) {
		iplen = len;
	}
	udp = ip + ihl;
	if (dhcp_be16(udp + 2) != 68) {
		return;
	}
	udplen = dhcp_be16(udp + 4);
	avail = iplen - ihl - 8;
	if (udplen >= 8 && udplen - 8 < avail) {
		avail = udplen - 8;
	}
	bp = udp + 8;
	if (avail < 240 || bp[0] != 2 || memcmp(bp + 4, htc_ctx.dhcp_xid, 4) != 0 ||
	    memcmp(bp + 28, htc_ctx.mac, 6) != 0 ||
	    bp[236] != 0x63 || bp[237] != 0x82 || bp[238] != 0x53 || bp[239] != 0x63) {
		return;
	}
	opt = bp + 240;
	end = bp + avail;
	while (opt + 2 <= end && *opt != 255) {
		unsigned olen;

		if (*opt == 0) {
			opt++;
			continue;
		}
		olen = opt[1];
		if (opt + 2 + olen > end) {
			break;
		}
		switch (opt[0]) {
		case 53: if (olen >= 1) mtype = opt[2]; break;
		case 54: if (olen >= 4) srv = opt + 2; break;
		case 51: if (olen >= 4) leasep = opt + 2; break;
		case 1:  if (olen >= 4) mask = opt + 2; break;
		case 3:  if (olen >= 4) gw = opt + 2; break;
		case 6:  if (olen >= 4) dns = opt + 2; break;
		}
		opt += 2 + olen;
	}
	htc_ctx.dhcp_rx++;
	if (leasep != NULL) {
		lease = dhcp_be32(leasep);
	}
	if (mtype == 2) {		/* OFFER */
		if (get32(bp + 16) == 0 && srv == NULL) {
			return;
		}
		memcpy(htc_ctx.dhcp_offer_ip, bp + 16, 4);
		if (srv != NULL) {
			memcpy(htc_ctx.dhcp_offer_srv, srv, 4);
		} else {
			memcpy(htc_ctx.dhcp_offer_srv, bp + 20, 4);
		}
		htc_ctx.dhcp_offer_lease = lease;
		htc_ctx.dhcp_offer_seen = true;
		say("wifi: dhcp offer %u.%u.%u.%u srv %u.%u.%u.%u lease %u\n",
		    bp[16], bp[17], bp[18], bp[19],
		    htc_ctx.dhcp_offer_srv[0], htc_ctx.dhcp_offer_srv[1],
		    htc_ctx.dhcp_offer_srv[2], htc_ctx.dhcp_offer_srv[3], lease);
	} else if (mtype == 5) {	/* ACK: bind */
		memcpy(htc_ctx.dhcp_ip, bp + 16, 4);
		if (mask != NULL) {
			memcpy(htc_ctx.dhcp_mask, mask, 4);
		}
		if (gw != NULL) {
			memcpy(htc_ctx.dhcp_gw, gw, 4);
		} else {
			memcpy(htc_ctx.dhcp_gw, bp + 20, 4);
		}
		if (dns != NULL) {
			memcpy(htc_ctx.dhcp_dns, dns, 4);
		}
		if (srv != NULL) {
			memcpy(htc_ctx.dhcp_srv, srv, 4);
		} else {
			memcpy(htc_ctx.dhcp_srv, bp + 20, 4);
		}
		htc_ctx.dhcp_lease_s = lease;
		htc_ctx.dhcp_bound = true;
		htc_ctx.dhcp_ack_seen = true;
		htc_ctx.bound_ms = wifi_now_ms();
		if (htc_ctx.renew_pending) {
			htc_ctx.renew_pending = false;
			htc_ctx.dhcp_active = false;
			say("wifi: dhcp renew %u\n", lease);
		} else {
			say("wifi: dhcp bound %u.%u.%u.%u/%u.%u.%u.%u gw %u.%u.%u.%u dns %u.%u.%u.%u lease %u\n",
			    htc_ctx.dhcp_ip[0], htc_ctx.dhcp_ip[1], htc_ctx.dhcp_ip[2], htc_ctx.dhcp_ip[3],
			    htc_ctx.dhcp_mask[0], htc_ctx.dhcp_mask[1], htc_ctx.dhcp_mask[2], htc_ctx.dhcp_mask[3],
			    htc_ctx.dhcp_gw[0], htc_ctx.dhcp_gw[1], htc_ctx.dhcp_gw[2], htc_ctx.dhcp_gw[3],
			    htc_ctx.dhcp_dns[0], htc_ctx.dhcp_dns[1], htc_ctx.dhcp_dns[2], htc_ctx.dhcp_dns[3],
			    lease);
		}
	} else if (mtype == 6) {	/* NAK */
		htc_ctx.dhcp_nak_seen = true;
		say("wifi: dhcp nak\n");
	}
}

/* In-order RX (ath10k_htt_rx_in_ord_ind, LL): hdr {info, peer le16, vdev,
 * pad, count le16} then count descs64 {paddr64, len le16, fw_desc, pad}.
 * MSDU sits at rx_desc msdu_payload (offset word 90 = byte 360, htt_setup);
 * decap is NATIVE_WIFI (init cfg rx_decap_mode 1): 802.11 hdr padded to 4
 * (ath10k_htt_rx_nwifi_hdrlen), then LLC/SNAP ethertype. An ethernet-shaped
 * MSDU is accepted too. ponytail: no refill/repost of rx buffers, first
 * EAPOL frame kept (the AP sends only msg1 until answered), crypto-param
 * bytes after a protected hdr not skipped (4-way msgs are unprotected). */
static void
rx_in_ord_parse(const uint8_t *p, unsigned plen)
{
	unsigned count, peer, i;

	if (plen < 8) {
		return;
	}
	count = get16(p + 6);
	peer = get16(p + 2);
	for (i = 0; i < count; i++) {
		unsigned off = 8 + i * 12, mlen, avail, eoff = 0, ioff = 0, etype = 0, fc = 0;
		uint64_t paddr;
		const uint8_t *buf;
		bool is_eapol = false, is_data = false, is80211 = false;

		if (off + 12 > plen) {
			break;
		}
		paddr = le64(p + off);
		mlen = get16(p + off + 8);
		htc_ctx.rx_data++;
		if (htc_ctx.rx_data == 1) {
			say("wifi3990: rx data len %u peer %u (first)\n", mlen, peer);
		}
		if (htt_rxbufs_va == NULL || paddr < htt_rxbufs_phys ||
		    paddr >= htt_rxbufs_phys + 2048 * 2048 || mlen == 0) {
			continue;
		}
		buf = htt_rxbufs_va + (unsigned)((paddr - htt_rxbufs_phys) / 2048) * 2048;
		FlushPoC_DcacheRegion((vm_offset_t)buf, 2048);
		buf += 360;	/* msdu_payload offset, words x 4 (htt_setup) */
		avail = mlen > 2048 - 360 ? 2048 - 360 : mlen;
		if (avail >= 24 && ((buf[0] >> 2) & 3) == 2) {	/* 802.11 data */
			unsigned hlen;

			is80211 = true;
			fc = get16(buf);
			hlen = 24 + (((fc >> 4) & 0xf) >= 8 ? 2 : 0) +
			    (((fc & 0x0300) == 0x0300) ? 6 : 0);
			hlen = (hlen + 3) & ~3u;	/* nwifi pad to 4 */
			if (avail >= hlen + 8 && buf[hlen] == 0xaa && buf[hlen + 1] == 0xaa &&
			    buf[hlen + 2] == 3) {
				etype = (buf[hlen + 6] << 8) | buf[hlen + 7];	/* LLC/SNAP */
				ioff = hlen + 8;
				if (etype == 0x888e) {
					eoff = ioff;
					is_eapol = true;
				} else {
					is_data = true;
				}
			}
		} else if (avail >= 14) {	/* ethernet-shaped MSDU */
			etype = (buf[12] << 8) | buf[13];
			ioff = 14;
			if (etype == 0x888e) {
				eoff = 14;
				is_eapol = true;
			} else {
				is_data = true;
			}
		}
		if (is_eapol && !htc_ctx.eapol_have && avail > eoff) {
			htc_ctx.eapol_len = avail - eoff > 512 ? 512 : avail - eoff;
			memcpy(htc_ctx.eapol_buf, buf + eoff, htc_ctx.eapol_len);
			htc_ctx.eapol_have = true;
			htc_ctx.eapol_rx++;
			say("wifi3990: eapol rx len %u\n", htc_ctx.eapol_len);
		}
		/* separation: EAPOL stays queued for lx_wpa; IPv4 goes to the
		 * DHCP client only while it runs; everything else data goes to
		 * the stack once en0 is attached (never before: the exchange
		 * thread owns CE1 until the net.c poll thread takes it). */
		if (is_data && etype == 0x0800 && htc_ctx.dhcp_active) {
			dhcp_parse(buf + ioff, avail - ioff);
		}
		if (is_data && htc_ctx.ifnet_attached &&
		    !(htc_ctx.dhcp_active && etype == 0x0800)) {
			if (etype == 0x86dd) {	/* IPv6: pass-through (BSD stack owns it) */
				unsigned n = ++htc_ctx.if_v6_rx;

				if (n <= 4) {
					say("wifi: ipv6 rx %u len %u\n", n, avail - ioff);
				}
			}
			wifi_if_input(buf, avail, ioff, etype, fc, is80211);
		}
	}
}

/* Data frame (ath10k_htt_tx_64): the CE4 copy is only HTC hdr + HTT
 * TX_FRM + tx_desc_64 (28 B, inside CE4's 256 src_sz_max); the frame itself
 * sits in the contig tx-frame page and frag-desc[0] of ext_desc_64[0] in
 * the bank points at it (mainline: the frag points at the skb data, the CE
 * copy never carried it). This lifts the frame cap to HTT_TXFRAME_MAX --
 * a DHCP discover at ~300 B never fit the old contiguous 228 B. flags0/
 * pkt_type and peerid are the caller's (ethernet 0x40 for EAPOL/IP, RAW+
 * MAC_HDR 0x01 for the nullfunc). ponytail: msdu id always 0, one frame
 * in flight at a time (poll sends are serial here). */
static const char *
htt_tx_frame(const uint8_t *frame, unsigned flen, unsigned flags0, unsigned peerid,
    unsigned *idx_out)
{
	static uint8_t buf[28];
	static unsigned tx_slot;
	uint8_t *p = buf;
	uint8_t *frag;
	unsigned slot = tx_slot;

	tx_slot = (tx_slot + 1) % HTT_TXSLOTS;
	if (!htt_setup_done || htt_txframe_va == NULL) {
		return "HTT is not set up";
	}
	if (flen == 0 || flen > HTT_TXFRAME_MAX) {
		return "the data frame is too large";
	}
	*idx_out = ce_wr_index[4];
	/* frame slot + frags[0] of this slot's ext_desc at bank+slot*72+24 */
	memcpy(htt_txframe_va + slot * 2048, frame, flen);
	FlushPoC_DcacheRegion((vm_offset_t)(htt_txframe_va + slot * 2048), flen);
	frag = htt_frag_va + slot * 72 + 24;
	put32(frag, (uint32_t)(htt_txframe_phys + slot * 2048));
	put16(frag + 4, (unsigned)((htt_txframe_phys + slot * 2048) >> 32));
	put16(frag + 6, flen);
	FlushPoC_DcacheRegion((vm_offset_t)htt_frag_va, 72 * HTT_TXSLOTS);

	memset(buf, 0, sizeof(buf));
	p[0] = (uint8_t)htc_ctx.htt_eid;
	p[1] = 0;		/* HTT ep is creditless: flags 0 (tx_64) */
	put16(p + 2, 1 + 19);	/* HTC length: HTT payload, frame rides the frag */
	p[4] = 0;
	p[5] = htc_seq[htc_ctx.htt_eid]++;
	p[6] = p[7] = 0;
	p += 8;
	*p++ = 1;		/* HTT_H2T_MSG_TYPE_TX_FRM */
	*p++ = (uint8_t)flags0;
	put16(p, 1u << 11);		/* flags1: POSTPONED; vdev 0, tid 0 */
	put16(p + 2, flen);		/* len */
	put16(p + 4, slot);		/* id = this slot's msdu id */
	put64(p + 6, htt_frag_phys + slot * 72);	/* frags_paddr: ext_desc[slot] */
	put16(p + 14, peerid);		/* peerid, freq pad zero */
	p += 19;
	return htif_send(4, buf, (unsigned)(p - buf)) == NULL ? NULL :
	    "the data frame could not be sent";
}

/* QoS nullfunc to the AP (ieee80211_nullfunc_get, mac80211/tx.c: data type,
 * QoS null subtype when the AP is WME -- we claim qos ctrl 7 as there, ToDS,
 * addr1=addr3=AP, addr2=self), RAW+MAC_HDR through htt_tx_frame to the
 * mapped peer. The post-vdev-up data-plane proof: no invented ARP target. */
static const char *
htt_null_tx(void)
{
	static uint8_t frame[26];
	unsigned idx;
	const char *problem;

	memset(frame, 0, sizeof(frame));
	put16(frame, 0x01c8);		/* toDS | QoS-null subtype | DATA */
	memcpy(frame + 4, htc_ctx.ap_bssid, 6);	/* addr1 */
	memcpy(frame + 10, htc_ctx.mac, 6);	/* addr2 */
	memcpy(frame + 16, htc_ctx.ap_bssid, 6);	/* addr3 */
	put16(frame + 24, 7);		/* qos_ctrl (AC_VO, as nullfunc_get) */
	problem = htt_tx_frame(frame, 26, 0x01, htc_ctx.peer_id_map, &idx);
	if (problem != NULL) {
		return problem;
	}
	say("wifi3990: null data tx peer %u len 26 desc %u\n", htc_ctx.peer_id_map, idx);
	return NULL;
}

/* EAPOL reply (lx_80211.c handshake_message): ethernet frame to the AP,
 * ethertype 0x888e, payload the lx_wpa reply. */
static const char *
htt_eapol_tx(const uint8_t *eapol, unsigned len, unsigned *idx_out)
{
	static uint8_t frame[228];

	if (14 + len > sizeof(frame)) {
		return "the EAPOL reply is too large";
	}
	memcpy(frame, htc_ctx.ap_bssid, 6);	/* dst */
	memcpy(frame + 6, htc_ctx.mac, 6);	/* src */
	frame[12] = 0x88;
	frame[13] = 0x8e;
	memcpy(frame + 14, eapol, len);
	return htt_tx_frame(frame, 14 + len, 0x40, htc_ctx.peer_id_map, idx_out);
}

/* DHCPv4 client, driver-local (no client exists in-tree to call: cell.c is a
 * DHCP *server* for the tethered host; no dhclient/dhcpcd/udhcpc anywhere).
 * DISCOVER broadcast (RFC 2131 BOOTP fixed fields: op/htype/hlen, xid,
 * broadcast flag, chaddr=our MAC, cookie; options 53 msgtype, 55 PRL
 * 1/3/6 = mask/router/DNS), OFFER parsed in dhcp_parse, REQUEST with
 * options 50/54, ACK binds the lease. xid from read_random (the lx_wpa
 * own_nonce idiom). Bounded like the auth retries: 3 sends x 1000 ms poll
 * per phase, 3 NAK restarts -- then soft fail: the association and keys
 * stay up, only the lease is missing. STOP at bound: no userland
 * interface/route (next scope reads the dhcp_* globals). ponytail: no
 * decline/release; renewal at T1 lives in wifi_lease_tick (poll
 * thread), expiry falls back to these DISCOVER rounds. */
static const char *
dhcp_send(unsigned mtype, bool renew)
{
	uint8_t *f = htc_ctx.dhcp_pkt;
	uint8_t *ip = f + 14, *udp = ip + 20, *bp = udp + 8, *opt;
	unsigned idx, paylen;

	memset(f, 0, sizeof(htc_ctx.dhcp_pkt));
	memset(f, 0xff, 6);			/* dst broadcast */
	memcpy(f + 6, htc_ctx.mac, 6);		/* src */
	f[12] = 0x08; f[13] = 0x00;		/* ethertype IPv4 */
	ip[0] = 0x45;				/* v4, ihl 20 */
	dhcp_putbe16(ip + 4, dhcp_be16(htc_ctx.dhcp_xid + 2));
	ip[8] = 64;				/* ttl */
	ip[9] = 17;				/* UDP */
	memset(ip + 12, 0, 4);			/* src 0.0.0.0 (renew: our lease) */
	memset(ip + 16, 0xff, 4);		/* dst broadcast (renew: the server) */
	if (renew) {
		memcpy(ip + 12, htc_ctx.dhcp_ip, 4);
		memcpy(ip + 16, htc_ctx.dhcp_srv, 4);
	}
	dhcp_putbe16(udp, 68);			/* sport */
	dhcp_putbe16(udp + 2, 67);		/* dport */
	/* UDP checksum zero: legal for IPv4 */
	bp[0] = 1;				/* BOOTREQUEST */
	bp[1] = 1;				/* htype ethernet */
	bp[2] = 6;				/* hlen */
	memcpy(bp + 4, htc_ctx.dhcp_xid, 4);
	dhcp_putbe16(bp + 10, 0x8000);		/* flags: broadcast reply */
	memcpy(bp + 28, htc_ctx.mac, 6);	/* chaddr */
	if (renew) {
		memcpy(bp + 12, htc_ctx.dhcp_ip, 4);	/* ciaddr: the lease renewed */
	}
	bp[236] = 0x63; bp[237] = 0x82; bp[238] = 0x53; bp[239] = 0x63;
	opt = bp + 240;
	*opt++ = 53; *opt++ = 1; *opt++ = (uint8_t)mtype;
	if (mtype == 3) {			/* REQUEST: the offered address + server */
		*opt++ = 50; *opt++ = 4;
		memcpy(opt, renew ? htc_ctx.dhcp_ip : htc_ctx.dhcp_offer_ip, 4); opt += 4;
		*opt++ = 54; *opt++ = 4;
		memcpy(opt, renew ? htc_ctx.dhcp_srv : htc_ctx.dhcp_offer_srv, 4); opt += 4;
	}
	*opt++ = 55; *opt++ = 3; *opt++ = 1; *opt++ = 3; *opt++ = 6;
	*opt++ = 255;
	paylen = (unsigned)(opt - bp);
	dhcp_putbe16(udp + 4, 8 + paylen);
	dhcp_putbe16(ip + 2, 20 + 8 + paylen);
	dhcp_putbe16(ip + 10, dhcp_cksum(ip, 20));
	return htt_tx_frame(f, 42 + paylen, 0x40, htc_ctx.peer_id_map, &idx);
}

static void
dhcp_client(void)
{
	unsigned round, tries;

	htc_ctx.dhcp_active = true;	/* replies are ours while this runs */
	for (round = 0; round < 3 && !htc_ctx.dhcp_bound; round++) {
		do {
			read_random(htc_ctx.dhcp_xid, 4);
		} while (htc_ctx.dhcp_xid[0] == 0 && htc_ctx.dhcp_xid[1] == 0 &&
		    htc_ctx.dhcp_xid[2] == 0 && htc_ctx.dhcp_xid[3] == 0);
		htc_ctx.dhcp_offer_seen = htc_ctx.dhcp_ack_seen = htc_ctx.dhcp_nak_seen = false;
		for (tries = 0; tries < 3 && !htc_ctx.dhcp_offer_seen && !htc_ctx.dhcp_nak_seen; tries++) {
			if (dhcp_send(1, false) != NULL) {
				say("wifi: dhcp fail\n");
				htc_ctx.dhcp_active = false;
				return;
			}
			say("wifi: dhcp discover xid %02x%02x%02x%02x\n",
			    htc_ctx.dhcp_xid[0], htc_ctx.dhcp_xid[1],
			    htc_ctx.dhcp_xid[2], htc_ctx.dhcp_xid[3]);
			htc_wait(WAIT_DHCP, 1000);
		}
		if (htc_ctx.dhcp_nak_seen) {
			say("wifi: dhcp restart %u\n", round + 1);
			continue;
		}
		if (!htc_ctx.dhcp_offer_seen) {
			break;
		}
		htc_ctx.dhcp_offer_seen = htc_ctx.dhcp_ack_seen = htc_ctx.dhcp_nak_seen = false;
		for (tries = 0; tries < 3 && !htc_ctx.dhcp_ack_seen && !htc_ctx.dhcp_nak_seen; tries++) {
			if (dhcp_send(3, false) != NULL) {
				say("wifi: dhcp fail\n");
				htc_ctx.dhcp_active = false;
				return;
			}
			say("wifi: dhcp request %u.%u.%u.%u srv %u.%u.%u.%u\n",
			    htc_ctx.dhcp_offer_ip[0], htc_ctx.dhcp_offer_ip[1],
			    htc_ctx.dhcp_offer_ip[2], htc_ctx.dhcp_offer_ip[3],
			    htc_ctx.dhcp_offer_srv[0], htc_ctx.dhcp_offer_srv[1],
			    htc_ctx.dhcp_offer_srv[2], htc_ctx.dhcp_offer_srv[3]);
			htc_wait(WAIT_DHCP, 1000);
		}
		if (htc_ctx.dhcp_ack_seen) {
			htc_ctx.stage = WIFI_STAGE_BOUND;
			htc_ctx.dhcp_active = false;
			return;		/* bound token printed by dhcp_parse */
		}
		if (htc_ctx.dhcp_nak_seen) {
			say("wifi: dhcp restart %u\n", round + 1);
			continue;
		}
		break;
	}
	htc_ctx.dhcp_active = false;
	say("wifi: dhcp fail\n");
}

/* ---- /dev/hakios-wifi + the en0 link (sys/board/net.h) -------------------
 *
 * The node is made at vdev-up (the exchange calls wifi_node_make() right
 * after wmi_peer_assoc_up): absent before, like the GPU node's fail-soft
 * refusal. read() is one-shot at offset 0 (board/torch.c's idiom): a
 * snapshot struct copied out with uiomove. write() only drains and counts
 * -- no verb is safe yet: a restart would have to transmit from an
 * arbitrary thread while the poll thread owns CE1 and net_output owns TX
 * serialization; when one is added it goes through the CE1 owner.
 * ponytail: this struct is the ABI; userspace copies its layout verbatim.
 */
struct hakios_wifi_state {
	uint32_t stage;			/* WIFI_STAGE_* */
	uint32_t flags;			/* 1 joined, 2 keys, 4 dhcp bound, 8 ifnet */
	uint8_t ssid[33];		/* chosen AP's SSID, NUL-padded */
	uint8_t bssid[6];
	uint8_t mac[6];			/* the ready MAC */
	uint8_t ip[4], mask[4], gw[4], dns[4];
	uint32_t lease_s;
	int32_t rssi_dbm;		/* chosen AP's beacon rssi (scan) */
	uint32_t aid;
	uint32_t freq;			/* MHz */
	uint32_t if_rx, if_tx;
};

static unsigned wifi_write_seen;
static uint64_t wifi_write_bytes;

static int
wifi_open(__unused dev_t dev, __unused int flags, __unused int type, __unused struct proc *p)
{
	return 0;
}

static int
wifi_read(__unused dev_t dev, struct uio *uio, __unused int ioflag)
{
	struct hakios_wifi_state st;

	if (uio_offset(uio) != 0) {
		return 0;		/* (the snapshot once: torch.c's read) */
	}
	memset(&st, 0, sizeof(st));
	st.stage = htc_ctx.stage;
	st.flags = (htc_ctx.stage >= WIFI_STAGE_ASSOC ? 1 : 0) |
	    (htc_ctx.keys_installed ? 2 : 0) | (htc_ctx.dhcp_bound ? 4 : 0) |
	    (htc_ctx.ifnet_attached ? 8 : 0);
	memcpy(st.ssid, htc_ctx.ap_ssid, htc_ctx.ap_ssid_len);
	memcpy(st.bssid, htc_ctx.ap_bssid, 6);
	memcpy(st.mac, htc_ctx.mac, 6);
	memcpy(st.ip, htc_ctx.dhcp_ip, 4);
	memcpy(st.mask, htc_ctx.dhcp_mask, 4);
	memcpy(st.gw, htc_ctx.dhcp_gw, 4);
	memcpy(st.dns, htc_ctx.dhcp_dns, 4);
	st.lease_s = htc_ctx.dhcp_lease_s;
	st.rssi_dbm = htc_ctx.ap_rssi;
	st.aid = htc_ctx.assoc_aid;
	st.freq = htc_ctx.ap_freq;
	st.if_rx = htc_ctx.if_rx;
	st.if_tx = htc_ctx.if_tx;
	return uiomove((caddr_t)&st, (int)(sizeof(st) < (size_t)uio_resid(uio) ? sizeof(st) : (size_t)uio_resid(uio)), uio);
}

static int
wifi_write(__unused dev_t dev, struct uio *uio, __unused int ioflag)
{
	uint8_t sink[64];
	int error = 0;

	while (uio_resid(uio) > 0) {	/* drain only: no verb touches the radio */
		unsigned n = (unsigned)uio_resid(uio) < sizeof(sink) ?
		    (unsigned)uio_resid(uio) : sizeof(sink);

		if ((error = uiomove((caddr_t)sink, (int)n, uio)) != 0) {
			return error;
		}
		wifi_write_bytes += n;
	}
	if (++wifi_write_seen == 1) {
		say("wifi3990: /dev/hakios-wifi write drained (%llu bytes so far)\n",
		    (unsigned long long)wifi_write_bytes);
	}
	return 0;
}

static const struct cdevsw wifi_cdevsw = {
	.d_open = wifi_open, .d_close = wifi_open, .d_read = wifi_read, .d_write = wifi_write,
	.d_ioctl = eno_ioctl, .d_stop = eno_stop, .d_reset = eno_reset, .d_select = eno_select,
	.d_mmap = eno_mmap, .d_strategy = eno_strat, .d_type = 0
};

static bool wifi_node_made;

static void
wifi_node_make(void)
{
	int major;

	if (wifi_node_made) {
		return;
	}
	major = cdevsw_add(-1, &wifi_cdevsw);
	wifi_node_made = major >= 0 && devfs_make_node(makedev(major, 0), DEVFS_CHAR,
	    UID_ROOT, GID_WHEEL, 0666, "hakios-wifi") != NULL;
	if (wifi_node_made) {
		say("wifi3990: /dev/hakios-wifi made (stage %u)\n", htc_ctx.stage);
	} else {
		say("wifi3990: /dev/hakios-wifi cannot be made\n");
	}
}

/* The en0 link (board/net.c's hakios_net_link_t, the seam built for radios:
 * "a radio whose frames are 802.11 converts in its driver", sys/board/
 * net.h). net.c names the interface en<unit> at ETHERMTU (1500, as
 * ath10k's default); unit 0 is the radio's (en1 is the modem's, cell.c).
 * Transmit is serialized by net.c's tx_lock; the poll runs on net.c's own
 * thread, which becomes CE1's owner once attached. EAPOL and the DHCP
 * client's replies never reach here (rx_in_ord_parse keeps them). */
static bool
wifi_if_transmit(mbuf_t packet, size_t length)
{
	static uint8_t frame[HAKIOS_NET_FRAME_MAX];
	unsigned idx;

	if (length < 14 || length > HAKIOS_NET_FRAME_MAX ||
	    mbuf_copydata(packet, 0, length, frame) != 0) {
		return false;
	}
	if (htt_tx_frame(frame, (unsigned)length, 0x40, htc_ctx.peer_id_map, &idx) != NULL) {
		return false;
	}
	htc_ctx.if_tx++;
	if (frame[12] == 0x86 && frame[13] == 0xdd) {	/* IPv6: pass-through */
		unsigned n = ++htc_ctx.if_v6_tx;

		if (n <= 4) {
			say("wifi: ipv6 tx %u len %u\n", n, (unsigned)length);
		}
	}
	return true;
}

static const char *wmi_vdev_create_start(void);
static const char *wmi_peer_create(void);
static const char *wmi_peer_assoc_up(void);
static const char *wpa_handshake(void);
static const char *htt_auth(void);
static const char *htt_assoc_req(void);
static void wmi_vdev_delete(void);
static const char *wmi_scan(void);
static void wifi_roam(void);
static const char *wmi_vdev_set_param(uint32_t param, uint32_t value);
static const char *wmi_set_psmode(uint32_t mode);

/* Lease renewal at T1 (0.5x lease, RFC 2131): unicast REQUEST to the
 * server (IP dst + option 54; the ethernet dst stays broadcast -- the
 * server's MAC is unknown without ARP, and flooded delivery reaches it).
 * ACK extends via dhcp_parse's renew token; NAK or expiry at the full
 * lease falls back to dhcp_client's bounded DISCOVER rounds. Retransmit
 * every 5 s while pending. Poll-thread only, like the reconnect. */
static void
wifi_renew_send(uint64_t now)
{
	const char *problem;

	do {
		read_random(htc_ctx.dhcp_xid, 4);
	} while (htc_ctx.dhcp_xid[0] == 0 && htc_ctx.dhcp_xid[1] == 0 &&
	    htc_ctx.dhcp_xid[2] == 0 && htc_ctx.dhcp_xid[3] == 0);
	htc_ctx.dhcp_active = true;
	htc_ctx.renew_pending = true;
	htc_ctx.renew_sent_ms = now;
	htc_ctx.dhcp_ack_seen = htc_ctx.dhcp_nak_seen = false;
	problem = dhcp_send(3, true);
	if (problem != NULL) {
		say("wifi: dhcp renew failed: %s\n", problem);
		htc_ctx.dhcp_active = false;
		htc_ctx.renew_pending = false;
		return;
	}
	say("wifi: dhcp renew-request srv %u.%u.%u.%u\n", htc_ctx.dhcp_srv[0],
	    htc_ctx.dhcp_srv[1], htc_ctx.dhcp_srv[2], htc_ctx.dhcp_srv[3]);
}

static void
wifi_lease_tick(void)
{
	uint64_t now = wifi_now_ms(), lease_ms = (uint64_t)htc_ctx.dhcp_lease_s * 1000;

	if (lease_ms == 0) {
		return;
	}
	if (htc_ctx.renew_pending && htc_ctx.dhcp_nak_seen) {
		say("wifi: dhcp renew nak, rediscover\n");
		htc_ctx.renew_pending = false;
		htc_ctx.dhcp_bound = false;
		dhcp_client();
		return;
	}
	if (now >= htc_ctx.bound_ms + lease_ms) {
		say("wifi: dhcp lease expired\n");
		htc_ctx.renew_pending = false;
		htc_ctx.dhcp_bound = false;
		dhcp_client();
		return;
	}
	if (htc_ctx.renew_pending) {
		if (now - htc_ctx.renew_sent_ms >= 5000) {
			wifi_renew_send(now);
		}
		return;
	}
	if (now >= htc_ctx.bound_ms + lease_ms / 2) {
		wifi_renew_send(now);
	}
}

static void ap_ssid_text(char *dst);	/* defined below (mgmt-rx AP store) */

/* One join attempt against the stored ap_* (create -> peer -> auth ->
 * assoc x3 -> peer-assoc/up -> keys): the old wifi_reconnect round body,
 * minus the vdev delete (callers delete first: reconnect per round,
 * roam before its scan). Returns NULL on join, else the problem text. */
static const char *
wifi_join_attempt(void)
{
	const char *problem;
	unsigned assoc_tries;

	htc_ctx.auth_seen = htc_ctx.assoc_seen = false;
	htc_ctx.vdev_started = htc_ctx.peer_mapped = false;
	problem = wmi_vdev_create_start();
	if (problem == NULL) {
		problem = wmi_peer_create();
	}
	if (problem == NULL) {
		problem = htt_auth();
	}
	if (problem == NULL) {
		for (assoc_tries = 0; assoc_tries < 3 && !htc_ctx.assoc_seen; assoc_tries++) {
			problem = htt_assoc_req();
			if (problem != NULL) {
				break;
			}
			htc_wait(WAIT_ASSOCPOLL, 1000);
		}
		if (problem == NULL && !htc_ctx.assoc_seen) {
			problem = "no association response";
		}
	}
	if (problem == NULL && htc_ctx.assoc_status != 0) {
		problem = "association was refused";
	}
	if (problem == NULL) {
		htc_ctx.stage = WIFI_STAGE_ASSOC;
		say("wifi3990: assoc aid %u status %u\n", htc_ctx.assoc_aid, htc_ctx.assoc_status);
		problem = wmi_peer_assoc_up();
	}
	if (problem == NULL) {
		htc_ctx.stage = WIFI_STAGE_UP;
		if (radio_board != NULL && radio_board->wifi.sta_ps) {
			/* STA power save (board wifi{} sta_ps, default off:
			 * mainline enables when mac80211 ps is on --
			 * ath10k_mac_vif_setup_ps sets params then mode;
			 * we send the two fully-sourced pieces: LISTEN_
			 * INTERVAL (TLV param 4) = 1 (mainline STA
			 * workaround, mac.c listen_intval helper: fw
			 * unstable at 5) and PS MODE = ENABLED (1).
			 * INACTIVITY_TIME (param 3) skipped: its value
			 * derives from dynamic_ps_timeout / beacon_int,
			 * neither sourced here -- firmware default stands.
			 * Soft-fail: PS is an optimization, never a
			 * join failure (disclosed deviation). */
			problem = wmi_vdev_set_param(4, 1);
			if (problem == NULL) {
				problem = wmi_set_psmode(1);
			}
			if (problem != NULL) {
				say("wifi: power mode set failed: %s\n", problem);
			} else {
				say("wifi: power mode 1 listen 1\n");
			}
			problem = NULL;
		}
		if (htc_ctx.wpa_mode) {
			problem = wpa_handshake();
		}
	}
	return problem;
}

/* Reconnect after deauth/disassoc, on net.c's poll thread (CE1's owner
 * post-attach, so no second drainer races it; the en0 link is down, so
 * net_output refuses TX meanwhile). Rounds bounded as mlme:
 * IEEE80211_ASSOC_MAX_TRIES 3 (mlme.c). Each round: vdev delete (0x5002,
 * CE3-ordered ahead of the recreate), auth -> assoc -> peer-assoc ->
 * vdev-up -> keys -> DHCP, then link-on. Give-up token; never past cap.
 * Exhaustion hands off to wifi_roam (rescan + rejoin), still bounded. */
static void
wifi_reconnect(void)
{
	const char *problem;
	unsigned round;
	bool ok = false;

	htc_ctx.deauth_seen = false;
	htc_ctx.reconnecting = true;
	for (round = 1; round <= 3 && !ok; round++) {
		say("wifi: reconnect round %u\n", round);
		wmi_vdev_delete();
		problem = wifi_join_attempt();
		if (problem != NULL) {
			say("wifi: reconnect round %u failed: %s\n", round, problem);
			continue;
		}
		ok = true;
	}
	if (!ok) {
		say("wifi: reconnect give up after 3 rounds\n");
		say("wifi: roam trigger reconnect exhausted\n");
		wifi_roam();
		htc_ctx.reconnecting = false;
		return;
	}
	htc_ctx.reconnecting = false;
	dhcp_client();		/* bound lease (soft fail keeps assoc+keys) */
	say("wifi: reconnected round %u\n", round - 1);
	hakios_net_link_state_unit(0, true);	/* link-on again (net.c KEV) */
}

/* Rescan-roam after reconnect exhaustion (poll thread, link down).
 * Selection reuses the mgmt-rx AP store verbatim: wpa_mode keeps only
 * privacy+RSN APs whose SSID matches the board ssid (profile first),
 * open mode keeps named open APs; strongest rssi wins either way --
 * the same policy as the initial scan. Trigger (b), low-rssi roam,
 * not taken: ap_rssi is a scan-time snapshot and no post-assoc rssi
 * sample source exists in this driver (CE1 data path carries none;
 * the tree's sourced threshold idiom, apple80211.c wifi_rssi_
 * threshold default -80 dBm, has no sample stream to judge here).
 * Attempts capped at 2 (judged; no tree roam-attempt quote -- the
 * fw roam_offload cfg counts are profiles, not attempts, and fw
 * roam offload itself stays out of scope). Cooldown 60 s between
 * roam episodes (judged; no tree roam-delay idiom): a flapping AP
 * cannot spin scan loops, and a hit cooldown leaves the link down
 * until the next deauth episode re-arms reconnect. */
static void
wifi_roam(void)
{
	const char *problem;
	unsigned attempt;
	uint64_t now = wifi_now_ms();

	if (htc_ctx.roam_last_ms != 0 && now - htc_ctx.roam_last_ms < 60000) {
		say("wifi: roam trigger cooldown: last roam %u s ago\n",
		    (unsigned)((now - htc_ctx.roam_last_ms) / 1000));
		return;
	}
	htc_ctx.roam_last_ms = now;
	for (attempt = 1; attempt <= 2; attempt++) {
		char text[33];

		wmi_vdev_delete();	/* scan vdev-less, as the initial scan was */
		htc_ctx.ap_have = false;
		htc_ctx.ap_candidates = 0;
		htc_ctx.ap_printed = 0;
		htc_ctx.scan_done = false;
		htc_ctx.scan_events = 0;
		problem = wmi_scan();
		if (problem == NULL && !htc_wait(WAIT_SCANDONE, 21000)) {
			problem = "no scan complete event";
		}
		say("wifi: roam scan candidates %u\n", htc_ctx.ap_candidates);
		if (problem == NULL && !htc_ctx.ap_have) {
			problem = htc_ctx.wpa_mode ?
			    "no WPA access point matching the configured ssid in the scan" :
			    "no open access point found in the scan";
		}
		if (problem != NULL) {
			say("wifi: roam attempt %u failed: %s\n", attempt, problem);
			continue;
		}
		ap_ssid_text(text);
		say("wifi: roam to %s ch %u rssi %d\n", text, htc_ctx.ap_freq, htc_ctx.ap_rssi);
		problem = wifi_join_attempt();
		if (problem != NULL) {
			say("wifi: roam attempt %u failed: %s\n", attempt, problem);
			continue;
		}
		dhcp_client();	/* bound lease (soft fail keeps assoc+keys) */
		say("wifi: roamed attempt %u\n", attempt);
		hakios_net_link_state_unit(0, true);	/* link-on again (net.c KEV) */
		return;
	}
	say("wifi: roam give up after 2 attempts\n");	/* link stays off, driver alive */
}

/* CE1/CE2 interrupts (board wifi{} ce-irqs: the icnss node's GIC lines,
 * SPI 415/416 for CE1/CE2 in DT index order, LEVEL_HIGH -- sdm845.dtsi
 * wifi@18800000; mainline ath10k_snoc_get_ce_id_from_irq maps DT index
 * to ce_id). The handler mirrors ath10k_snoc_per_engine_handler: read
 * the pipe status, mask the pipe's copy-complete (host_ie +0x2c bit0)
 * and error (+0x34, err_mask 0x3e0) interrupts, set the wake flag --
 * no drain here. The poll thread (our napi) clears status (write
 * cc|wm 0x1f to +0x30, ath10k_ce_per_engine_service's clear-before-
 * handling), drains CE1+CE2, then re-enables copy-complete
 * (ath10k_ce_enable_interrupt's adjust; error stays masked, as
 * mainline's adjust never re-enables it). Shape follows gpu_irq_up/
 * gpu_irq_down (adreno.c): masked attach, first arrivals said, rest
 * counted, attach failure falls back to polling. */
extern kern_return_t gic_v3_spi_attach(uint32_t intid, bool edge, void (*handler)(void *context, uint32_t intid), void *context); /* bt_wcn6750.c:56 */
extern void gic_v3_spi_detach(uint32_t intid);      /* bt_wcn6750.c:57 */
extern void gic_v3_spi_mask(uint32_t intid);        /* bt_wcn6750.c:58 */
extern void gic_v3_spi_unmask(uint32_t intid);      /* bt_wcn6750.c:59 */

static void
wifi_ce_irq_handler(__unused void *context, uint32_t intid)
{
	unsigned pipe = intid == htc_ctx.ce2_intid ? 2 : 1;
	uint32_t base = ce_pipe_base(pipe);
	uint32_t src = rd(base + 0x30);	/* host wm/cc status (wcn3990_wm_reg.addr) */
	unsigned n;

	wr(base + 0x2c, rd(base + 0x2c) & ~1u);	/* host_ie copy-complete off */
	wr(base + 0x34, rd(base + 0x34) & ~0x3e0u);	/* misc error interrupts off */
	n = __atomic_add_fetch(&htc_ctx.ce_irq_count, 1, __ATOMIC_SEQ_CST);
	__atomic_store_n(&htc_ctx.ce_wake, true, __ATOMIC_SEQ_CST);
	if (n <= 4) {
		say("wifi: ce irq %u src %08x pipe %u\n", n, src, pipe);
	}
}

static void
wifi_ce_service_clear(void)
{
	wr(ce_pipe_base(1) + 0x30, 0x1fu);	/* cc|wm (0x01|0x1e): clear both pipes */
	wr(ce_pipe_base(2) + 0x30, 0x1fu);
	__atomic_store_n(&htc_ctx.ce_wake, false, __ATOMIC_SEQ_CST);
}

static void
wifi_ce_service_enable(void)
{
	for (unsigned pipe = 1; pipe <= 2; pipe++) {
		uint32_t base = ce_pipe_base(pipe);

		wr(base + 0x2c, rd(base + 0x2c) | 1u);	/* host_ie copy-complete on */
	}
}

static void
wifi_ce_irq_up(void)
{
	bool ok1, ok2;

	if (radio_board == NULL || (radio_board->wifi.ce_irqs[0] == 0 && radio_board->wifi.ce_irqs[1] == 0)) {
		return;		/* no profile lines: pure poll, unchanged */
	}
	htc_ctx.ce1_intid = 32 + radio_board->wifi.ce_irqs[0];
	htc_ctx.ce2_intid = 32 + radio_board->wifi.ce_irqs[1];
	ok1 = gic_v3_spi_attach(htc_ctx.ce1_intid, false, wifi_ce_irq_handler, NULL) == KERN_SUCCESS;
	ok2 = gic_v3_spi_attach(htc_ctx.ce2_intid, false, wifi_ce_irq_handler, NULL) == KERN_SUCCESS;
	if (!ok1 || !ok2) {
		if (ok1) {
			gic_v3_spi_mask(htc_ctx.ce1_intid);
			gic_v3_spi_detach(htc_ctx.ce1_intid);
		}
		if (ok2) {
			gic_v3_spi_mask(htc_ctx.ce2_intid);
			gic_v3_spi_detach(htc_ctx.ce2_intid);
		}
		say("wifi: ce irqs (%u, %u) could not be had: polling\n",
		    htc_ctx.ce1_intid, htc_ctx.ce2_intid);
		return;
	}
	gic_v3_spi_mask(htc_ctx.ce1_intid);	/* (quiet until the CE IE below is set) */
	gic_v3_spi_mask(htc_ctx.ce2_intid);
	wifi_ce_service_enable();
	htc_ctx.ce_irq_up = true;
	gic_v3_spi_unmask(htc_ctx.ce1_intid);
	gic_v3_spi_unmask(htc_ctx.ce2_intid);
	say("wifi: ce irqs attached (ce1 intid %u, ce2 intid %u): handler wakes poll, polling fallback\n",
	    htc_ctx.ce1_intid, htc_ctx.ce2_intid);
}

static void
wifi_ce_irq_down(void)
{
	if (!htc_ctx.ce_irq_up) {
		return;
	}
	gic_v3_spi_mask(htc_ctx.ce1_intid);
	gic_v3_spi_mask(htc_ctx.ce2_intid);
	for (unsigned pipe = 1; pipe <= 2; pipe++) {	/* mainline disable_interrupt */
		uint32_t base = ce_pipe_base(pipe);

		wr(base + 0x2c, rd(base + 0x2c) & ~1u);
		wr(base + 0x34, rd(base + 0x34) & ~0x3e0u);
	}
	gic_v3_spi_detach(htc_ctx.ce1_intid);
	gic_v3_spi_detach(htc_ctx.ce2_intid);
	htc_ctx.ce_irq_up = false;
	say("wifi: ce irqs detached\n");
}

static unsigned
wifi_if_poll(void)
{
	unsigned before = htc_ctx.if_rx;
	bool heartbeat = (++htc_ctx.ce_poll_count % 100) == 0;	/* ~1 s lost-edge cover */

	if (!htc_ctx.ce_irq_up || __atomic_load_n(&htc_ctx.ce_wake, __ATOMIC_SEQ_CST) || heartbeat) {
		const uint8_t *buf;
		unsigned n;

		if (htc_ctx.ce_irq_up) {
			wifi_ce_service_clear();
		}
		ce1_drain();	/* the interface thread is CE1's owner from here on */
		while ((n = ce_rx_next(&ce_dst[1], &buf)) > 0) {	/* CE2: mgmt-rx (deauth) */
			htc_rx_ce2(buf, n);
			ce_rx_post(&ce_dst[1]);
		}
		if (htc_ctx.ce_irq_up) {
			wifi_ce_service_enable();
		}
	}
	if (htc_ctx.deauth_seen && htc_ctx.ifnet_attached && !htc_ctx.reconnecting) {
		wifi_reconnect();
	} else if (htc_ctx.dhcp_bound && htc_ctx.ifnet_attached) {
		wifi_lease_tick();
	}
	return htc_ctx.if_rx - before;
}

/* One MSDU from the CE1 walk to the stack: ethernet-shaped frames go as
 * they are; 802.11 data gets its addresses translated and the LLC/SNAP
 * ethertype put in an ethernet header (the driver's conversion net.h
 * asks of a radio). Address order by DS bits: FromDS dst=addr3 src=addr2,
 * ToDS dst=addr1 src=addr3, both dst=addr3 src=addr4, neither addr1/addr2. */
static void
wifi_if_input(const uint8_t *buf, unsigned avail, unsigned payload_off,
    unsigned etype, unsigned fc, bool is80211)
{
	static uint8_t frame[HAKIOS_NET_FRAME_MAX];
	unsigned plen, qos;

	if (!htc_ctx.ifnet_attached) {
		return;
	}
	if (!is80211) {
		if (avail < 14 || avail > HAKIOS_NET_FRAME_MAX) {
			return;
		}
		hakios_net_input_unit(0, buf, avail);
		htc_ctx.if_rx++;
		return;
	}
	plen = avail > payload_off ? avail - payload_off : 0;
	qos = ((fc >> 4) & 0xf) >= 8 ? 2 : 0;
	if (plen == 0 || 14 + plen > HAKIOS_NET_FRAME_MAX) {
		return;
	}
	if ((fc & 3) == 2) {			/* FromDS */
		memcpy(frame, buf + 16, 6);
		memcpy(frame + 6, buf + 10, 6);
	} else if ((fc & 3) == 1) {		/* ToDS */
		memcpy(frame, buf + 4, 6);
		memcpy(frame + 6, buf + 16, 6);
	} else if ((fc & 3) == 3) {		/* both DS: addr4 follows QoS ctrl */
		memcpy(frame, buf + 16, 6);
		memcpy(frame + 6, buf + 24 + qos, 6);
	} else {
		memcpy(frame, buf + 4, 6);
		memcpy(frame + 6, buf + 10, 6);
	}
	frame[12] = (uint8_t)(etype >> 8);
	frame[13] = (uint8_t)etype;
	memcpy(frame + 14, buf + payload_off, plen);
	hakios_net_input_unit(0, frame, 14 + plen);
	htc_ctx.if_rx++;
}

static struct hakios_net_link wifi_link = {
	.name = "wifi3990 SNOC radio",
	.unit = 0,
	.wireless = true,
	.transmit = wifi_if_transmit,
	.poll = wifi_if_poll,
};

static void
wifi_ifnet_attach(void)
{
	if (htc_ctx.ifnet_attached) {
		return;
	}
	memcpy(wifi_link.address, htc_ctx.mac, 6);
	if (!hakios_net_attach(&wifi_link)) {
		say("wifi: ifnet attach refused (en0 taken)\n");
		return;
	}
	htc_ctx.ifnet_attached = true;
	hakios_net_link_state_unit(0, true);	/* associated (+keys): frames pass */
	say("wifi: ifnet en0 attached mtu 1500\n");
	wifi_ce_irq_up();	/* CE1/CE2 lines wake this poll thread (fallback: polling) */
}

/* WMI start scan (ath10k_wmi_tlv_op_gen_start_scan behind cmd 0x3001 =
 * WMI_TLV_START_SCAN_CMDID): common fields from ath10k_wmi_start_scan_init,
 * explicit channel freqs (below), 1 broadcast bssid, no ssids/ie.
 * Channels: mainline ath10k_hw_scan copies the request's channel freqs
 * (mac.c); ours are the ath10k wiphy tables ath10k_2ghz_channels +
 * ath10k_5ghz_channels (mac.c CHAN2G/CHAN5G freqs) -- 14 + 27 = 41,
 * under the 64-entry cap ath10k_wmi_start_scan_verify enforces. The
 * earlier empty list deferred coverage to a firmware default set that
 * nothing here programs (mainline programs its scan list explicitly,
 * ath10k_update_channel_list -- that cmd stays unlanded: its per-channel
 * reg powers have no sourced values here, see report). */
static const uint16_t scan_channel_freqs[] = {
	2412, 2417, 2422, 2427, 2432, 2437, 2442,
	2447, 2452, 2457, 2462, 2467, 2472, 2484,
	5180, 5200, 5220, 5240, 5260, 5280, 5300, 5320,
	5500, 5520, 5540, 5560, 5580, 5600, 5620, 5640,
	5660, 5680, 5700, 5720, 5745, 5765, 5785, 5805,
	5825, 5845, 5865,
};
#define SCAN_CHANNELS ((unsigned)(sizeof(scan_channel_freqs) / sizeof(scan_channel_freqs[0])))
static uint8_t scan_buf[512];

static const char *
wmi_scan(void)
{
	uint8_t *p = scan_buf;
	unsigned i;

	put32(p, 0x3001);	/* WMI_TLV_START_SCAN_CMDID behind the cmd header */
	p += 4;
	put16(p, 77);		/* WMI_TLV_TAG_STRUCT_START_SCAN_CMD */
	put16(p + 2, 96);
	p += 4;
	put32(p, 0xa000);		/* scan_id: prefix | ATH10K_SCAN_ID(0) */
	put32(p + 4, 0xa001);	/* scan_req_id: prefix | 1 */
	put32(p + 8, 0);		/* vdev_id (none created yet) */
	put32(p + 12, 1);		/* priority LOW */
	put32(p + 16, 0x11f);		/* notify: started|completed|bss|foreign|dequeued|foreign-exit */
	put32(p + 20, 50);		/* dwell active */
	put32(p + 24, 150);		/* dwell passive */
	put32(p + 28, 50);		/* min rest */
	put32(p + 32, 500);		/* max rest */
	put32(p + 36, 0);		/* repeat probe */
	put32(p + 40, 0);		/* probe spacing */
	put32(p + 44, 0);		/* idle */
	put32(p + 48, 20000);		/* max scan time */
	put32(p + 52, 5);		/* probe delay */
	put32(p + 56, 0x10 ^ 0x20);	/* flags: CHAN_STAT, FILTER_PROBE_REQ inverted (gen) */
	put32(p + 60, 0);		/* burst duration */
	put32(p + 64, SCAN_CHANNELS);	/* num channels */
	put32(p + 68, 1);		/* num bssids */
	put32(p + 72, 0);		/* num ssids */
	put32(p + 76, 0);		/* ie len */
	put32(p + 80, 3);		/* num probes */
	memcpy(p + 84, htc_ctx.mac, 6);
	for (i = 0; i < 6; i++) {
		p[90 + i] = 0xff;	/* mac mask */
	}
	p += 96;
	put16(p, 16);		/* ARRAY_UINT32: channels */
	put16(p + 2, (unsigned)(SCAN_CHANNELS * 4));
	p += 4;
	for (i = 0; i < SCAN_CHANNELS; i++) {
		put32(p, scan_channel_freqs[i]);
		p += 4;
	}
	put16(p, 19);		/* ARRAY_FIXED_STRUCT: ssids (none) */
	put16(p + 2, 0);
	p += 4;
	put16(p, 19);		/* ARRAY_FIXED_STRUCT: bssids */
	put16(p + 2, 6);
	p += 4;
	memset(p, 0xff, 6);
	p += 6;
	put16(p, 17);		/* ARRAY_BYTE: ie (none) */
	put16(p + 2, 0);
	p += 4;
	return htc_send_msg(htc_ctx.wmi_eid, 3, scan_buf, (unsigned)(p - scan_buf));
}

/* Width candidate, computed-only (design: tmp/wifiown/width-design.md;
	* start bytes stay 20MHz legacy this scope). cand is the nl80211
	* chan-width enum (20=1, 40=2, 80=3, 80P80=4, 160=5); op is the AP
	* operating width in MHz (0 = no op IE; 80+80 reported as 160 total).
	* Rule inputs are all already captured: AP IE61/IE192 op bodies, AP
	* HT/VHT cap IEs, fw_ht_cap/fw_vht_cap from service-ready. */
static unsigned
vdev_width_cand(unsigned *op_mhz)
{
	unsigned op = 0, cand = 1;	/* NL80211_CHAN_WIDTH_20 */

	if (htc_ctx.ap_vhtop_len == 5 && htc_ctx.ap_vhtop[0] != 0) {
		op = htc_ctx.ap_vhtop[0] == 1 ? 80 :
			htc_ctx.ap_vhtop[0] == 2 ? 160 : 160;	/* 2=160, 3=80+80 */
	} else if (htc_ctx.ap_htop_len == 22) {
		op = (htc_ctx.ap_htop[1] & 0x04) != 0 ||
			(htc_ctx.ap_htop[1] & 0x03) != 0 ? 40 : 20;
	}
	*op_mhz = op;
	if (op == 0) {
		return cand;
	}
	if (htc_ctx.ap_freq >= 5000 && op >= 80 &&
		htc_ctx.ap_vhtop_len == 5 && htc_ctx.ap_vht_len == 12 &&
		htc_ctx.fw_vht_cap != 0 && htc_ctx.ap_ht_len == 26 &&
		(htc_ctx.fw_ht_cap & 0x0001) != 0) {
		unsigned fwclass = 2;	/* supp-width field 0: at most 80 */
		unsigned opclass = op == 80 ? 2 : 3;

		if ((htc_ctx.fw_vht_cap & 0x00000008) != 0) {
			fwclass = 3;	/* 160+80+80 not distinguished here */
		} else if ((htc_ctx.fw_vht_cap & 0x00000004) != 0) {
			fwclass = 3;
		}
		if (opclass == 3 && htc_ctx.ap_vhtop[0] == 3 &&
			(htc_ctx.fw_vht_cap & 0x00000008) != 0) {
			return 4;	/* NL80211_CHAN_WIDTH_80P80 */
		}
		return (opclass < fwclass ? opclass : fwclass) == 2 ? 3 : 5;
	}
	if (op == 40 && htc_ctx.ap_ht_len == 26 &&
		(htc_ctx.fw_ht_cap & 0x0001) != 0) {
		cand = 2;	/* NL80211_CHAN_WIDTH_40 */
	} else if (op >= 80 && htc_ctx.ap_ht_len == 26 &&
		(htc_ctx.fw_ht_cap & 0x0001) != 0) {
		cand = 2;	/* op>40 without VHT path: fall back to 40 */
	}
	return cand;
}

/* Channel-number -> MHz (mainline ieee80211_channel_to_freq_khz,
 * net/wireless/util.c:69; tree twin lx_80211.c:376
 * linuxkpi_ieee80211_channel_to_frequency, Annex E). Chan 0 -> 0. */
static unsigned
chan_freq_mhz(unsigned chan, unsigned band5)
{
	if (chan == 0) {
		return 0;
	}
	if (band5) {
		return chan >= 182 && chan <= 196 ? 4000 + 5 * chan :
			5000 + 5 * chan;
	}
	if (chan == 14) {
		return 2484;
	}
	return chan < 14 ? 2407 + 5 * chan : 0;
}

/* cfg80211_valid_center_freq (chan.c:306), 6GHz strict only:
 * outside 5955..7115 passes; inside, bw containment in
 * 5945..7125 plus (center-bw/2-5945)%bw alignment (step=bw,
 * chan.c:333; 320MHz step exception unreachable here). */
static int
chan_vcf_ok(unsigned center, unsigned bw)
{
	if (center < 5955 || center > 7115) {
		return 1;
	}
	if (center - bw / 2 < 5945 || center + bw / 2 > 7125) {
		return 0;
	}
	return (center - bw / 2 - 5945) % bw == 0;
}

/* Usable local-cap half, computed-only: cfg80211_chandef_usable
 * (chan.c:1133) width-switch checks on LOCAL sband caps;
 * per-subchan flags loop (chan.c:1296) + downgrade loop
 * modeled in usable_mirror/usable_downgrade_cand below.
 * ath10k constructions: ht_supported
 * iff WMI_HT_CAP_ENABLED (mac.c:4955), SUP_WIDTH_20_40 always
 * set and 40MHZ_INTOLERANT never set (mac.c:4962, grep 0 in
 * mac.c) so cap40==cap20; vht_supported=1 whenever the 5GHz
 * band was set up (mac.c:4901,5024: phy 11A); 160 needs supp
 * mask exactly 160 or 160+80p80 (chan.c:1248; ext disjunct
 * dead, ext_nss_cap=0); 80+80 needs disjuncts 1-2
 * (chan.c:1222). Bits: 1=20 2=40 4=80 8=160 16=80+80. */
static unsigned
usable_cap_bits(void)
{
	unsigned ht = (htc_ctx.fw_ht_cap & 0x0001) != 0;
	unsigned vht = (htc_ctx.phy_capab & 0x0001) != 0;
	unsigned supp = htc_ctx.fw_vht_cap & 0x0000000c;
	unsigned bits = 0;

	if (ht) {
		bits |= 1 | 2;
	}
	if (vht) {
		bits |= 4;
		if (supp == 0x04 || supp == 0x08) {
			bits |= 8;
		}
		if ((htc_ctx.fw_vht_cap & 0x00000008) != 0 ||
			((htc_ctx.fw_vht_cap & 0x00000004) != 0 &&
				(htc_ctx.fw_vht_cap & 0xc0000000) != 0)) {
			bits |= 16;
		}
	}
	return bits;
}

/* Vdev channel candidate, computed-only (start bytes unchanged).
 * Follows mac80211 ieee80211_determine_ap_chan (mlme.c:151) +
 * ieee80211_chandef_ht_oper (util.c:2907: sec-offset bits0-1 only,
 * ABOVE=1 BELOW=3) -> cfg80211_chandef_create (chan.c:44: 40MHz
 * center = pri +/-10) and ieee80211_chandef_vht_oper (util.c:2933:
 * 80 center1=cf0, deprecated 160 center1=cf0, deprecated 80+80
 * center1=cf0 center2=cf1), mode via chan_to_phymode (ath10k
 * mac.c:574 set this round). Wrong-control-chan (IE61 primary
 * freq != scan freq) or missing HT cap/fw -> LEGACY, i.e. exactly
 * the bytes sent today (mode 11A/11G, bcf1=ap_freq, bcf2=0).
 * Enc1 ccf1 adjustment modeled (util.c:2946 switch + enc1
 * branch): AP supp field (AP vht_cap bits2-3) 1/2 -> ccf1=seg1
 * (ext-nss forced 0: ath10k sets no SUPPORTS_VHT_EXT_NSS_BW,
 * 0 hits in ath10k mac.c); diff8+fw160 -> 160 center=cf1,
 * diff>8+fw80_80 -> 80+80 center2=cf1. ext-nss cases
 * (CCFS2 from IE61 opmode) unreachable: ext_nss_cap=0
 * constant for WCN3990 (r7: hw_params has no vht160
 * fields, tx_highest stays 0, mac.c:4940).
 * Enc3 supp 0/3: ccf1=0 (util.c:2983 default) -> center2=0
 * -> cfg80211_chandef_valid fails (chan.c:389) -> HT chandef
 * retained (mlme.c:284): leaves HT width/bcf1 untouched below.
 * Enc3 supp1/2 seg1=0 -> cf1=0 -> same center2=0 valid()
 * failure -> HT retained; adjacent centers (abs diff 80,
 * chan.c:392) likewise invalid -> HT retained.
 * Center-vs-control (valid() second switch, chan.c:402+):
 * 160 needs |c1-control| 70/50, else fallthrough 80 {30}
 * then 40 {10}; 80/80P80 need {30} else fallthrough {10};
 * else invalid -> HT retained. valid_center_freq 6GHz
 * containment/alignment (chan.c:306) for c1 and 80P80 c2.
 * ch14 unreachable in this 5GHz block; EDMG/puncturing
 * constant-pass here (punctured=0 inherited, chan.c:152).
 * Compatible (mlme.c:293): same-chan (:541), differing
 * widths (:548) and narrow/S1G exclusion (:563) pass by
 * construction here; HT20 narrower<=20 always compatible
 * (chan.c:579); HT40 needs primary-40(VHT)==HT center
 * (chan.c:582 via chandef_primary :468), else HT retained.
 * usable() downgrade loop modeled as token
 * (usable_downgrade_cand): rd->rules from the ath
 * world regdoms (regd.c:30-215) via rd_regdmn;
 * fw eeprom_rd stored from tag33 @0 (mainline rd
 * source mac.c:9937: WRDD-acpi else eeprom; ath10k
 * has no regchan event, regchan grep 0 in its tree).
 * ext_nss_cap=0 constant for WCN3990: hw_params entry
 * has no vht160 fields (core.c:714), tx_highest stays
 * 0 (mac.c:4940), so usable supp disjunct 3 is dead.
 * Local-cap half modeled as token (usable_cap_bits).
 * bcf1/bcf2 units: MHz. */
static void
vdev_chan_cand(unsigned *mode, unsigned *bcf1, unsigned *bcf2)
{
	unsigned band5 = htc_ctx.ap_freq >= 5000;
	unsigned width = 1;	/* NL80211_CHAN_WIDTH_20 */
	unsigned ht_width, ht_bcf1;
	unsigned offset;

	*mode = band5 ? 0 : 1;	/* MODE_11A / MODE_11G: current bytes */
	*bcf1 = htc_ctx.ap_freq;
	*bcf2 = 0;
	if (htc_ctx.ap_htop_len != 22 || htc_ctx.ap_ht_len != 26 ||
		(htc_ctx.fw_ht_cap & 0x0001) == 0) {
		return;
	}
	if (chan_freq_mhz(htc_ctx.ap_htop[0], band5) != htc_ctx.ap_freq) {
		return;	/* wrong control channel: mainline -> LEGACY */
	}
	offset = htc_ctx.ap_htop[1] & 0x03;
	if (offset == 1) {
		width = 2;	/* HT40PLUS */
		*bcf1 = htc_ctx.ap_freq + 10;
	} else if (offset == 3) {
		width = 2;	/* HT40MINUS */
		*bcf1 = htc_ctx.ap_freq - 10;
	}
	ht_width = width;
	ht_bcf1 = *bcf1;
	if (band5 && htc_ctx.ap_vhtop_len == 5 && htc_ctx.ap_vht_len == 12 &&
		htc_ctx.fw_vht_cap != 0 && htc_ctx.ap_vhtop[0] != 0) {
		unsigned cf0 = chan_freq_mhz(htc_ctx.ap_vhtop[1], band5);
		unsigned cf1 = chan_freq_mhz(htc_ctx.ap_vhtop[2], band5);
		unsigned supp = (get32(htc_ctx.ap_vht) >> 2) & 3;

		if (cf0 != 0 && htc_ctx.ap_vhtop[0] == 1) {
			unsigned ccf1 = supp == 1 || supp == 2 ?
				htc_ctx.ap_vhtop[2] : 0;

			width = 3;	/* VHT80 */
			*bcf1 = cf0;
			*bcf2 = 0;
			if (ccf1 != 0) {
				unsigned diff = ccf1 > htc_ctx.ap_vhtop[1] ?
					ccf1 - htc_ctx.ap_vhtop[1] :
					htc_ctx.ap_vhtop[1] - ccf1;

				if (diff == 8 && (htc_ctx.fw_vht_cap &
					(0x0000000c | 0xc0000000)) != 0) {
					width = 5;	/* 160 via enc1 */
					*bcf1 = cf1;
				} else if (diff > 8 &&
					((htc_ctx.fw_vht_cap & 0x00000008) != 0 ||
					((htc_ctx.fw_vht_cap & 0x00000004) != 0 &&
					(htc_ctx.fw_vht_cap & 0xc0000000) != 0) ||
					((htc_ctx.fw_vht_cap & 0xc0000000) >> 30) > 1)) {
					width = 4;	/* 80+80 via enc1 */
					*bcf2 = cf1;
				}
			}
		} else if (cf0 != 0 && htc_ctx.ap_vhtop[0] == 2) {
			width = 5;	/* deprecated enc 160 */
			*bcf1 = cf0;
			*bcf2 = 0;
		} else if (cf0 != 0 && cf1 != 0 && htc_ctx.ap_vhtop[0] == 3 &&
			(supp == 1 || supp == 2) && cf0 != cf1 + 80 &&
			cf1 != cf0 + 80) {
			width = 4;	/* 80+80: AP supp 1/2, centers non-adjacent */
			*bcf1 = cf0;
			*bcf2 = cf1;
		}
		if (width >= 3) {
			unsigned d = *bcf1 > htc_ctx.ap_freq ?
				*bcf1 - htc_ctx.ap_freq : htc_ctx.ap_freq - *bcf1;
			unsigned bw = width == 5 ? 160 : 80;
			int ok = width == 5 ?
				(d == 70 || d == 50 || d == 30 || d == 10) :
				(d == 30 || d == 10);

			if (ok && !chan_vcf_ok(*bcf1, bw)) {
				ok = 0;
			}
			if (ok && width == 4 && !chan_vcf_ok(*bcf2, bw)) {
				ok = 0;
			}
			if (ok && ht_width == 2) {
				unsigned pc = *bcf1;
				unsigned tw = bw;

				while (tw > 40) {
					if (htc_ctx.ap_freq > pc) {
						pc += tw / 4;
					} else {
						pc -= tw / 4;
					}
					tw /= 2;
				}
				if (pc != ht_bcf1) {
					ok = 0;
				}
			}
			if (!ok) {
				width = ht_width;
				*bcf1 = ht_bcf1;
				*bcf2 = 0;
			}
		}
	}
	if (band5) {
		*mode = width == 1 ? 4 : width == 2 ? 6 : width == 3 ? 10 :
			width == 4 ? 14 : 15;	/* chan_to_phymode 5GHz */
	} else {
		*mode = width == 2 ? 7 : 5;	/* NG_HT40 / NG_HT20 */
	}
}

/* Assoc BW candidate, computed-only (builder bytes unchanged: HT
 * clears SUP_WIDTH|SGI40 and VHT clears SUPP_WIDTH field above,
 * hardcoding the mlme bw_limit<=20/<=80 shapes). Candidate follows
 * those same quoted shapes with bw_limit = chan-cand width:
 * add_ht_ie (mlme.c:1160) clears HT_CAP_SUP_WIDTH_20_40|SGI_40 iff
 * bw_limit<=20; add_vht_ie (mlme.c:1216) clears
 * VHT_CAP_SUPP_CHAN_WIDTH_MASK|SHORT_GI_160 iff bw_limit<=80,
 * else keeps the fw supp-width field. Enum is bound to the chan
 * cand mode the inverse way (chan_to_phymode ath10k mac.c:574):
 * 11A/11G=0 NOHT, NA/NG_HT20=1, HT40=2, VHT80=3, 80_80=4, 160=5.
 * ht out = SUP_WIDTH bit candidate; vht out = supp-width field
 * candidate ((fw_vht_cap>>2)&3 when enum>=4, else 0). SGI40
 * candidate = fw HT40_SGI bit when enum>=2 (same mlme clear).
 * Missing inputs CLOSED (r9/r10): NO_HT40PLUS/MINUS chan
 * flags (add_ht_ie second clear) are never set by any
 * ath world regdom rule (flags subset {0,NO_IR,NO_OFDM};
 * harness asserts the bits absent over rd_rules), and
 * chandef-usable downgrades are modeled by
 * usable_downgrade_cand. */
/* Usable() downgrade prediction, computed-only: mirror of
 * _cfg80211_chandef_usable (chan.c:1133) local-cap + per-subchan
 * flags loop (caller prohibited=DISABLED, mlme.c:918;
 * permitting=0; punctured=0) over the width downgrade loop
 * (mlme.c:918 -> ieee80211_chanreq_downgrade ieee80211_i.h:2647
 * -> ieee80211_chandef_downgrade util.c:3559; primary via
 * cfg80211_chandef_primary chan.c:468). valid() already applied
 * by vdev_chan_cand. Returns the nl80211 width enum predicted
 * after downgrades (0=20_NOHT 1=20 2=40 3=80 4=80+80 5=160),
 * or 255 when even 20_NOHT is unusable (-EINVAL, mlme.c:918).
 * ath radar/world flag post-processing (regd.c) touches only
 * NO_IR/RADAR bits usable() never prohibits. Token-only. */
static bool
usable_mirror(unsigned width, bool noht, unsigned c1, unsigned c2,
	unsigned control)
{
	unsigned cap = usable_cap_bits();
	unsigned regdmn = rd_regdmn(htc_ctx.eeprom_rd);
	unsigned prohib = RD_CH_DISABLED;
	unsigned seg, f;
	bool p80 = width == 80 && c2 != 0;

	if (width == 20 && !noht) {
		if (!(cap & 1)) {
			return false;
		}
		prohib |= RD_CH_NO_20MHZ;
	} else if (width == 20) {
		prohib |= RD_CH_NO_20MHZ;
	} else if (width == 40) {
		unsigned cf;

		if (!(cap & 2)) {
			return false;
		}
		cf = rd_chan_flags(regdmn, control);
		if (c1 < control && (cf & RD_CH_NO_HT40MINUS)) {
			return false;
		}
		if (c1 > control && (cf & RD_CH_NO_HT40PLUS)) {
			return false;
		}
	} else if (width == 80 && p80) {
		if (!(cap & 16)) {
			return false;
		}
		prohib |= RD_CH_NO_80MHZ;
	} else if (width == 80) {
		if (!(cap & 4)) {
			return false;
		}
		prohib |= RD_CH_NO_80MHZ;
	} else if (width == 160) {
		if (!(cap & 8)) {
			return false;
		}
		prohib |= RD_CH_NO_160MHZ;
	} else {
		return false;
	}
	if (width > 20) {
		prohib |= RD_CH_NO_OFDM;
	}
	for (seg = 0; seg < (c2 != 0 ? 2u : 1u); seg++) {
		unsigned sc = seg ? c2 : c1;
		unsigned sw = p80 ? 80 : width;

		for (f = sc - sw / 2 + 10; f <= sc + sw / 2 - 10; f += 20) {
			if (!rd_chan_exists(f)) {
				return false;
			}
			if (rd_chan_flags(regdmn, f) & prohib) {
				return false;
			}
		}
	}
	return true;
}

static unsigned
usable_primary(unsigned width, unsigned c1, unsigned control,
	unsigned pri)
{
	while (width > pri) {
		c1 = control > c1 ? c1 + width / 4 : c1 - width / 4;
		width /= 2;
	}
	return c1;
}

static unsigned
usable_downgrade_cand(void)
{
	unsigned mode = 0, b1 = 0, b2 = 0;
	unsigned width, c1, c2, control;
	bool noht = false;

	vdev_chan_cand(&mode, &b1, &b2);
	c1 = b1;
	c2 = b2;
	control = htc_ctx.ap_freq ? htc_ctx.ap_freq : c1;
	switch (mode) {
	case 0:
	case 1:
		width = 20;
		noht = true;
		break;
	case 4:
	case 5:
	case 8:
		width = 20;
		break;
	case 6:
	case 7:
	case 9:
		width = 40;
		break;
	case 10:
	case 14:
		width = 80;
		break;
	case 15:
		width = 160;
		break;
	default:
		width = 20;
		noht = true;
		break;
	}
	for (;;) {
		if (usable_mirror(width, noht, c1, c2, control)) {
			break;
		}
		if (width == 20 && noht) {
			return 255;
		}
		if (width == 160) {
			c1 = usable_primary(160, c1, control, 80);
			width = 80;
		} else if (width == 80 && c2 != 0) {
			c2 = 0;
		} else if (width == 80) {
			c1 = usable_primary(80, c1, control, 40);
			width = 40;
		} else if (width == 40) {
			width = 20;
			c1 = control;
		} else {
			noht = true;
		}
	}
	if (width == 20 && noht) {
		return 0;
	}
	if (width == 20) {
		return 1;
	}
	if (width == 40) {
		return 2;
	}
	if (width == 80 && c2 != 0) {
		return 4;
	}
	if (width == 80) {
		return 3;
	}
	if (width == 160) {
		return 5;
	}
	return 255;
}

static void
assoc_bw_cand(unsigned *bw_enum, unsigned *ht_bit, unsigned *vht_field)
{
	unsigned mode = 0, bcf1 = 0, bcf2 = 0;

	vdev_chan_cand(&mode, &bcf1, &bcf2);
	*bw_enum = mode == 4 || mode == 5 ? 1 : mode == 6 || mode == 7 ? 2 :
		mode == 10 ? 3 : mode == 14 ? 4 : mode == 15 ? 5 : 0;
	*ht_bit = *bw_enum >= 2 ? 1 : 0;
	*vht_field = *bw_enum >= 4 ? (unsigned)((htc_ctx.fw_vht_cap >> 2) & 3) : 0;
}

/* STA vdev 0 (ath10k_mac_vif_start -> ath10k_wmi_vdev_create/start,
 * mac.c/wmi-tlv.c): create (type STA=2, subtype NONE, addr = the ready-event
 * MAC), then start-request with the chosen AP's SSID and channel (72 B
 * wmi_tlv_vdev_start_cmd + 24 B wmi_channel + empty array). There is no
 * vdev-created TLV event; the start response (event 0x5001 tag40, status 0)
 * is the completion mainline waits on. Beacon/dtim/rate/power fields stay
 * zero (a STA does not beacon; ath10k_wmi_put_wmi_channel gets no regulatory
 * powers here -- no sourced dBm values, firmware default). */
static uint8_t vdev_buf[256];

static void
ap_ssid_text(char *dst)
{
	unsigned i;

	for (i = 0; i < htc_ctx.ap_ssid_len; i++) {
		dst[i] = htc_ctx.ap_ssid[i] >= 0x20 && htc_ctx.ap_ssid[i] < 0x7f ?
		    (char)htc_ctx.ap_ssid[i] : '.';
	}
	dst[htc_ctx.ap_ssid_len] = 0;
}

static const char *
wmi_vdev_create_start(void)
{
	uint8_t *p;
	const char *problem;
	char text[33];

	bzero(vdev_buf, sizeof(vdev_buf));
	p = vdev_buf;
	put32(p, 0x5001);	/* WMI_TLV_VDEV_CREATE_CMDID */
	p += 4;
	put16(p, 86);		/* TAG_STRUCT_VDEV_CREATE_CMD */
	put16(p + 2, 18);
	p += 4;
	put32(p, 0);		/* vdev_id */
	put32(p + 4, 2);	/* WMI_VDEV_TYPE_STA */
	put32(p + 8, 0);	/* subtype NONE */
	memcpy(p + 12, htc_ctx.mac, 6);
	p += 18;
	problem = htc_send_msg(htc_ctx.wmi_eid, 3, vdev_buf, (unsigned)(p - vdev_buf));
	if (problem != NULL) {
		return problem;
	}
	say("wifi3990: vdev create submitted\n");

	bzero(vdev_buf, sizeof(vdev_buf));
	p = vdev_buf;
	put32(p, 0x5003);	/* WMI_TLV_VDEV_START_REQUEST_CMDID */
	p += 4;
	put16(p, 88);		/* TAG_STRUCT_VDEV_START_REQUEST_CMD */
	put16(p + 2, 72);
	p += 4;
	put32(p + 20, htc_ctx.ap_ssid_len);	/* ssid.ssid_len */
	memcpy(p + 24, htc_ctx.ap_ssid, htc_ctx.ap_ssid_len);
	p += 72;
	put16(p, 80);		/* TAG_STRUCT_CHANNEL */
	put16(p + 2, 24);
	p += 4;
	put32(p, htc_ctx.ap_freq);	/* mhz */
	put32(p + 4, htc_ctx.ap_freq);	/* band_center_freq1 (20 MHz) */
	put32(p + 12, htc_ctx.ap_freq >= 5000 ? 0 : 1);	/* mode: 11A / 11G; flags 0 */
	p += 24;
	put16(p, 18);		/* ARRAY_STRUCT (empty, as the gen) */
	put16(p + 2, 0);
	p += 4;
	problem = htc_send_msg(htc_ctx.wmi_eid, 3, vdev_buf, (unsigned)(p - vdev_buf));
	if (problem != NULL) {
		return problem;
	}
	if (!htc_wait(WAIT_VDEVSTART, 3000)) {
		return "no vdev start response";
	}
	if (htc_ctx.vdev_start_status != 0) {
		return "the vdev start was refused";
	}
	ap_ssid_text(text);
	say("wifi3990: vdev started ssid %s ch%u\n", text, htc_ctx.ap_freq);
	{
		unsigned op_mhz = 0;
		unsigned cand = vdev_width_cand(&op_mhz);

		say("wifi: vdev width cand %u op %u\n", cand, op_mhz);
	}
	{
		unsigned cmode = 0, bcf1 = 0, bcf2 = 0;

		vdev_chan_cand(&cmode, &bcf1, &bcf2);
		say("wifi: vdev chan cand mode %u bcf1 %u bcf2 %u\n",
			cmode, bcf1, bcf2);
		say("wifi: usable cap %u\n", usable_cap_bits());
		say("wifi: usable downgrade %u\n", usable_downgrade_cand());
	}
	return NULL;
}

/* Peer for the AP (ath10k_peer_create, mac.c; mainline creates it at station
 * assoc -- here one step earlier so the mgmt tx path has a peer, roadmap
 * order): cmd 0x6001 tag97 {vdev_id, peer_addr=bssid, peer_type BSS=1}.
 * Completion is the HTT peer-map indication (ath10k_wait_for_peer_created,
 * txrx.c, 3 s), counted on CE1. */
static const char *
wmi_peer_create(void)
{
	uint8_t *p;
	const char *problem;

	bzero(vdev_buf, sizeof(vdev_buf));
	p = vdev_buf;
	put32(p, 0x6001);	/* WMI_TLV_PEER_CREATE_CMDID */
	p += 4;
	put16(p, 97);		/* TAG_STRUCT_PEER_CREATE_CMD */
	put16(p + 2, 14);
	p += 4;
	put32(p, 0);		/* vdev_id */
	memcpy(p + 4, htc_ctx.ap_bssid, 6);
	put32(p + 10, 1);	/* WMI_TLV_PEER_TYPE_BSS */
	p += 14;
	problem = htc_send_msg(htc_ctx.wmi_eid, 3, vdev_buf, (unsigned)(p - vdev_buf));
	if (problem != NULL) {
		return problem;
	}
	if (!htc_wait(WAIT_PEERMAP, 3000)) {
		return "no peer map for the access point";
	}
	say("wifi3990: peer created id %u\n", htc_ctx.peer_id_map);
	return NULL;
}

/* SMPS candidate, computed-only (no send; peer bytes unchanged).
 * AP IE45 ht_cap_info SM_PS field bits2-3 (IEEE80211_HT_CAP_SM_PS
 * 0x000C, ieee80211.h:1878; values STATIC=0/DYNAMIC=1/INVALID=2/
 * DISABLED=3 ieee80211.h:2015) mapped exactly as ath10k_smps_map
 * (ath10k mac.c:2841) to WMI peer states (wmi.h:6312 NONE=0/
 * STATIC=1/DYNAMIC=2): static->1, dynamic->2, invalid/disabled
 * ->0. No IE45 (non-HT assoc): mainline setup_peer_smps skips
 * the send (!ht_supported, mac.c:2855); cand 0 = PS_NONE, the
 * disabled value the map yields. Our own assoc-IE SM_PS stays
 * DISABLED (mac80211 OFF shape, powersave off) -- separate knob. */
static unsigned
smps_cand(void)
{
	unsigned field;

	if (htc_ctx.ap_ht_len != 26) {
		return 0;
	}
	field = (get16(htc_ctx.ap_ht) >> 2) & 3;
	return field == 0 ? 1 : field == 1 ? 2 : 0;
}

/* TXBF candidate, computed-only (no send). Recalc cross-product
 * (ath10k mac.c:2868 recalc_txbf, called mac.c:3143 after SMPS):
 * fw beamformee-capable x AP beamformer-capable -> BFEE bits;
 * fw beamformer-capable x AP beamformee-capable -> BFER bits.
 * BF cap bits (ieee80211.h:2410): SU_BFER 0x800, SU_BFEE 0x1000,
 * MU_BFER 0x80000, MU_BFEE 0x100000, in fw_vht_cap (service-ready)
 * and AP IE191 ap_vht[0..3]. Scheme: mainline TLV ops return
 * WMI_TXBF_CONF_AFTER_ASSOC unconditionally
 * (ath10k_wmi_tlv_txbf_conf_scheme, wmi-tlv.c:1788; enum value 2,
 * wmi.h:7317) -- token scheme constant is that enum value, a hw
 * property. Send itself would be vdev-set-param id 45
 * (WMI_TLV_VDEV_PARAM_TXBF counted in wmi-tlv.h:472 enum from
 * 0x1; table wmi-tlv.c:4508) with value bits wmi.h:5584 -- both
 * quoted, neither sent (device-owed). Legacy/non-VHT AP -> 0:
 * mainline value stays 0 and no send occurs. */
static unsigned
txbf_cand(void)
{
	uint32_t fw = htc_ctx.fw_vht_cap;
	uint32_t ap;
	unsigned value = 0;

	if (htc_ctx.ap_vht_len != 12) {
		return 0;
	}
	ap = get32(htc_ctx.ap_vht);
	if ((fw & (0x00001000 | 0x00100000)) != 0) {
		if ((ap & 0x00000800) != 0) {
			value |= 1;	/* SU_TX_BFEE */
		}
		if ((ap & 0x00080000) != 0) {
			value |= 2;	/* MU_TX_BFEE */
		}
	}
	if ((fw & (0x00000800 | 0x00080000)) != 0) {
		if ((ap & 0x00001000) != 0) {
			value |= 4;	/* SU_TX_BFER */
		}
		if ((ap & 0x00100000) != 0) {
			value |= 8;	/* MU_TX_BFER */
		}
	}
	return value != 0;
}

/* Peer assoc + vdev up (ath10k_bss_assoc, mac.c: wmi_peer_assoc, then
 * wmi_vdev_up(aid, bssid); the SMPS/txbf/peer-stats steps between them are
 * HT/VHT/stats only and skipped). Peer assoc cmd 0x6005 tag101 (74 B
 * wmi_tlv_peer_assoc_cmd): flags AUTH only (open AP, no cipher; the QoS
 * flag needs the AP's WMM IE, not stored), caps = assoc-resp capab,
 * listen 5, nss 1 (h_basic), ht/vht zero (no HT caps parsed this scope),
 * phy_mode legacy by band (h_phymode fallback: 11B if any CCK rate in the
 * assoc-resp rates, else 11G; 5 GHz 11A). Legacy rate codes convert as
 * ath10k_mac_bitrate_to_rate: 500kbit units, BIT7 for CCK rates
 * (codes 2/4/11/22). Both cmds are fire-and-forget in mainline (cmd send
 * ret only). STOP: no install-key, no EAPOL. */
static const char *
wmi_peer_assoc_up(void)
{
	static uint8_t rates[24];
	uint8_t *p;
	const char *problem;
	unsigned i, rlen, phy;
	bool cck = false;

	for (i = 0; i < htc_ctx.assoc_rates_len; i++) {
		unsigned code = htc_ctx.assoc_rates[i] & 0x7f;

		if (code == 2 || code == 4 || code == 11 || code == 22) {
			code |= 0x80;
			cck = true;
		}
		rates[i] = (uint8_t)code;
	}
	rlen = (htc_ctx.assoc_rates_len + 3) & ~3u;
	phy = htc_ctx.ap_freq >= 5000 ? 0 : (cck ? 2 : 1);	/* MODE_11A/11B/11G */

	bzero(vdev_buf, sizeof(vdev_buf));
	p = vdev_buf;
	put32(p, 0x6005);	/* WMI_TLV_PEER_ASSOC_CMDID */
	p += 4;
	put16(p, 101);		/* TAG_STRUCT_PEER_ASSOC_COMPLETE_CMD */
	put16(p + 2, 74);
	p += 4;
	memcpy(p, htc_ctx.ap_bssid, 6);		/* mac_addr */
	put32(p + 10, 1);			/* new_assoc */
	put32(p + 14, htc_ctx.assoc_aid);	/* assoc_id */
	put32(p + 18, htc_ctx.wpa_mode ? 1 | 4 : 1);	/* flags: PEER_AUTH | PEER_NEED_PTK_4_WAY when WPA (mac.c h_crypto) */
	put32(p + 22, htc_ctx.assoc_capab);	/* caps */
	put32(p + 26, 5);			/* listen_intval */
	put32(p + 46, 1);			/* nss */
	put32(p + 54, phy);			/* phy_mode */
	put32(p + 66, htc_ctx.assoc_rates_len);	/* num_legacy_rates */
	p += 74;
	put16(p, 17);				/* ARRAY_BYTE: legacy rates */
	put16(p + 2, (uint16_t)rlen);
	p += 4;
	memcpy(p, rates, htc_ctx.assoc_rates_len);
	p += rlen;
	put16(p, 17);				/* ARRAY_BYTE: ht rates (none) */
	put16(p + 2, 0);
	p += 4;
	put16(p, 102);				/* TAG_STRUCT_VHT_RATE_SET */
	put16(p + 2, 16);
	p += 20;
	problem = htc_send_msg(htc_ctx.wmi_eid, 3, vdev_buf, (unsigned)(p - vdev_buf));
	if (problem != NULL) {
		return problem;
	}
	say("wifi3990: peer assoc submitted aid %u rates %u\n",
	    htc_ctx.assoc_aid, htc_ctx.assoc_rates_len);
	say("wifi: smps cand %u\n", smps_cand());
	say("wifi: txbf cand %u scheme %u\n", txbf_cand(), 2);

	bzero(vdev_buf, sizeof(vdev_buf));
	p = vdev_buf;
	put32(p, 0x5005);	/* WMI_TLV_VDEV_UP_CMDID */
	p += 4;
	put16(p, 92);		/* TAG_STRUCT_VDEV_UP_CMD */
	put16(p + 2, 14);
	p += 4;
	put32(p, 0);				/* vdev_id */
	put32(p + 4, htc_ctx.assoc_aid);	/* vdev_assoc_id */
	memcpy(p + 8, htc_ctx.ap_bssid, 6);	/* vdev_bssid */
	p += 14;
	problem = htc_send_msg(htc_ctx.wmi_eid, 3, vdev_buf, (unsigned)(p - vdev_buf));
	if (problem != NULL) {
		return problem;
	}
	say("wifi3990: vdev up aid %u\n", htc_ctx.assoc_aid);
	return NULL;
}

/* Vdev install key (ath10k_send_key/install_key, mac.c; gen in wmi-tlv.c):
 * cmd 0x5009 (GRP_VDEV 5, 9th cmd), tag96 cmd (90 B: vdev, peer, idx, flags,
 * cipher 4 = AES_CCM in both cipher enums, rsc/global/tsc counters zero,
 * wpi counters zero, key/mic lens), tag17 key bytes padded to 4. Flags:
 * PAIRWISE 0 / GROUP 1 (wmi.h; TX_USAGE is WEP-default only, mac.c).
 * Completion is the HTT SEC_IND (type 11, counted in ce1_drain), waited
 * 3 s as ath10k_install_key. Key bytes are never printed. */
static const char *
wmi_install_key(unsigned idx, unsigned flags, const uint8_t *key, unsigned klen)
{
	static uint8_t buf[256];
	uint8_t *p = buf;
	const char *problem;

	if (klen == 0 || 4 + 4 + 90 + 4 + ((klen + 3) & ~3u) > sizeof(buf)) {
		return "the key is too large";
	}
	htc_ctx.sec_ind_seen = false;
	bzero(buf, sizeof(buf));
	put32(p, 0x5009);	/* WMI_TLV_VDEV_INSTALL_KEY_CMDID */
	p += 4;
	put16(p, 96);		/* TAG_STRUCT_VDEV_INSTALL_KEY_CMD */
	put16(p + 2, 90);
	p += 4;
	put32(p, 0);				/* vdev_id */
	memcpy(p + 4, htc_ctx.ap_bssid, 6);	/* peer_macaddr (STA: the AP) */
	put32(p + 10, idx);			/* key_idx */
	put32(p + 14, flags);			/* key_flags */
	put32(p + 18, 4);			/* key_cipher: AES_CCM */
	put32(p + 78, klen);			/* key_len (struct tail: txmic/rxmic zero) */
	p += 90;				/* counters + wpi counters: zero */
	put16(p, 17);				/* ARRAY_BYTE: key data */
	put16(p + 2, (uint16_t)((klen + 3) & ~3u));
	p += 4;
	memcpy(p, key, klen);
	p += (klen + 3) & ~3u;
	problem = htc_send_msg(htc_ctx.wmi_eid, 3, buf, (unsigned)(p - buf));
	if (problem != NULL) {
		return problem;
	}
	if (!htc_wait(WAIT_SECIND, 3000)) {
		say("wifi3990: key install idx %u flags %u len %u: no SEC_IND\n", idx, flags, klen);
		return "no security indication for the installed key";
	}
	say("wifi3990: key installed idx %u flags %u len %u cipher 4 sec %u\n",
	    idx, flags, klen, htc_ctx.htt_sec_ind);
	return NULL;
}

/* WPA2-PSK 4-way over the queued EAPOL frames (lx_wpa.c arithmetic; the
 * lx_80211.c join/handshake_message sequence): PMK from the board
 * passphrase + SSID (never printed), own_nonce fresh from read_random,
 * own RSN as sent in assoc, target RSN = the AP's beacon IE. Message 1 is
 * ANSWERED (msg2), message 3 KEYS (msg4 sent, then PTK pairwise idx 0 and
 * GTK group idx to the AP). STOP there: no group rekey beyond it (DHCP
 * is the caller's next step). A refused/bad signed message leaves. */
static const char *
wpa_handshake(void)
{
	static uint8_t reply[LX_WPA_REPLY_MOST], msg[512];
	unsigned plen = 0, slen = 0, elapsed = 0, reply_len = 0, idx;
	const char *why = "", *problem;
	int said;

	while (htc_ctx.want_psk[plen] != '\0') {
		plen++;
	}
	while (htc_ctx.want_ssid[slen] != '\0') {
		slen++;
	}
	if (htc_ctx.ap_group_cipher != 4) {
		say("wifi3990: wpa2 stopped: group cipher %u is not CCMP\n", htc_ctx.ap_group_cipher);
		return "the access point's group cipher is not CCMP";
	}
	bzero(&htc_ctx.wpa, sizeof(htc_ctx.wpa));
	lx_wpa_pmk((const unsigned char *)htc_ctx.want_psk, plen,
	    (const unsigned char *)htc_ctx.want_ssid, slen, htc_ctx.wpa.pmk);
	memcpy(htc_ctx.wpa.own, htc_ctx.mac, 6);
	memcpy(htc_ctx.wpa.peer, htc_ctx.ap_bssid, 6);
	read_random(htc_ctx.wpa.own_nonce, sizeof(htc_ctx.wpa.own_nonce));
	htc_ctx.wpa.rsn = htc_ctx.own_rsn;
	htc_ctx.wpa.rsn_length = 22;
	htc_ctx.wpa.target_rsn = htc_ctx.ap_rsn;
	htc_ctx.wpa.target_rsn_length = htc_ctx.ap_rsn_len;
	htc_ctx.wpa.group_cipher = 4;
	say("wifi3990: wpa2 handshake start ssid %s\n", htc_ctx.want_ssid);

	while (elapsed < 10000) {
		if (!htc_ctx.eapol_have) {
			htc_wait(WAIT_EAPOL, 50);
			elapsed += 50;
			continue;
		}
		memcpy(msg, htc_ctx.eapol_buf, htc_ctx.eapol_len);
		reply_len = 0;
		said = lx_wpa_message(&htc_ctx.wpa, msg, htc_ctx.eapol_len, reply, &reply_len, &why);
		htc_ctx.eapol_have = false;
		if (said == LX_WPA_REFUSED) {
			say("wifi3990: wpa2 refused: %s\n", why);
			return "the WPA handshake was refused";
		}
		if (reply_len != 0) {
			problem = htt_eapol_tx(reply, reply_len, &idx);
			if (problem != NULL) {
				return problem;
			}
			say("wifi3990: eapol reply said %d len %u desc %u\n", said, reply_len, idx);
		} else if (said == LX_WPA_KEYS) {
			say("wifi3990: wpa2 keys said %d, no reply to send\n", said);
		} else if (said < 0) {
			say("wifi3990: eapol bad said %d: %s (waiting)\n", said, why);
			continue;
		}
		if (said == LX_WPA_KEYS || said == LX_WPA_GROUP) {
			problem = wmi_install_key(0, 0, htc_ctx.wpa.pairwise, 16);
			if (problem != NULL) {
				return problem;
			}
			problem = wmi_install_key(htc_ctx.wpa.group_index, 1,
			    htc_ctx.wpa.group, htc_ctx.wpa.group_length);
			if (problem != NULL) {
				return problem;
			}
			htc_ctx.keys_installed = true;
			htc_ctx.stage = WIFI_STAGE_KEYS;
			say("wifi3990: wpa2 keys installed pairwise group idx %u len %u\n",
			    htc_ctx.wpa.group_index, htc_ctx.wpa.group_length);
			return NULL;
		}
	}
	say("wifi3990: wpa2 stopped: no complete handshake in 10 s (eapol %u)\n", htc_ctx.eapol_rx);
	return "no complete WPA handshake";
}

/* HTT mgmt tx (ath10k_htt_mgmt_tx, htt_tx.c): desc type 7, msdu_paddr ->
 * frame inside the CE4 tx slot (offset 64), desc_id 0, vdev 0, first 32
 * frame bytes in hdr[], rate pad zero; frame follows contiguously in the
 * same slot buffer. ponytail: seq ctl always 0 (callers build one frame
 * shape each), desc_id always 0. */
static const char *
htt_mgmt_tx(const uint8_t *frame, unsigned flen, unsigned *idx_out)
{
	static uint8_t buf[256];
	uint8_t *p = buf;

	if (!htt_setup_done) {
		return "HTT is not set up";
	}
	if (64 + flen > 256) {
		return "the mgmt frame is too large";
	}
	*idx_out = ce_wr_index[4];
	memset(buf, 0, sizeof(buf));
	p[0] = (uint8_t)htc_ctx.htt_eid;
	put16(p + 2, 1 + 55 + flen);
	p[5] = htc_seq[htc_ctx.htt_eid]++;
	p += 8;
	*p++ = 7;				/* HTT_H2T_MSG_TYPE_MGMT_TX */
	put32(p + 3, (uint32_t)(ce_tx_phys + 64));	/* msdu_paddr */
	put32(p + 11, flen);				/* len */
	put32(p + 15, 0);				/* vdev_id */
	memcpy(p + 19, frame, flen < 32 ? flen : 32);	/* hdr[32] */
	p += 55;
	memcpy(p, frame, flen);
	p += flen;
	return htif_send(4, buf, (unsigned)(p - buf)) == NULL ? NULL :
	    "the mgmt frame could not be sent";
}

/* Open-system authentication (mac80211 MLME sends auth seq1 before assoc;
 * ieee80211_send_auth / mgmt->u.auth alg0 seq1 status0): retries quote
 * IEEE80211_AUTH_MAX_TRIES 3 (mlme.c); the 200 ms base timeout becomes
 * 1000 ms per try in this poll model (fw + AP flight time). Response =
 * mgmt-rx auth seq2, status must be 0. */
static const char *
htt_auth(void)
{
	static uint8_t frame[32];
	unsigned tries, idx;
	const char *problem;

	memset(frame, 0, sizeof(frame));
	put16(frame, 0x00b0);			/* mgmt auth */
	memcpy(frame + 4, htc_ctx.ap_bssid, 6);	/* addr1 */
	memcpy(frame + 10, htc_ctx.mac, 6);	/* addr2 */
	memcpy(frame + 16, htc_ctx.ap_bssid, 6);	/* addr3 */
	put16(frame + 24, 0);			/* alg: open system */
	put16(frame + 26, 1);			/* transaction seq 1 */
	put16(frame + 28, 0);			/* status */
	for (tries = 1; tries <= 3 && !htc_ctx.auth_seen; tries++) {
		problem = htt_mgmt_tx(frame, 30, &idx);
		if (problem != NULL) {
			return problem;
		}
		htc_wait(WAIT_AUTH, 1000);
	}
	if (!htc_ctx.auth_seen) {
		say("wifi3990: auth timeout tries %u\n", tries - 1);
		return "no authentication response";
	}
	if (htc_ctx.auth_status != 0) {
		say("wifi3990: auth failed status %u\n", htc_ctx.auth_status);
		return "authentication was refused";
	}
	say("wifi3990: auth ok status %u tries %u\n", htc_ctx.auth_status, tries - 1);
	return NULL;
}

/* Vdev delete (WMI_TLV_VDEV_DELETE_CMDID 0x5002 tag87 {vdev_id}): the
 * rollback-path cleanup on auth/assoc failure, before radio_rollback. */
static void
wmi_vdev_delete(void)
{
	uint8_t buf[16];
	uint8_t *p = buf;

	memset(buf, 0, sizeof(buf));
	put32(p, 0x5002);
	put16(p + 4, 87);		/* TAG_STRUCT_VDEV_DELETE_CMD */
	put16(p + 6, 4);
	put32(p + 8, 0);		/* vdev_id */
	if (htc_send_msg(htc_ctx.wmi_eid, 3, buf, 12) == NULL) {
		say("wifi3990: vdev delete submitted\n");
	}
}

/* Vdev set-param (WMI_TLV_VDEV_SET_PARAM_CMDID 0x5008 tag95
 * {vdev_id, param_id, value}; TLV param ids, wmi-tlv.h enum:
 * LISTEN_INTERVAL 4, DTIM_PERIOD 13) and STA PS mode
 * (WMI_TLV_STA_POWERSAVE_MODE_CMDID 0x9001 tag108 {vdev_id,
 * sta_ps_mode}; gen in wmi-tlv.c ath10k_wmi_tlv_op_gen_set_psmode).
 * Tag numbers counted from the wmi-tlv.h tag enum against two
 * verified anchors (VDEV_CREATE_CMD 86, PEER_CREATE_CMD 97). */
static const char *
wmi_vdev_set_param(uint32_t param, uint32_t value)
{
	uint8_t buf[20];
	uint8_t *p = buf;

	memset(buf, 0, sizeof(buf));
	put32(p, 0x5008);
	put16(p + 4, 95);		/* TAG_STRUCT_VDEV_SET_PARAM_CMD */
	put16(p + 6, 12);
	put32(p + 8, 0);		/* vdev_id */
	put32(p + 12, param);
	put32(p + 16, value);
	return htc_send_msg(htc_ctx.wmi_eid, 3, buf, 20);
}

static const char *
wmi_set_psmode(uint32_t mode)
{
	uint8_t buf[16];
	uint8_t *p = buf;

	memset(buf, 0, sizeof(buf));
	put32(p, 0x9001);
	put16(p + 4, 108);		/* TAG_STRUCT_STA_POWERSAVE_MODE_CMD */
	put16(p + 6, 8);
	put32(p + 8, 0);		/* vdev_id */
	put32(p + 12, mode);
	return htc_send_msg(htc_ctx.wmi_eid, 3, buf, 16);
}

/* Assoc request (mac80211 MLME builds this frame in mainline --
 * ieee80211_mgmt assoc_req is capab + listen + SSID + rates, mlme.c):
 * capab ESS only, listen interval 5 (the mac80211 default,
 * main.c max_listen_interval), SSID and supported/ext rates copied from
 * the chosen AP's beacon. Sent after auth (htt_auth above). */
static const char *
htt_assoc_req(void)
{
	static uint8_t frame[192];
	uint8_t *f = frame;
	unsigned flen, idx;
	const char *problem;
	char text[33];
	memset(frame, 0, sizeof(frame));
	memcpy(f + 4, htc_ctx.ap_bssid, 6);	/* addr1 */
	memcpy(f + 10, htc_ctx.mac, 6);		/* addr2 */
	memcpy(f + 16, htc_ctx.ap_bssid, 6);	/* addr3 */
	put16(f + 24, 1);			/* capab: ESS */
	put16(f + 26, 5);			/* listen interval */
	f += 28;
	*f++ = 0;				/* SSID IE */
	*f++ = (uint8_t)htc_ctx.ap_ssid_len;
	memcpy(f, htc_ctx.ap_ssid, htc_ctx.ap_ssid_len);
	f += htc_ctx.ap_ssid_len;
	if (htc_ctx.ap_supp_len != 0) {
		*f++ = 1;			/* supported rates IE */
		*f++ = (uint8_t)htc_ctx.ap_supp_len;
		memcpy(f, htc_ctx.ap_supp, htc_ctx.ap_supp_len);
		f += htc_ctx.ap_supp_len;
	}
	if (htc_ctx.ap_ext_len != 0) {
		*f++ = 50;			/* extended supported rates IE */
		*f++ = (uint8_t)htc_ctx.ap_ext_len;
		memcpy(f, htc_ctx.ap_ext, htc_ctx.ap_ext_len);
		f += htc_ctx.ap_ext_len;
	}
	if (htc_ctx.wpa_mode) {
		/* own RSN element (lx_80211.c:1510): group suite type is the
		 * AP's group cipher, pairwise/AKM = CCMP/PSK */
		static const uint8_t tmpl[22] = { 48, 20, 1, 0, 0, 0x0f, 0xac, 4,
		    1, 0, 0, 0x0f, 0xac, 4, 1, 0, 0, 0x0f, 0xac, 2, 0, 0 };

		memcpy(htc_ctx.own_rsn, tmpl, 22);
		htc_ctx.own_rsn[7] = (uint8_t)htc_ctx.ap_group_cipher;
		memcpy(f, htc_ctx.own_rsn, 22);
		f += 22;
	}
	/* Own HT/VHT capability IEs (mainline: mac80211 add_ht_ie/add_vht_ie
	* over ath10k sband caps from fw service-ready). Gated: AP advertised
	* the IE AND fw caps nonzero (band phy bit from phy_capability).
	* Every byte traces to fw_ht_cap/fw_vht_cap/num_rf_chains (parse
	* round) or a mainline constant; peer-assoc stays legacy this scope
	* (state machine untouched). TX_STBC omitted matches the
	* mainline default: cfg_tx_chainmask has no initialiser
	* (sole assignments in __ath10k_set_antenna mac.c:5049,
	* via the set_antenna op mac.c:5084; the reset path
	* mac.c:5290 rewrites current values), so it is 0 when
	* caps are built at registration (mac.c:10035) and the
	* >1 gate (mac.c:4980) is false. Revisit only if a
	* set-antenna path lands. */
	if (htc_ctx.ap_ht_len == 26 && (htc_ctx.fw_ht_cap & 0x0001) != 0 &&
	((htc_ctx.ap_freq >= 5000 && (htc_ctx.phy_capab & 1) != 0) ||
	(htc_ctx.ap_freq < 5000 && (htc_ctx.phy_capab & 2) != 0)) &&
	(unsigned)(f - frame) + 28 <= sizeof(frame)) {
		uint32_t fw = htc_ctx.fw_ht_cap;
		uint32_t cap = 0x1000 | 0x0002 | (3u << 2);	/* DSSSCCK40|SUP_WIDTH|SM_PS_DISABLED */
		unsigned i;

		if ((fw & 0x0002) != 0) {
			cap |= 0x0020;	/* SGI_20 */
		}
		if ((fw & 0x0800) != 0) {
			cap |= 0x0040;	/* SGI_40 */
		}
		cap |= ((fw & 0x0030) >> 4) << 8;	/* RX_STBC remap */
		if ((fw & 0x0040) != 0 || ((fw & 0x1000) != 0 && (fw & 0x2000) != 0)) {
			cap |= 0x0001;	/* LDPC_CODING */
		}
		if ((fw & 0x0080) != 0) {
			cap |= 0x8000;	/* LSIG_TXOP_PROT */
		}
		if ((htc_ctx.fw_vht_cap & 0x00000003) != 0) {
			cap |= 0x0800;	/* MAX_AMSDU */
		}
		cap &= ~(0x0002 | 0x0040);	/* mlme bw_limit<=20 (vdev 20MHz) */
		*f++ = 45;
		*f++ = 26;
		put16(f, (uint16_t)cap);
		f += 2;
		*f++ = 3 | (6 << 2);	/* ampdu 64K | density 8 (ath10k_get_ht_cap) */
		memset(f, 0, 16);	/* supported MCS set */
		for (i = 0; i < htc_ctx.num_rf_chains && i < 10; i++) {
			f[i] = 0xff;	/* rx_mask per chain (ath10k loop) */
		}
		f[12] = 0x01;	/* mcs tx_params: DEFINED */
		f += 16;
		memset(f, 0, 7);	/* ext cap + tx BF + antenna selection */
		f += 7;
		say("wifi: ht assoc ie %u\n", 28);
	}
	if (htc_ctx.ap_vht_len == 12 && htc_ctx.fw_vht_cap != 0 &&
	htc_ctx.ap_freq >= 5000 && (htc_ctx.phy_capab & 1) != 0 &&
	(unsigned)(f - frame) + 14 <= sizeof(frame)) {
		uint32_t cap = htc_ctx.fw_vht_cap;
		uint32_t apcap = get32(htc_ctx.ap_vht);
		uint16_t map = 0;
		unsigned i, rf = htc_ctx.num_rf_chains;

		if (rf > 8) {
			rf = 8;
		}
		if ((cap & (0x00001000 | 0x00100000)) != 0) {	/* beamformee capable */
			uint32_t sts = (cap & (7u << 13)) >> 13;

			if (sts == 0) {
				sts = 3;
			}
			cap |= (sts << 13) & (7u << 13);
		}
		if ((cap & (0x00000800 | 0x00080000)) != 0) {	/* beamformer capable */
			uint32_t dim = (cap & (7u << 16)) >> 16;

			if (dim == 0) {
				dim = 1;
			}
			cap |= (dim << 16) & (7u << 16);
		}
		cap &= ~(0x00000040 | 0x0000000c);	/* mlme bw<=80 (vdev 20MHz) */
		if ((apcap & 0x00000800) == 0) {	/* AP not SU beamformer */
			cap &= ~(0x00001000 | 0x00100000);
		} else if ((apcap & 0x00080000) == 0) {
			cap &= ~0x00100000;
		}
		if ((apcap & (7u << 13)) < (cap & (7u << 13))) {	/* bf sts clamp */
			cap &= ~(7u << 13);
			cap |= apcap & (7u << 13);
		}
		for (i = 0; i < 8; i++) {
			map |= (uint16_t)((i < rf ? 2 : 3) << (i * 2));
		}
		*f++ = 191;
		*f++ = 12;
		put32(f, cap);
		f += 4;
		put16(f, map);		/* rx mcs map */
		put16(f + 2, 0);	/* rx highest: mainline default 0 */
		put16(f + 4, map);	/* tx mcs map */
		put16(f + 6, 0);	/* tx highest */
		f += 8;
		say("wifi: vht assoc ie %u\n", 14);
	}
	{
		unsigned bw_enum = 0, ht_bit = 0, vht_field = 0;

		assoc_bw_cand(&bw_enum, &ht_bit, &vht_field);
		say("wifi: assoc bw cand %u ht %u vht %u\n",
			bw_enum, ht_bit, vht_field);
	}
	flen = (unsigned)(f - frame);
	problem = htt_mgmt_tx(frame, flen, &idx);
	if (problem != NULL) {
		return problem;
	}
	ap_ssid_text(text);
	say("wifi3990: join submitted ssid %s assoc len %u desc %u\n", text, flen, idx);
	return NULL;
}

static void
htif_cause_token(void)
{
	uint32_t raw = rd(WCN3990_CE_BASE + 0x0024c000);

	say("wifi3990: htif cause %#x summary %#x (poll-only, no IRQ wired)\n",
	    raw, (raw & 0x00fff000u) >> 12);	/* ce_wrap_intr_sum_host_msi (hw.c) */
}

static const char *
htc_wmi_exchange(void)
{
	const char *problem = NULL;
	uint8_t msg[16];
	unsigned len, assoc_tries = 0;

	bzero(&htc_ctx, sizeof(htc_ctx));
	bzero(htc_seq, sizeof(htc_seq));
	/* board wifi.ssid/psk (both or neither, tools/boards.py): absent
	 * credentials keep the open path unchanged. The passphrase is
	 * never printed, only the SSID it is configured for. */
	if (radio_board != NULL && radio_board->wifi.ssid != NULL &&
	    radio_board->wifi.ssid[0] != '\0' && radio_board->wifi.psk != NULL &&
	    radio_board->wifi.psk[0] != '\0') {
		htc_ctx.wpa_mode = true;
		htc_ctx.want_ssid = radio_board->wifi.ssid;
		htc_ctx.want_psk = radio_board->wifi.psk;
		say("wifi3990: psk configured ssid %s\n", htc_ctx.want_ssid);
	} else {
		say("wifi3990: no psk, open only\n");
	}

	/* ath10k_htc_wait_target: 1 s (ATH10K_HTC_WAIT_TIMEOUT_HZ), polled here */
	if (!htc_wait(WAIT_HTCREADY, 1000)) {
		problem = "no HTC ready from the firmware";
		goto out;
	}
	/* ath10k_htt_connect (core.c order: HTT before WMI): CONNECT_SERVICE
	 * HTT_DATA_MSG (SVC(3,0)=0x300); flags = DISABLE_CREDIT_FLOW_CTRL only
	 * (tx_alloc 0 for non-WMI services, htc.c) */
	bzero(msg, sizeof(msg));
	put16(msg, 2);
	put16(msg + 2, 0x300);
	put16(msg + 4, 1u << 3);
	problem = htc_send_msg(0, 0, msg, 8);
	if (problem != NULL) {
		goto out;
	}
	if (!htc_wait(WAIT_HTTRESP, 1000)) {
		problem = "no HTC connect response for HTT";
		goto out;
	}
	if (htc_ctx.htt_eid >= 9) {
		problem = "the HTC HTT connect was refused";
		goto out;
	}
	/* ath10k_wmi_connect: CONNECT_SERVICE for WMI_CONTROL (SVC(1,0)=0x100) on
	 * EP0; the recv-alloc flags carry the 1 credit wcn3990 allocates it. */
	bzero(msg, sizeof(msg));
	put16(msg, 2);		/* ATH10K_HTC_MSG_CONNECT_SERVICE_ID */
	put16(msg + 2, 0x100);	/* service_id */
	put16(msg + 4, 1u << 8);	/* flags: RECV_ALLOC 1 (disable-flow bit clear) */
	problem = htc_send_msg(0, 0, msg, 8);
	if (problem != NULL) {
		goto out;
	}
	if (!htc_wait(WAIT_CONNRESP, 1000)) {
		problem = "no HTC connect response for WMI";
		goto out;
	}
	if (htc_ctx.conn_svc != 0x100 || htc_ctx.conn_status != 0 || htc_ctx.wmi_eid >= 9) {
		problem = "the HTC WMI connect was refused";
		goto out;
	}
	/* ath10k_htc_start: SETUP_COMPLETE_EX on EP0 (SNOC: zero flags/lengths) */
	bzero(msg, sizeof(msg));
	put16(msg, 5);		/* ATH10K_HTC_MSG_SETUP_COMPLETE_EX_ID */
	problem = htc_send_msg(0, 0, msg, 12);
	if (problem != NULL) {
		goto out;
	}
	if (!htc_wait(WAIT_SVCRDY, 5000)) {
		problem = "no WMI service ready event";
		goto out;
	}
	problem = wmi_host_mem();
	if (problem != NULL) {
		goto out;
	}
	len = wmi_build_init();
	problem = htc_send_msg(htc_ctx.wmi_eid, 3, wmi_init_buf, len);
	if (problem != NULL) {
		goto out;
	}
	if (!htc_wait(WAIT_WMIREADY, 5000)) {
		problem = "no WMI ready event";
		goto out;
	}
	say("wifi3990: wmi ready fw %u.%u.%u.%u services %u mac %02x:%02x:%02x:%02x:%02x:%02x status %u\n",
	    htc_ctx.abi0 >> 24, htc_ctx.abi0 & 0xffffff, htc_ctx.abi1 >> 16, htc_ctx.abi1 & 0xffff,
	    htc_ctx.svc_count, htc_ctx.mac[0], htc_ctx.mac[1], htc_ctx.mac[2], htc_ctx.mac[3],
	    htc_ctx.mac[4], htc_ctx.mac[5], htc_ctx.ready_status);
	htc_ctx.stage = WIFI_STAGE_FWREADY;
	problem = htt_setup();	/* ath10k_htt_setup: version + frag bank + rx ring */
	if (problem != NULL) {
		goto out;
	}
	problem = wmi_scan();
	if (problem != NULL) {
		goto out;
	}
	if (!htc_wait(WAIT_SCANDONE, 21000)) {
		problem = "no scan complete event";
		goto out;
	}
	say("wifi3990: scan done events %u mgmt-rx %u\n", htc_ctx.scan_events, htc_ctx.mgmt_rx);
	if (htc_ctx.ap_have) {
		say("wifi3990: ap best ch%u rssi%d\n", htc_ctx.ap_freq, htc_ctx.ap_rssi);
	} else {
		problem = htc_ctx.wpa_mode ? "no WPA access point matching the configured ssid in the scan" :
		    "no open access point found in the scan";
		goto out;
	}
	htc_ctx.stage = WIFI_STAGE_SCANNED;
	problem = wmi_vdev_create_start();
	if (problem != NULL) {
		goto out;
	}
	problem = wmi_peer_create();
	if (problem != NULL) {
		goto out;
	}
	/* order fix vs last scope: auth (open, seq1) before assoc req, as
	 * mac80211 MLME does; the assoc-first sequence here was wrong. */
	problem = htt_auth();
	if (problem != NULL) {
		wmi_vdev_delete();
		goto out;
	}
	/* assoc attempts bounded as mlme: IEEE80211_ASSOC_MAX_TRIES 3
	 * (mlme.c), 1000 ms poll per try (base timeout HZ/5 stretched x5). */
	while (assoc_tries < 3 && !htc_ctx.assoc_seen) {
		assoc_tries++;
		problem = htt_assoc_req();
		if (problem != NULL) {
			break;
		}
		htc_wait(WAIT_ASSOCPOLL, 1000);
	}
	if (problem != NULL || !htc_ctx.assoc_seen) {
		if (problem == NULL) {
			say("wifi3990: assoc timeout tries %u\n", assoc_tries);
			problem = "no association response";
		}
		wmi_vdev_delete();
		goto out;
	}
	say("wifi3990: assoc aid %u status %u tries %u\n",
	    htc_ctx.assoc_aid, htc_ctx.assoc_status, assoc_tries);
	htc_ctx.stage = WIFI_STAGE_ASSOC;
	if (htc_ctx.assoc_status != 0) {
		wmi_vdev_delete();
		problem = "association was refused";
		goto out;
	}
	problem = wmi_peer_assoc_up();	/* peer assoc, then vdev up (bss_assoc) */
	if (problem != NULL) {
		goto out;
	}
	htc_ctx.stage = WIFI_STAGE_UP;
	wifi_node_make();	/* /dev/hakios-wifi from vdev-up on (absent before) */
	problem = htt_null_tx();	/* data-plane proof to the mapped peer */
	if (problem != NULL) {
		goto out;
	}
	if (htc_ctx.wpa_mode) {
		problem = wpa_handshake();	/* keys in; DHCP follows */
		if (problem != NULL) {
			goto out;
		}
	}
	dhcp_client();	/* bound lease or soft fail; stop before userland */
	wifi_ifnet_attach();	/* en0 live: net.c's poll thread owns CE1 now */
out:
	htif_cause_token();
	say("wifi3990: ce1 drained %u packets (htt rx-ind %u tx-compl %u mgmt-done %u other %u rx-data %u eapol %u sec %u dhcp %u ifrx %u iftx %u), ce2 dropped %u assoc-resp %u\n",
	    htc_ctx.ce1_seen, htc_ctx.htt_rx_ind, htc_ctx.htt_tx_compl, htc_ctx.htt_mgmt_done,
	    htc_ctx.htt_other, htc_ctx.rx_data, htc_ctx.eapol_rx, htc_ctx.htt_sec_ind,
	    htc_ctx.dhcp_rx, htc_ctx.if_rx, htc_ctx.if_tx, htc_ctx.dropped, htc_ctx.assoc_resp);
	return problem;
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
	if (!ce_init_pipes()) {
		radio_rollback();
		return "the CE rings could not be programmed";
	}
	problem = htc_wmi_exchange();	/* poll-only HTC/WMI to the ready event; STOP there */
	if (problem != NULL) {
		radio_rollback();
		return problem;
	}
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
