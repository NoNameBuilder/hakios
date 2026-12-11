/*
 * The WCN3990 exchange (drivers/board/wifi3990.c), run as it is against recording fakes: the
 * RPMh regulators, the XO and hypervisor hooks (strong, over the driver's weak defaults),
 * the board-data provider, and the modem's QRTR -- a scripted firmware behind a fake
 * hakios_qrtr_ops, the real QMI helpers (drivers/board/qmi.c) between them, ath10k's message
 * descriptions generated into the build (tools/mk-wlfw3990.sh) and on the include path. The
 * fake firmware answers each request through the same tables, and says the indications when
 * the exchange is due them, so the chunking assertions read the decoded request, wire fields
 * and all.
 *
 * What is tested: the on order verbatim (rails at their millivolts, XO, lookup 0x45/1/0,
 * 0x20, 0x34, 0x2D, hyp, 0x2E, 0x24, 0x2B waited for, 0x25 in pieces, 0x21) and the off order
 * (the hyp release when assigned, transport, XO, rails reversed); a refusal before any vote (another radio_model, no MSA
 * region, an unnamed named rail -- the fourth among them, scenario rail33 -- no board-data
 * file) calls nothing; a failure at each
 * step -- each rail, the XO, the transport down, the lookup, each request refused, the
 * hypervisor, each indication not coming -- rolls back in reverse (a failed rail's vote
 * withdrawn first, as board/regulator.h says it may be in force); MSA regions outside the
 * board's region refused before the hypervisor is called; no board id given, the board data
 * going down as 0xff; off idempotent, on-off-on identical; quiesce withdrawing the rails
 * leaving, no send, no wait.
 *
 * The fourth rail's name is the board's supply[3]: set (phone(), "ch33"), on() proceeds
 * past rail validation; empty, rail33 refuses before any vote. One scenario a process: the
 * driver keeps its state in statics.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fakekernel.h"

#include <sys/board/qmi.h>
#include <sys/board/qrtr.h>

#include "board/board.h"
#include "board/regulator.h"
#include "board/wifi3990.h"
#include "wlfw_wcn3990.h"

/* ---- recording --------------------------------------------------------------------------------- */

static char entries[1024][80];
static unsigned n_entries;

static void
log_entry(const char *s)
{
	if (n_entries < 1024) {
		snprintf(entries[n_entries], sizeof(entries[n_entries]), "%s", s);
		n_entries++;
	}
}

static void
log_reset(void)
{
	n_entries = 0;
}

static void
joined(char *out, size_t cap)
{
	size_t used = 0;

	out[0] = '\0';
	for (unsigned i = 0; i < n_entries; i++) {
		int w = snprintf(out + used, cap - used, "%s%s", i ? "|" : "", entries[i]);

		if (w < 0 || (size_t)w >= cap - used) {
			break;
		}
		used += (size_t)w;
	}
}

static int failures;
#define CHECK(cond, ...) do { if (!(cond)) { failures++; fprintf(stderr, "FAIL %s:%d: %s: ", __FILE__, __LINE__, #cond); \
	fprintf(stderr, __VA_ARGS__); fprintf(stderr, "\n"); } } while (0)

static void
check_seq(const char *expected)
{
	char actual[16384];

	joined(actual, sizeof(actual));
	CHECK(strcmp(actual, expected) == 0, "sequence\n  expected: %s\n  actual:   %s", expected, actual);
}

/* ---- fault injection --------------------------------------------------------------------------- */

static const char *fail_reg_name;		/* regulator_on fails for this name (*asked already set) */
static bool fail_xo, fail_hyp, fail_hyp_rel, transport_down, fail_msa_ind, fail_fw_ind;
static uint16_t fail_reply_msg;		/* this message id is refused (result failure) */
static bool reg_leaving_seen;			/* `leaving' as the last regulator call saw it */
static bool bdf_refuse_variant;		/* the small image holds no variant file, only the generic */
static unsigned rel_count;			/* hyp releases asked for, and what they asked for */
static uint64_t rel_addr;
static uint32_t rel_size;

static void
fail_reset(void)
{
	fail_reg_name = NULL;
	fail_xo = fail_hyp = fail_hyp_rel = transport_down = fail_msa_ind = fail_fw_ind = false;
	fail_reply_msg = 0;
	reg_leaving_seen = false;
	bdf_refuse_variant = false;
	rel_count = 0;
	rel_addr = 0;
	rel_size = 0;
	fake_delay_divisor = 1000;	/* the waits poll this many times shorter */
}

