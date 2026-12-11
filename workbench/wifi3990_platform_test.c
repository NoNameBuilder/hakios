/*
 * The WCN3990's platform pieces (drivers/board/wifi3990_platform.c), run as they are against
 * recording fakes: the command database's address for rfclka1 (present or absent), the RPMh
 * write and its lock, TrustZone's extra-buffer call, the page allocation around it, and the
 * cache flushes before it. New
 * beside wifi3990_test.c rather than in it: that test already defines the XO and hypervisor
 * hooks strong with fakes of its own, and this file is the strong definitions themselves.
 *
 *   wifi3990_platform_test SCENARIO      one scenario a process: the driver keeps its state in statics
 */
#include <stdlib.h>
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

static uint32_t fake_xo_address = 0x42340;	/* rfclka1's address when present (type 4, a VRM); 0: absent */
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

/* The page the tables live in (strong, over fakekernel.c's weak ones): counted, and its
 * allocation and freeing bracket the call in `events' -- held until the call returns. */
static unsigned alloc_n, free_n;
static vm_size_t alloc_size;
static bool alloc_fail;

int
kmem_alloc(void *map, vm_offset_t *address, vm_size_t size, int flags, int tag)
{
	int status;

	if (alloc_fail) {
		return KERN_FAILURE;
	}
	status = kmem_alloc_contig(map, address, size, PAGE_MASK, 0, 0, flags, tag);
	if (status == KERN_SUCCESS) {
		event('A');
		alloc_n++;
		alloc_size = size;
	}
	return status;
}

void
kmem_free(void *map __unused, vm_offset_t address, vm_size_t size __unused)
{
	event('D');
	free_n++;
	free((void *)address);
}

struct scm_snap {
	uint64_t fn, arginfo;
	uint64_t x2, x3, x4, x5;	/* the memory table, 16, the source, the extra buffer */
	uint64_t session;		/* x6, inside the wrapper: 0 on a call's first try */
	uint64_t info_addr, info_size;
	uint32_t src;
	uint64_t extra[7];
	uint32_t dst[3][6];		/* three destinations, 24 bytes (six words) each */
	uint64_t dst_phys, dst_size, src_size;
};

static struct scm_snap snaps[4];
static unsigned scm_n;
static int scm_fail_first;	/* call number (from 1) to refuse; 0: refuse none */

static int
test_scm_call_ext(uint64_t function, uint64_t arguments, uint64_t first, uint64_t second, uint64_t third,
    uint64_t extra, uint64_t *answer)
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
	s->x2 = first;
	s->x3 = second;
	s->x4 = third;
	s->x5 = extra;
	s->session = 0;
	memcpy(&s->info_addr, (const void *)(uintptr_t)first, sizeof(uint64_t));
	memcpy(&s->info_size, (const void *)(uintptr_t)first + 8, sizeof(uint64_t));
	memcpy(&s->src, (const void *)(uintptr_t)third, sizeof(s->src));
	memcpy(s->extra, (const void *)(uintptr_t)extra, sizeof(s->extra));
	s->src_size = s->extra[0];
	s->dst_phys = s->extra[1];
	s->dst_size = s->extra[2];
	memcpy(s->dst, (const void *)(uintptr_t)s->dst_phys,
	    s->dst_size < sizeof(s->dst) ? (size_t)s->dst_size : sizeof(s->dst));
	scm_n++;
	if ((int)scm_n == scm_fail_first) {
		return -5;
	}
	*answer = 0;
	return 0;
}
#define hakios_scm_call_ext test_scm_call_ext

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
	alloc_n = free_n = 0;
	alloc_size = 0;
	alloc_fail = false;
	scm_n = 0;
	scm_fail_first = 0;
	fake_xo_address = 0x42340;
	looked_up[0] = '\0';
	memset(snaps, 0, sizeof(snaps));
}

