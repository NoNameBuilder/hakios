/*
 * The WCN3990's platform pieces (drivers/board/wifi3990_platform.c), run as they are against
 * recording fakes: the command database's address for rfclka1 (present or absent), the RPMh
 * write and its lock, TrustZone's seven-argument call, and the cache flushes before it. New
 * beside wifi3990_test.c rather than in it: that test already defines the XO and hypervisor
 * hooks strong with fakes of its own, and this file is the strong definitions themselves.
 *
 *   wifi3990_platform_test SCENARIO      one scenario a process: the driver keeps its state in statics
 */
#include <string.h>

#include "fakekernel.h"

#include "board/kernel.h"
#include "board/regulator.h"
#include "board/scm.h"
#include "board/cache.h"
#include "board/wifi3990.h"
#include "board/wifi3990_platform.h"

static int failures;
#define CHECK(cond, ...) do { if (!(cond)) { failures++; fprintf(stderr, "FAIL %s:%d: %s: ", __FILE__, __LINE__, #cond); \
	fprintf(stderr, __VA_ARGS__); fprintf(stderr, "\n"); } } while (0)
#define SAME(a, b) ((a) != NULL && strcmp((a), (b)) == 0)

/* ---- events, in call order: flushes before every SCM call are read off this --------------------- */

static char events[128];
static unsigned n_events;

static void
event(char c)
{
	if (n_events < sizeof(events) - 1) {
		events[n_events++] = c;
		events[n_events] = '\0';
	}
}

/* ---- the fakes ---------------------------------------------------------------------------------- */

uint64_t
kvtophys(vm_offset_t va)	/* (the host's pointers are their own physical addresses here) */
{
	return (uint64_t)va;
}

static uint32_t fake_xo_address = 0x12340;	/* rfclka1's address when present; 0: absent */
static char looked_up[16];

uint32_t
hakios_regulator_cmd_db_address(const char *name)
{
	snprintf(looked_up, sizeof(looked_up), "%s", name);
	return fake_xo_address;
}

static unsigned lock_n, unlock_n;
static bool lock_held;

void
hakios_rpmh_lock(void)
{
	lock_n++;
	lock_held = true;
}

void
hakios_rpmh_unlock(void)
{
	unlock_n++;
	lock_held = false;
}

static unsigned send_n;
static uint32_t send_addr[4], send_data[4];
static unsigned send_count;
static bool send_under_lock, send_fail;

const char *
hakios_regulator_rpmh_send(const uint32_t *address, const uint32_t *data, unsigned count)
{
	event('R');
	send_count = count;
	for (unsigned i = 0; i < count && i < 4; i++) {
		send_addr[send_n] = address[i];
		send_data[send_n] = data[i];
	}
	if (count == 1) {
		send_addr[3] = address[0];
		send_data[3] = data[0];
	}
	send_under_lock = lock_held;
	send_n++;
	return send_fail ? "no answer to the request" : NULL;
}

static unsigned flush_n;
static uintptr_t flush_start[16], flush_end[16];

static void
test_cache_flush(uintptr_t start, uintptr_t end)
{
	event('F');
	if (flush_n < 16) {
		flush_start[flush_n] = start;
		flush_end[flush_n] = end;
	}
	flush_n++;
}
#define hakios_cache_flush test_cache_flush

struct scm_snap {
	uint64_t fn, arginfo, arg[7];
	uint64_t info_addr, info_size;
	uint32_t src[4], dst[3][4];
	uint64_t src_size, dst_size;
};

static struct scm_snap snaps[4];
static unsigned scm_n;
static int scm_fail_first;	/* call number (from 1) to refuse; 0: refuse none */