/* ---- the fakes (tree semantics mimicked) ------------------------------------------------------- */

bool
hakios_regulator_on(const char *name, uint32_t millivolts, uint32_t *asked, bool leaving)
{
	char buf[80];

	reg_leaving_seen = leaving;
	snprintf(buf, sizeof(buf), "reg_on:%s:%u", name, millivolts);
	log_entry(buf);
	*asked = 0x1234;	/* set before the send, as board/regulator.c does */
	if (fail_reg_name != NULL && strcmp(name, fail_reg_name) == 0) {
		return false;
	}
	return true;
}

void
hakios_regulator_off(const char *name, uint32_t *asked, bool leaving)
{
	char buf[80];

	reg_leaving_seen = leaving;
	if (*asked == 0) {
		return;		/* asks nothing, as board/regulator.c does */
	}
	snprintf(buf, sizeof(buf), "reg_off:%s", name);
	log_entry(buf);
	*asked = 0;
}

/* the hooks, strong over the driver's weak defaults (board/lx.c's pattern) */

const char *
hakios_wifi3990_xo_enable(void)
{
	log_entry("xo_on");
	return fail_xo ? "an injected xo failure" : NULL;
}

void
hakios_wifi3990_xo_disable(void)
{
	log_entry("xo_off");
}

const char *
hakios_wifi3990_hyp_assign(uint64_t address, uint32_t size)
{
	char buf[80];

	(void)size;
	snprintf(buf, sizeof(buf), "hyp:%llx", (unsigned long long)address);
	log_entry(buf);
	return fail_hyp ? "an injected hyp failure" : NULL;
}

const char *
hakios_wifi3990_hyp_release(uint64_t address, uint32_t size)
{
	char buf[80];

	rel_count++;
	rel_addr = address;
	rel_size = size;
	snprintf(buf, sizeof(buf), "hyprel:%llx", (unsigned long long)address);
	log_entry(buf);
	return fail_hyp_rel ? "an injected hyp release failure" : NULL;
}

/* the board data: synthetic bytes, the name recorded (which file the board named) */

static uint8_t bdf_bytes[70000];
static uint64_t bdf_size;

const uint8_t *
hakios_wifi3990_bdf(const char *name, uint64_t *size)
{
	char buf[80];

	snprintf(buf, sizeof(buf), "bdf:%s", name);
	log_entry(buf);
	if (bdf_refuse_variant && strcmp(name, "bdwlan.bin") != 0) {
		*size = 0;
		return NULL;
	}
	*size = bdf_size;
	return bdf_bytes;
}

/* what the small image holds, for the driver's weak provider default (never reached here) */
const uint8_t *
hakios_wifi_file(const char *name __unused, uint64_t *size __unused)
{
	return NULL;
}

/* ---- the board --------------------------------------------------------------------------------- */

static struct hakios_board test_board;

const struct hakios_board *
hakios_board(void)
{
	return &test_board;
}

static void
phone(void)
{
	memset(&test_board, 0, sizeof(test_board));
	test_board.wifi.radio_model = 2;
	test_board.wifi.msa_memory = 0x97500000;
	test_board.wifi.msa_memory_size = 0x180000;
	strcpy(test_board.wifi.supply[0], "cxmx");
	strcpy(test_board.wifi.supply[1], "xo18");
	strcpy(test_board.wifi.supply[2], "rfa13");
	strcpy(test_board.wifi.supply[3], "ch33");
	test_board.wifi.board_data = "bell.bin";
	memset(bdf_bytes, 0xa5, sizeof(bdf_bytes));
	bdf_size = 100;
}

/* ---- the fake firmware behind a fake QRTR ------------------------------------------------------ */

#define SERVER_NODE	7
#define SERVER_PORT	0x4001

struct hakios_qrtr_port {
	hakios_qrtr_receive_t receive;
	hakios_qrtr_server_t server;
	void *context;
	bool open;
};

static struct hakios_qrtr_port fake_port;
static struct wlfw_memory_region_info_s_v01 fake_regions[QMI_WLFW_MAX_MEM_REG_V01];
static uint32_t fake_region_count = 1;
static bool fake_board_given = true;
static uint32_t fake_board_id = 0x42;
static uint32_t chunk_count, chunk_file_id[64], chunk_left[64], chunk_len[64], chunk_seg[64];
static int chunk_end[64];

static void
deliver(const uint8_t *data, size_t length)
{
	fake_port.receive(fake_port.context, SERVER_NODE, SERVER_PORT, data, length);
}