static void
check_vm(const uint32_t got[6], uint32_t vmid, const char *what)
{
	CHECK(got[0] == vmid && got[1] == 6 && got[2] == 0 && got[3] == 0 && got[4] == 0 && got[5] == 0,
	    "%s: {%#x, %#x, %#x, %#x, %#x, %#x}, want {%#x, 6, 0, 0, 0, 0}", what, got[0], got[1], got[2], got[3],
	    got[4], got[5], vmid);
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
	CHECK(s->session == 0, "call %u: x6 holds the (first-try) session, 0 (%#llx)", call,
	    (unsigned long long)s->session);
	CHECK(s->x3 == 16, "call %u: x3 is the memory table's 16 bytes (%#llx)", call, (unsigned long long)s->x3);
	CHECK(s->x4 - s->x2 == 64 && s->dst_phys - s->x2 == 128 && s->x5 - s->x2 == 240,
	    "call %u: source +64, destinations +128, extra +240 (offsets %#llx, %#llx, %#llx)", call,
	    (unsigned long long)(s->x4 - s->x2), (unsigned long long)(s->dst_phys - s->x2),
	    (unsigned long long)(s->x5 - s->x2));
	CHECK(s->extra[0] == 4 && s->extra[1] == s->dst_phys && s->extra[3] == 0 && s->extra[4] == 0 &&
	    s->extra[5] == 0 && s->extra[6] == 0,
	    "call %u: extra {%#llx, %#llx, %#llx, %#llx, %#llx, %#llx, %#llx}, want {4, dst, size, 0, 0, 0, 0}",
	    call, (unsigned long long)s->extra[0], (unsigned long long)s->extra[1],
	    (unsigned long long)s->extra[2], (unsigned long long)s->extra[3], (unsigned long long)s->extra[4],
	    (unsigned long long)s->extra[5], (unsigned long long)s->extra[6]);
	CHECK(s->info_addr == 0x97500000 && s->info_size == 0x180000, "call %u: the memory %#llx + %#llx", call,
	    (unsigned long long)s->info_addr, (unsigned long long)s->info_size);
	CHECK(s->src == 0x3 && s->src_size == 4, "call %u: the source is HLOS, 4 bytes (%#x, %#llx)", call, s->src,
	    (unsigned long long)s->src_size);
}

/* ---- the scenarios ------------------------------------------------------------------------------ */