static int
test_scm_call7(uint64_t function, uint64_t arguments, uint64_t first, uint64_t second, uint64_t third,
    uint64_t fourth, uint64_t fifth, uint64_t sixth, uint64_t seventh, uint64_t *answer)
{
	struct scm_snap *s;

	event('S');
	if (scm_n >= 4) {
		return -1;
	}
	s = &snaps[scm_n];
	memset(s, 0, sizeof(*s));
	s->fn = function;
	s->arginfo = arguments;
	s->arg[0] = first;
	s->arg[1] = second;
	s->arg[2] = third;
	s->arg[3] = fourth;
	s->arg[4] = fifth;
	s->arg[5] = sixth;
	s->arg[6] = seventh;
	s->src_size = fourth;
	s->dst_size = sixth;
	memcpy(&s->info_addr, (const void *)(uintptr_t)first, sizeof(uint64_t));
	memcpy(&s->info_size, (const void *)(uintptr_t)first + 8, sizeof(uint64_t));
	memcpy(s->src, (const void *)(uintptr_t)third, sizeof(s->src));
	memcpy(s->dst, (const void *)(uintptr_t)fifth, sixth < sizeof(s->dst) ? sixth : sizeof(s->dst));
	scm_n++;
	if ((int)scm_n == scm_fail_first) {
		return -5;
	}
	*answer = 0;
	return 0;
}
#define hakios_scm_call7 test_scm_call7

#include "board/wifi3990_platform.c"

static void
reset(void)
{
	events[0] = '\0';
	n_events = 0;
	send_n = send_count = 0;
	send_fail = false;
	send_under_lock = false;
	lock_n = unlock_n = 0;
	lock_held = false;
	flush_n = 0;
	scm_n = 0;
	scm_fail_first = 0;
	fake_xo_address = 0x12340;
	looked_up[0] = '\0';
	memset(snaps, 0, sizeof(snaps));
}

static void
check_vm(const uint32_t got[4], uint32_t vmid, const char *what)
{
	CHECK(got[0] == vmid && got[1] == 6 && got[2] == 0 && got[3] == 0,
	    "%s: {%#x, %#x, %#x, %#x}, want {%#x, 6, 0, 0}", what, got[0], got[1], got[2], got[3], vmid);
}

static void
check_scm_head(unsigned call)
{
	const struct scm_snap *s = &snaps[call];

	CHECK(s->fn == (SCM_64 | SCM_SIP | SCM_MEM_PROT_ASSIGN), "call %u: fn %#llx", call,
	    (unsigned long long)s->fn);
	CHECK(s->fn == 0x42000c16ull, "call %u: fn is the 64-bit SiP MP-service call: %#llx", call,
	    (unsigned long long)s->fn);
	CHECK(s->arginfo == SCM_MEM_PROT_ARGS && s->arginfo == 0x1117, "call %u: arginfo %#llx, want 0x1117", call,
	    (unsigned long long)s->arginfo);
	CHECK(s->arg[6] == 0, "call %u: the seventh argument is 0 (%#llx)", call, (unsigned long long)s->arg[6]);
	CHECK(s->info_addr == 0x97500000 && s->info_size == 0x180000, "call %u: the memory %#llx + %#llx", call,
	    (unsigned long long)s->info_addr, (unsigned long long)s->info_size);
	CHECK(s->arg[1] == 16 && s->src_size == 16, "call %u: the {address,size} and {HLOS} tables are 16 bytes (%#llx, %#llx)",
	    call, (unsigned long long)s->arg[1], (unsigned long long)s->src_size);
	check_vm(s->src, 0x3, "src");
}

/* ---- the scenarios ------------------------------------------------------------------------------ */

static void
xo_present(void)
{
	reset();
	CHECK(hakios_wifi3990_xo_enable() == NULL, "on");
	CHECK(SAME(looked_up, "rfclka1"), "looked up %s", looked_up);
	CHECK(send_n == 1 && send_count == 1, "one write of one word (%u of %u)", send_n, send_count);
	CHECK(send_addr[3] == 0x12344 && send_data[3] == 1, "rfclka1+4 <- 1 (%#x <- %u)", send_addr[3], send_data[3]);
	CHECK(send_under_lock && lock_n == 1 && unlock_n == 1, "under RPMh's lock (%u/%u)", lock_n, unlock_n);
	CHECK(hakios_wifi3990_xo_enable() == NULL && send_n == 1, "on again says nothing and writes nothing");
	hakios_wifi3990_xo_disable();
	CHECK(send_n == 2 && send_addr[3] == 0x12344 && send_data[3] == 0, "off: rfclka1+4 <- 0");
	CHECK(send_under_lock && lock_n == 2 && unlock_n == 2, "off under the lock too");
	hakios_wifi3990_xo_disable();
	CHECK(send_n == 2, "off again writes nothing");
}