/* one datagram to the firmware: record it, answer it, and say an indication when one is due */
static void
firmware(const uint8_t *data, size_t length)
{
	uint8_t out[8192];
	struct qmi_response_type_v01 resp = { QMI_RESULT_SUCCESS_V01, QMI_ERR_NONE_V01 };
	struct wlfw_bdf_download_resp_msg_v01 bdf_reply;
	struct wlfw_msa_info_resp_msg_v01 msa_reply;
	struct wlfw_cap_resp_msg_v01 cap_reply;
	struct wlfw_bdf_download_req_msg_v01 bdf_req;
	bool end_chunk = false;
	uint16_t txn = (uint16_t)(data[1] | data[2] << 8);
	uint16_t msg = (uint16_t)(data[3] | data[4] << 8);
	bool refuse = msg == fail_reply_msg;
	int n = -1;
	char buf[80];

	snprintf(buf, sizeof(buf), "qmi:%04x", msg);
	log_entry(buf);
	if (refuse) {
		resp.result = QMI_RESULT_FAILURE_V01;
		resp.error = QMI_ERR_INTERNAL_V01;
	}
	switch (msg) {
	case QMI_WLFW_IND_REGISTER_REQ_V01: {
		struct wlfw_ind_register_resp_msg_v01 reply = { .resp = resp };

		n = hakios_qmi_encode(QMI_RESPONSE, msg, txn, wlfw_ind_register_resp_msg_v01_ei, &reply, out, sizeof(out));
		break;
	}
	case QMI_WLFW_HOST_CAP_REQ_V01: {
		struct wlfw_host_cap_resp_msg_v01 reply = { .resp = resp };

		n = hakios_qmi_encode(QMI_RESPONSE, msg, txn, wlfw_host_cap_resp_msg_v01_ei, &reply, out, sizeof(out));
		break;
	}
	case QMI_WLFW_MSA_INFO_REQ_V01:
		memset(&msa_reply, 0, sizeof(msa_reply));
		msa_reply.resp = resp;
		msa_reply.mem_region_info_len = fake_region_count;
		for (uint32_t i = 0; i < fake_region_count && i < QMI_WLFW_MAX_MEM_REG_V01; i++) {
			msa_reply.mem_region_info[i] = fake_regions[i];
		}
		n = hakios_qmi_encode(QMI_RESPONSE, msg, txn, wlfw_msa_info_resp_msg_v01_ei, &msa_reply, out, sizeof(out));
		break;
	case QMI_WLFW_MSA_READY_REQ_V01: {
		struct wlfw_msa_ready_resp_msg_v01 reply = { .resp = resp };

		n = hakios_qmi_encode(QMI_RESPONSE, msg, txn, wlfw_msa_ready_resp_msg_v01_ei, &reply, out, sizeof(out));
		break;
	}
	case QMI_WLFW_CAP_REQ_V01:
		memset(&cap_reply, 0, sizeof(cap_reply));
		cap_reply.resp = resp;
		cap_reply.board_info_valid = fake_board_given ? 1 : 0;
		cap_reply.board_info.board_id = fake_board_id;
		n = hakios_qmi_encode(QMI_RESPONSE, msg, txn, wlfw_cap_resp_msg_v01_ei, &cap_reply, out, sizeof(out));
		break;
	case QMI_WLFW_BDF_DOWNLOAD_REQ_V01:
		memset(&bdf_req, 0, sizeof(bdf_req));
		CHECK(hakios_qmi_decode(data, length, wlfw_bdf_download_req_msg_v01_ei, &bdf_req) >= 0, "bdf request decodes");
		if (chunk_count < 64) {
			chunk_file_id[chunk_count] = bdf_req.file_id;
			chunk_left[chunk_count] = bdf_req.total_size;
			chunk_len[chunk_count] = bdf_req.data_len;
			chunk_seg[chunk_count] = bdf_req.seg_id;
			chunk_end[chunk_count] = bdf_req.end;
			chunk_count++;
		}
		end_chunk = bdf_req.end != 0;
		bdf_reply.resp = resp;
		n = hakios_qmi_encode(QMI_RESPONSE, msg, txn, wlfw_bdf_download_resp_msg_v01_ei, &bdf_reply, out, sizeof(out));
		break;
	default:
		CHECK(false, "the firmware was asked for %#x, which it does not know", msg);
		break;
	}
	CHECK(n >= 0, "the reply to %#x encoded (%d)", msg, n);
	if (n >= 0) {
		deliver(out, (size_t)n);
	}
	/* the indications, said when the exchange is due them: MSA ready after the capabilities
	 * were asked for, firmware ready after the last board-data piece was taken */
	if (msg == QMI_WLFW_CAP_REQ_V01 && !refuse && !fail_msa_ind) {
		struct wlfw_msa_ready_ind_msg_v01 ind = { 0 };

		n = hakios_qmi_encode(QMI_INDICATION, QMI_WLFW_MSA_READY_IND_V01, 0, wlfw_msa_ready_ind_msg_v01_ei, &ind, out,
		    sizeof(out));
		CHECK(n >= 0, "the MSA ready indication encoded");
		deliver(out, (size_t)n);
	}
	if (msg == QMI_WLFW_BDF_DOWNLOAD_REQ_V01 && end_chunk && !refuse && !fail_fw_ind) {
		struct wlfw_fw_ready_ind_msg_v01 ind = { 0 };

		n = hakios_qmi_encode(QMI_INDICATION, QMI_WLFW_FW_READY_IND_V01, 0, wlfw_fw_ready_ind_msg_v01_ei, &ind, out,
		    sizeof(out));
		CHECK(n >= 0, "the firmware ready indication encoded");
		deliver(out, (size_t)n);
	}
}