static void
xo_present(void)
{
	reset();
	CHECK(hakios_wifi3990_xo_enable() == NULL, "on");
	CHECK(SAME(looked_up, "rfclka1"), "looked up %s", looked_up);
	CHECK(send_n == 1 && send_count == 1, "one write of one word (%u of %u)", send_n, send_count);
	CHECK(send_addr[3] == 0x42344 && send_data[3] == 1, "rfclka1+4 <- 1 (%#x <- %u)", send_addr[3], send_data[3]);
	CHECK(send_under_lock && lock_n == 1 && unlock_n == 1, "under RPMh's lock (%u/%u)", lock_n, unlock_n);
	CHECK(hakios_wifi3990_xo_enable() == NULL && send_n == 1, "on again says nothing and writes nothing");
	hakios_wifi3990_xo_disable();
	CHECK(send_n == 2 && send_addr[3] == 0x42344 && send_data[3] == 0, "off: rfclka1+4 <- 0");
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
xo_not_vrm(void)
{
	const char *problem;

	reset();
	fake_xo_address = 0x12340;	/* present, but type 1: not a VRM clock */
	problem = hakios_wifi3990_xo_enable();
	CHECK(problem != NULL && strstr(problem, "not a VRM") != NULL, "said: %s", problem ? problem : "no problem");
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
	CHECK(snaps[0].dst_size == 72 && snaps[0].extra[2] == 72,
	    "extra[2]: three destinations, 72 bytes (%#llx)", (unsigned long long)snaps[0].dst_size);
	check_vm(snaps[0].dst[0], 0xf, "dst[0] (MSS_MSA)");
	check_vm(snaps[0].dst[1], 0x18, "dst[1] (WLAN)");
	check_vm(snaps[0].dst[2], 0x19, "dst[2] (WLAN_CE)");
	CHECK(alloc_n == 1 && free_n == 1 && alloc_n == free_n, "one page allocated and freed (%u/%u)", alloc_n,
	    free_n);
	CHECK(alloc_size == PAGE_SIZE, "a whole page (%#llx)", (unsigned long long)alloc_size);
	CHECK(flush_n == 1, "the whole page flushed once (%u)", flush_n);
	CHECK(SAME(events, "AFSD"), "allocated, flushed before the call, freed after it: %s", events);
	CHECK(flush_start[0] == (uintptr_t)snaps[0].x2 && flush_end[0] - flush_start[0] == PAGE_SIZE,
	    "the flushed page is the tables' page");
	CHECK(flush_start[0] <= (uintptr_t)snaps[0].x5 && flush_end[0] >= (uintptr_t)snaps[0].x5 + sizeof(snaps[0].extra),
	    "the flush covers the extra buffer too");
	CHECK(hakios_wifi3990_hyp_assign(0, 0x180000) != NULL && scm_n == 1, "no address refused, call-free");
	alloc_fail = true;
	CHECK(hakios_wifi3990_hyp_assign(0x97500000, 0x180000) != NULL && scm_n == 1,
	    "no page: refused, call-free (the rollback's page fails too)");
	alloc_fail = false;
}

static void
hyp_assign_rollback(void)
{
	reset();
	scm_fail_first = 1;
	CHECK(hakios_wifi3990_hyp_assign(0x97500000, 0x180000) != NULL, "the refusal said");
	CHECK(scm_n == 2, "the assignment and its rollback (%u)", scm_n);
	check_scm_head(1);
	CHECK(snaps[1].dst_size == 24 && snaps[1].extra[2] == 24,
	    "extra[2]: rolled back to one destination, 24 bytes (%#llx)", (unsigned long long)snaps[1].dst_size);
	check_vm(snaps[1].dst[0], 0x3, "rollback dst (HLOS)");
	CHECK(alloc_n == 2 && free_n == 2 && flush_n == 2, "two pages, two flushes (%u/%u, %u)", alloc_n, free_n,
	    flush_n);
	CHECK(SAME(events, "AFSD" "AFSD"), "each page flushed before its call, freed after it: %s", events);
}

static void
hyp_release(void)
{
	reset();
	CHECK(hakios_wifi3990_hyp_release(0x97500000, 0x180000) == NULL, "released");
	CHECK(scm_n == 1, "one call (%u)", scm_n);
	check_scm_head(0);
	CHECK(snaps[0].dst_size == 24 && snaps[0].extra[2] == 24,
	    "extra[2]: HLOS alone, 24 bytes (%#llx)", (unsigned long long)snaps[0].dst_size);
	check_vm(snaps[0].dst[0], 0x3, "release dst (HLOS)");
	CHECK(alloc_n == 1 && free_n == 1 && flush_n == 1, "one page, one flush (%u/%u, %u)", alloc_n, free_n,
	    flush_n);
	CHECK(SAME(events, "AFSD"), "flushed before the call, freed after it: %s", events);
	scm_fail_first = 2;
	CHECK(hakios_wifi3990_hyp_release(0x97500000, 0x180000) != NULL, "a refused release said");
	CHECK(hakios_wifi3990_hyp_release(0, 0) != NULL && scm_n == 2, "no memory refused, call-free");
}

int
main(int argc, char **argv)
{
	static const struct { const char *name; void (*run)(void); } scenarios[] = {
		{ "xo_present", xo_present }, { "xo_absent", xo_absent }, { "xo_not_vrm", xo_not_vrm },
		{ "xo_send_fails", xo_send_fails },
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