static void
xo_absent(void)
{
	const char *problem;

	reset();
	fake_xo_address = 0;
	problem = hakios_wifi3990_xo_enable();
	CHECK(problem != NULL && strstr(problem, "rfclka1") != NULL, "said: %s", problem ? problem : "no problem");
	CHECK(send_n == 0 && lock_n == 0, "nothing sent, no lock taken (%u, %u)", send_n, lock_n);
	hakios_wifi3990_xo_disable();
	CHECK(send_n == 0, "off after a refusal writes nothing");
}

static void
xo_send_fails(void)
{
	reset();
	send_fail = true;
	CHECK(hakios_wifi3990_xo_enable() != NULL, "the failure said");
	CHECK(send_n == 1 && send_data[3] == 1 && send_under_lock, "the vote was sent under the lock");
	send_fail = false;
	hakios_wifi3990_xo_disable();
	CHECK(send_n == 2 && send_data[3] == 0, "off withdraws a vote that may be in force");
}

static void
hyp_assign_ok(void)
{
	reset();
	CHECK(hakios_wifi3990_hyp_assign(0x97500000, 0x180000) == NULL, "assigned");
	CHECK(scm_n == 1, "one call (%u)", scm_n);
	check_scm_head(0);
	CHECK(snaps[0].dst_size == 48, "three destinations, 48 bytes (%#llx)", (unsigned long long)snaps[0].dst_size);
	check_vm(snaps[0].dst[0], 0xf, "dst[0] (MSS_MSA)");
	check_vm(snaps[0].dst[1], 0x18, "dst[1] (WLAN)");
	check_vm(snaps[0].dst[2], 0x19, "dst[2] (WLAN_CE)");
	CHECK(flush_n == 3, "the three tables flushed (%u)", flush_n);
	CHECK(SAME(events, "FFFS"), "flushed before the call: %s", events);
	CHECK(flush_start[0] == (uintptr_t)snaps[0].arg[0] && flush_end[0] - flush_start[0] == 16,
	    "the memory table flushed");
	CHECK(flush_start[2] == (uintptr_t)snaps[0].arg[4] && flush_end[2] - flush_start[2] == 48,
	    "the destinations flushed");
	CHECK(hakios_wifi3990_hyp_assign(0, 0x180000) != NULL && scm_n == 1, "no address refused, call-free");
}

static void
hyp_assign_rollback(void)
{
	reset();
	scm_fail_first = 1;
	CHECK(hakios_wifi3990_hyp_assign(0x97500000, 0x180000) != NULL, "the refusal said");
	CHECK(scm_n == 2, "the assignment and its rollback (%u)", scm_n);
	check_scm_head(1);
	CHECK(snaps[1].dst_size == 16, "rolled back to one destination (%#llx)", (unsigned long long)snaps[1].dst_size);
	check_vm(snaps[1].dst[0], 0x3, "rollback dst (HLOS)");
	CHECK(SAME(events, "FFFSFFFS"), "flushed before each call: %s", events);
}

static void
hyp_release(void)
{
	reset();
	CHECK(hakios_wifi3990_hyp_release(0x97500000, 0x180000) == NULL, "released");
	CHECK(scm_n == 1, "one call (%u)", scm_n);
	check_scm_head(0);
	CHECK(snaps[0].dst_size == 16, "HLOS alone (%#llx)", (unsigned long long)snaps[0].dst_size);
	check_vm(snaps[0].dst[0], 0x3, "release dst (HLOS)");
	CHECK(SAME(events, "FFFS"), "flushed before the call: %s", events);
	scm_fail_first = 2;
	CHECK(hakios_wifi3990_hyp_release(0x97500000, 0x180000) != NULL, "a refused release said");
	CHECK(hakios_wifi3990_hyp_release(0, 0) != NULL && scm_n == 2, "no memory refused, call-free");
}

int
main(int argc, char **argv)
{
	static const struct { const char *name; void (*run)(void); } scenarios[] = {
		{ "xo_present", xo_present }, { "xo_absent", xo_absent }, { "xo_send_fails", xo_send_fails },
		{ "hyp_assign_ok", hyp_assign_ok }, { "hyp_assign_rollback", hyp_assign_rollback },
		{ "hyp_release", hyp_release },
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