static struct hakios_qrtr_port *
fake_open(hakios_qrtr_receive_t receive, hakios_qrtr_server_t server, void *context)
{
	memset(&fake_port, 0, sizeof(fake_port));
	fake_port.receive = receive;
	fake_port.server = server;
	fake_port.context = context;
	fake_port.open = true;
	log_entry("qrtr_open");
	return &fake_port;
}

static int
fake_send(struct hakios_qrtr_port *port __unused, uint32_t node __unused, uint32_t to_port __unused, const void *data,
    size_t length)
{
	firmware(data, length);
	return 0;
}

static int
fake_lookup(struct hakios_qrtr_port *port, uint32_t service, uint32_t version, uint32_t instance)
{
	char buf[80];

	snprintf(buf, sizeof(buf), "lookup:%x:%u:%u", service, version, instance);
	log_entry(buf);
	port->server(port->context, true, service, version, instance, SERVER_NODE, SERVER_PORT);
	return 0;
}

static void
fake_close(struct hakios_qrtr_port *port)
{
	port->open = false;
	log_entry("qrtr_close");
}

static const struct hakios_qrtr_ops fake_ops = { fake_open, fake_send, fake_lookup, fake_close };

const struct hakios_qrtr_ops *
hakios_mpss_qrtr(void)
{
	return transport_down ? NULL : &fake_ops;
}

/* ---- the sequences ----------------------------------------------------------------------------- */

#define RAILS_ON	"reg_on:cxmx:752|reg_on:xo18:1800|reg_on:rfa13:1304|reg_on:ch33:3312"
#define RAILS_OFF_REV	"reg_off:ch33|reg_off:rfa13|reg_off:xo18|reg_off:cxmx"
#define ON_SEQ	RAILS_ON "|xo_on|qrtr_open|lookup:45:1:0|qmi:0020|qmi:0034|qmi:002d|hyp:97500000|qmi:002e|qmi:0024|" \
		"bdf:bdwlan.b42|qmi:0025"
#define ON_SEQ_GENERIC	RAILS_ON "|xo_on|qrtr_open|lookup:45:1:0|qmi:0020|qmi:0034|qmi:002d|hyp:97500000|qmi:002e|qmi:0024|" \
		"bdf:bdwlan.bin|qmi:0025"
#define OFF_SEQ	"qrtr_close|xo_off|" RAILS_OFF_REV
#define OFF_SEQ_HYP	"hyprel:97500000|" OFF_SEQ	/* the rollback when the memory was assigned */

static void
phone_and_firmware(void)
{
	phone();
	fail_reset();
	fake_region_count = 1;
	fake_regions[0] = (struct wlfw_memory_region_info_s_v01){ 0x97500000, 0x100000, 0 };
	fake_board_given = true;
	fake_board_id = 0x42;
	chunk_count = 0;
}

static void
check_off_idempotent(void)
{
	log_reset();
	CHECK(hakios_wifi3990_off() == NULL, "off is idempotent");
	check_seq("");
}

/* ---- the scenarios ----------------------------------------------------------------------------- */

static void
happy(void)
{
	const char *err;

	phone_and_firmware();
	check_off_idempotent();			/* cold off: nothing touched */

	log_reset();
	err = hakios_wifi3990_on();
	CHECK(err == NULL, "on: %s", err ? err : "");
	check_seq(ON_SEQ);
	CHECK(chunk_count == 1 && chunk_len[0] == 100 && chunk_left[0] == 100 && chunk_seg[0] == 0 && chunk_end[0] == 1,
	    "the one board-data piece (%u chunks)", chunk_count);
	CHECK(chunk_file_id[0] == 0x42, "the board data went down for board %#x", chunk_file_id[0]);
	CHECK(!reg_leaving_seen, "an ordinary on is not leaving");

	log_reset();
	CHECK(hakios_wifi3990_on() != NULL, "a second on is refused");
	check_seq("");

	log_reset();
	CHECK(hakios_wifi3990_off() == NULL, "off");
	check_seq(OFF_SEQ_HYP);
	CHECK(!reg_leaving_seen, "an ordinary off is not leaving");

	check_off_idempotent();
}

static void
bdf_chunks(void)
{
	phone_and_firmware();
	bdf_size = 13000;			/* 6144 + 6144 + 712 */
	log_reset();
	CHECK(hakios_wifi3990_on() == NULL, "on");
	check_seq(RAILS_ON "|xo_on|qrtr_open|lookup:45:1:0|qmi:0020|qmi:0034|qmi:002d|hyp:97500000|qmi:002e|qmi:0024|"
	    "bdf:bdwlan.b42|qmi:0025|qmi:0025|qmi:0025");
	CHECK(chunk_count == 3, "3 pieces (%u)", chunk_count);
	static const uint32_t left[3] = { 13000, 13000 - 6144, 13000 - 2 * 6144 };
	static const uint32_t len[3] = { 6144, 6144, 712 };
	for (unsigned i = 0; i < 3 && i < chunk_count; i++) {
		CHECK(chunk_left[i] == left[i] && chunk_len[i] == len[i] && chunk_seg[i] == i && chunk_end[i] == (i == 2),
		    "piece %u: left %u len %u seg %u end %d", i, chunk_left[i], chunk_len[i], chunk_seg[i], chunk_end[i]);
	}
	log_reset();
	CHECK(hakios_wifi3990_off() == NULL, "off");
	check_seq(OFF_SEQ_HYP);
}

static void
refusals(void)
{
	phone_and_firmware();
	test_board.wifi.radio_model = 1;
	log_reset();
	CHECK(hakios_wifi3990_on() != NULL, "another radio_model refused");
	check_seq("");			/* call-free */

	phone_and_firmware();
	test_board.wifi.radio_model = 0;
	log_reset();
	CHECK(hakios_wifi3990_on() != NULL, "radio_model 0 refused");
	check_seq("");

	phone_and_firmware();
	test_board.wifi.msa_memory = 0;
	log_reset();
	CHECK(hakios_wifi3990_on() != NULL, "no MSA region refused");
	check_seq("");

	phone_and_firmware();
	test_board.wifi.msa_memory_size = 0;
	log_reset();
	CHECK(hakios_wifi3990_on() != NULL, "a sizeless MSA region refused");
	check_seq("");

	for (unsigned i = 0; i < 4; i++) {
		char buf[8] = "";

		phone_and_firmware();
		memcpy(test_board.wifi.supply[i], buf, 1);
		log_reset();
		CHECK(hakios_wifi3990_on() != NULL, "unnamed named rail %u refused", i);
		check_seq("");
	}

	phone_and_firmware();
	test_board.wifi.board_data = NULL;
	log_reset();
	CHECK(hakios_wifi3990_on() != NULL, "no board-data file refused");
	check_seq("");

	phone_and_firmware();
	test_board.wifi.board_data = "";
	log_reset();
	CHECK(hakios_wifi3990_on() != NULL, "an empty board-data file refused");
	check_seq("");
}

/* the fourth rail unnamed on the board (supply[3] empty): refused before any vote;
 * set (phone(), above), on() proceeds past rail validation, as happy shows */
static void
rail33(void)
{
	phone_and_firmware();
	test_board.wifi.supply[3][0] = '\0';
	log_reset();
	CHECK(hakios_wifi3990_on() != NULL, "the unnamed 3.3 V rail refused");
	check_seq("");			/* call-free, before any vote */
}

/* a failed rail: its vote withdrawn first (it may be in force), then the rest in reverse */
static void
fail_each_rail(void)
{
	static const char *const names[4] = { "cxmx", "xo18", "rfa13", "ch33" };
	static const char *const ons[4] = {
		"reg_on:cxmx:752|reg_off:cxmx",
		"reg_on:cxmx:752|reg_on:xo18:1800|reg_off:xo18|reg_off:cxmx",
		"reg_on:cxmx:752|reg_on:xo18:1800|reg_on:rfa13:1304|reg_off:rfa13|reg_off:xo18|reg_off:cxmx",
		"reg_on:cxmx:752|reg_on:xo18:1800|reg_on:rfa13:1304|reg_on:ch33:3312|reg_off:ch33|reg_off:rfa13|reg_off:xo18|"
		"reg_off:cxmx",
	};

	for (unsigned i = 0; i < 4; i++) {
		phone_and_firmware();
		fail_reg_name = names[i];
		log_reset();
		CHECK(hakios_wifi3990_on() != NULL, "rail %s's failure said", names[i]);
		check_seq(ons[i]);
		check_off_idempotent();
	}
}

static void
xo_failure(void)
{
	phone_and_firmware();
	fail_xo = true;
	log_reset();
	CHECK(hakios_wifi3990_on() != NULL, "the xo failure said");
	check_seq(RAILS_ON "|xo_on|" RAILS_OFF_REV);
	check_off_idempotent();
}

static void
fail_transport(void)
{
	phone_and_firmware();
	transport_down = true;
	log_reset();
	CHECK(hakios_wifi3990_on() != NULL, "the transport being down said");
	check_seq(RAILS_ON "|xo_on|xo_off|" RAILS_OFF_REV);	/* no qrtr_open: nothing was opened */
	check_off_idempotent();
}

static void
fail_each_ask(void)
{
	static const uint16_t ids[] = { 0x0020, 0x0034, 0x002d, 0x002e, 0x0024, 0x0025 };
	/* what reached the firmware before the refused one (the hyp between 0x2d and 0x2e) */
	static const char *const before[] = {
		RAILS_ON "|xo_on|qrtr_open|lookup:45:1:0|qmi:0020",
		RAILS_ON "|xo_on|qrtr_open|lookup:45:1:0|qmi:0020|qmi:0034",
		RAILS_ON "|xo_on|qrtr_open|lookup:45:1:0|qmi:0020|qmi:0034|qmi:002d",
		RAILS_ON "|xo_on|qrtr_open|lookup:45:1:0|qmi:0020|qmi:0034|qmi:002d|hyp:97500000|qmi:002e",
		RAILS_ON "|xo_on|qrtr_open|lookup:45:1:0|qmi:0020|qmi:0034|qmi:002d|hyp:97500000|qmi:002e|qmi:0024",
		RAILS_ON "|xo_on|qrtr_open|lookup:45:1:0|qmi:0020|qmi:0034|qmi:002d|hyp:97500000|qmi:002e|qmi:0024|"
		"bdf:bdwlan.b42|qmi:0025",
	};

	for (unsigned i = 0; i < sizeof(ids) / sizeof(ids[0]); i++) {
		char expected[4096];

		phone_and_firmware();
		fail_reply_msg = ids[i];
		log_reset();
		CHECK(hakios_wifi3990_on() != NULL, "the refusal of %#x said", ids[i]);
		/* given back only when the hypervisor was reached (0x2e on: ids[3..]) */
		snprintf(expected, sizeof(expected), "%s|%s", before[i], i >= 3 ? OFF_SEQ_HYP : OFF_SEQ);
		check_seq(expected);
		check_off_idempotent();
	}
}

static void
hyp_failure(void)
{
	phone_and_firmware();
	fail_hyp = true;
	log_reset();
	CHECK(hakios_wifi3990_on() != NULL, "the hyp failure said");
	check_seq(RAILS_ON "|xo_on|qrtr_open|lookup:45:1:0|qmi:0020|qmi:0034|qmi:002d|hyp:97500000|" OFF_SEQ);
	check_off_idempotent();
}

static void
no_msa_ind(void)
{
	phone_and_firmware();
	fail_msa_ind = true;
	log_reset();
	CHECK(hakios_wifi3990_on() != NULL, "the missing MSA ready said");
	check_seq(RAILS_ON "|xo_on|qrtr_open|lookup:45:1:0|qmi:0020|qmi:0034|qmi:002d|hyp:97500000|qmi:002e|qmi:0024|" OFF_SEQ_HYP);
	CHECK(chunk_count == 0, "no board data before MSA ready");
	check_off_idempotent();
}

static void
no_fw_ind(void)
{
	phone_and_firmware();
	fail_fw_ind = true;
	log_reset();
	CHECK(hakios_wifi3990_on() != NULL, "the missing firmware ready said");
	check_seq(ON_SEQ "|" OFF_SEQ_HYP);
	check_off_idempotent();
}

static void
msa_outside(void)
{
	/* straddling the board region's end: refused, the hypervisor never called */
	phone_and_firmware();
	fake_regions[0] = (struct wlfw_memory_region_info_s_v01){ 0x97500000 + 0x180000 - 0x1000, 0x2000, 0 };
	log_reset();
	CHECK(hakios_wifi3990_on() != NULL, "a straddling region refused");
	check_seq(RAILS_ON "|xo_on|qrtr_open|lookup:45:1:0|qmi:0020|qmi:0034|qmi:002d|" OFF_SEQ);

	/* below it */
	phone_and_firmware();
	fake_regions[0] = (struct wlfw_memory_region_info_s_v01){ 0x97500000 - 0x1000, 0x1000, 0 };
	log_reset();
	CHECK(hakios_wifi3990_on() != NULL, "a region below refused");
	check_seq(RAILS_ON "|xo_on|qrtr_open|lookup:45:1:0|qmi:0020|qmi:0034|qmi:002d|" OFF_SEQ);

	/* no regions at all */
	phone_and_firmware();
	fake_region_count = 0;
	log_reset();
	CHECK(hakios_wifi3990_on() != NULL, "no regions refused");
	check_seq(RAILS_ON "|xo_on|qrtr_open|lookup:45:1:0|qmi:0020|qmi:0034|qmi:002d|" OFF_SEQ);
	check_off_idempotent();
}

static void
cap_fallback(void)
{
	phone_and_firmware();
	fake_board_given = false;	/* no board id given: ath11k takes 0xff (board/wlfw.c) */
	log_reset();
	CHECK(hakios_wifi3990_on() == NULL, "on without a board id");
	check_seq(ON_SEQ_GENERIC);
	CHECK(chunk_count == 1 && chunk_file_id[0] == 0xff, "the board data went down as 0xff (%#x)",
	    chunk_count ? chunk_file_id[0] : 0);
	log_reset();
	CHECK(hakios_wifi3990_off() == NULL, "off");
	check_seq(OFF_SEQ_HYP);
}

/* board-id variant naming (stock icnss2): >=0x100 is bdwlan.%03x, and a variant absent
 * from the small image falls back to the generic bdwlan.bin (the ponytail in the driver) */
static void
board_variant(void)
{
	phone_and_firmware();
	fake_board_id = 0x102;
	log_reset();
	CHECK(hakios_wifi3990_on() == NULL, "on with board id 0x102");
	check_seq(RAILS_ON "|xo_on|qrtr_open|lookup:45:1:0|qmi:0020|qmi:0034|qmi:002d|hyp:97500000|qmi:002e|qmi:0024|"
	    "bdf:bdwlan.102|qmi:0025");
	CHECK(chunk_count == 1 && chunk_file_id[0] == 0x102, "the board data went down for board %#x",
	    chunk_count ? chunk_file_id[0] : 0);
	log_reset();
	CHECK(hakios_wifi3990_off() == NULL, "off");
	check_seq(OFF_SEQ_HYP);

	phone_and_firmware();
	bdf_refuse_variant = true;	/* bdwlan.b42 absent, only the generic is in the image */
	log_reset();
	CHECK(hakios_wifi3990_on() == NULL, "on falls back to the generic board data");
	check_seq(RAILS_ON "|xo_on|qrtr_open|lookup:45:1:0|qmi:0020|qmi:0034|qmi:002d|hyp:97500000|qmi:002e|qmi:0024|"
	    "bdf:bdwlan.b42|bdf:bdwlan.bin|qmi:0025");
	log_reset();
	CHECK(hakios_wifi3990_off() == NULL, "off");
	check_seq(OFF_SEQ_HYP);
}

static void
cycle(void)
{
	char on1[4096], off1[4096], on2[4096], off2[4096];

	phone_and_firmware();
	log_reset();
	CHECK(hakios_wifi3990_on() == NULL, "on");
	joined(on1, sizeof(on1));
	log_reset();
	CHECK(hakios_wifi3990_off() == NULL, "off");
	joined(off1, sizeof(off1));
	log_reset();
	CHECK(hakios_wifi3990_on() == NULL, "on again");
	joined(on2, sizeof(on2));
	log_reset();
	CHECK(hakios_wifi3990_off() == NULL, "off again");
	joined(off2, sizeof(off2));
	CHECK(strcmp(on1, on2) == 0, "the second on is the first, call for call");
	CHECK(strcmp(off1, off2) == 0, "the second off is the first, call for call");
}

/* the assignment given back exactly once: on the happy off, in a fail-after-assign
 * rollback, never before the assignment, never twice -- and a refused release still
 * lets the rails fall and is swallowed (off keeps saying NULL, board/wifi3990.h) */
static void
hyp_release(void)
{
	phone_and_firmware();
	log_reset();
	CHECK(hakios_wifi3990_on() == NULL, "on");
	CHECK(rel_count == 0, "nothing released by on (%u)", rel_count);
	log_reset();
	CHECK(hakios_wifi3990_off() == NULL, "off");
	check_seq(OFF_SEQ_HYP);		/* given back first, then transport, XO, rails */
	CHECK(rel_count == 1 && rel_addr == 0x97500000 && rel_size == 0x180000,
	    "released once, the assigned region (%u, %llx, %x)", rel_count,
	    (unsigned long long)rel_addr, rel_size);
	check_off_idempotent();
	CHECK(rel_count == 1, "a second off releases nothing more (%u)", rel_count);

	phone_and_firmware();
	fail_reply_msg = 0x0024;	/* after the assignment (hyp, then 0x2e, then this) */
	log_reset();
	CHECK(hakios_wifi3990_on() != NULL, "the post-assign failure said");
	CHECK(rel_count == 1, "the rollback released once (%u)", rel_count);
	check_off_idempotent();
	CHECK(rel_count == 1, "no second release from off (%u)", rel_count);

	phone_and_firmware();
	fail_hyp = true;		/* the assignment itself refused */
	log_reset();
	CHECK(hakios_wifi3990_on() != NULL, "the hyp failure said");
	CHECK(rel_count == 0, "a failed assignment is never released (%u)", rel_count);

	phone_and_firmware();
	fail_reply_msg = 0x002d;	/* before the assignment */
	log_reset();
	CHECK(hakios_wifi3990_on() != NULL, "the pre-assign failure said");
	CHECK(rel_count == 0, "nothing assigned, nothing released (%u)", rel_count);

	phone_and_firmware();
	fail_hyp_rel = true;
	log_reset();
	CHECK(hakios_wifi3990_on() == NULL, "on");
	log_reset();
	CHECK(hakios_wifi3990_off() == NULL, "off swallows the release refusal");
	check_seq(OFF_SEQ_HYP);		/* the rails still fell, in order */
	CHECK(rel_count == 1, "released (refused) once (%u)", rel_count);
	check_off_idempotent();
	CHECK(rel_count == 1, "no retry on a second off (%u)", rel_count);
}

static void
quiesce(void)
{
	phone_and_firmware();
	log_reset();
	CHECK(hakios_wifi3990_on() == NULL, "on");
	log_reset();
	hakios_wifi3990_quiesce();
	check_seq("xo_off|" RAILS_OFF_REV);	/* no send, no wait, no transport release */
	CHECK(reg_leaving_seen, "the rails were withdrawn leaving");
	CHECK(rel_count == 0, "quiesce releases nothing (%u)", rel_count);
	check_off_idempotent();
	CHECK(rel_count == 0, "off after quiesce releases nothing (%u)", rel_count);
}

int
main(int argc, char **argv)
{
	static const struct { const char *name; void (*run)(void); } scenarios[] = {
		{ "happy", happy }, { "bdf_chunks", bdf_chunks }, { "refusals", refusals }, { "rail33", rail33 },
		{ "fail_each_rail", fail_each_rail }, { "fail_xo", xo_failure }, { "fail_transport", fail_transport },
		{ "fail_each_ask", fail_each_ask }, { "fail_hyp", hyp_failure }, { "fail_msa_ind", no_msa_ind },
		{ "fail_fw_ind", no_fw_ind }, { "msa_outside", msa_outside }, { "cap_fallback", cap_fallback },
		{ "board_variant", board_variant },
		{ "cycle", cycle }, { "hyp_release", hyp_release }, { "quiesce", quiesce },
	};

	if (argc < 2) {
		for (unsigned i = 0; i < sizeof(scenarios) / sizeof(scenarios[0]); i++) {
			printf("%s\n", scenarios[i].name);
		}
		return 0;
	}
	for (unsigned i = 0; i < sizeof(scenarios) / sizeof(scenarios[0]); i++) {
		if (strcmp(argv[1], scenarios[i].name) == 0) {
			scenarios[i].run();
			fprintf(stderr, "%-20s %s\n", argv[1], failures ? "FAILED" : "ok");
			return failures ? 1 : 0;
		}
	}
	fprintf(stderr, "no scenario %s\n", argv[1]);
	return 2;
}
