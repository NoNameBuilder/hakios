/*
 * The WCN3990's XO clock and the hypervisor assignment of its MSA memory (board/wifi3990.h's
 * hooks, board/wifi3990_platform.h): defined here strong, over board/wifi3990.c's weak "not
 * wired" defaults. board/wifi3990.c calls them on its power-on path (XO after the rails,
 * the MSA assignment once the firmware's regions check, the release first in rollback);
 * drivers.c starts that exchange at wifi>=1. Both files reach the kernel tree with the
 * wlfw message descriptions (kernel/build.sh), without which wifi3990.c's stub refuses.
 *
 * The XO is the rfclka1 resource of the command database, asked the way Linux's clk-rpmh asks
 * it (clk-rpmh.c: its address, +4 to enable): 1 to switch it on, 0 to give it back, through
 * RPMh under its lock (board/regulator.h's hakios_regulator_rpmh_send(), board/regulator.c's
 * regulator_write()). Absent from the database it is said and refused, never silently passed
 * over: stock sdmmagpie's icnss has no clocks in its device tree at all and ignores its
 * cxo_ref pin, so whether this SoC needs the vote at all is exactly what the database's saying
 * rfclka1 or not decides -- a database without it is a different machine, not a machine that
 * needs nothing.
 *
 * The assignment is Linux secure_buffer.c's qcom_scm_mem_prot_assign() as board/mpss.c's
 * rmtfs_share() makes the same call: SCM_MEM_PROT_ASSIGN (board/scm.h) with seven logical
 * arguments -- the memory, who has it (HLOS), who is to have it (the modem's MSA and the WLAN
 * VMs, read and write) -- the first three in x2..x4 and the rest in the extra buffer x5 points
 * at, all of it in one flushed page held until the call returns, as rmtfs_share() does. A
 * refusal is rolled back to HLOS alone, as icnss.c rolls it back, before it is said.
 *
 * Giving the memory back: board/wifi3990.c tracks the assignment and calls
 * hakios_wifi3990_hyp_release() below first in its shared rollback/off path, before transport,
 * XO and rails fall (once only; a refusal there never blocks power-off). Quiesce keeps the
 * assignment, as it keeps the rails: it sends nothing and the run is ending anyway.
 */
#include <mach/vm_param.h>
#include <vm/vm_kern.h>
#include <vm/vm_kern_xnu.h>  /* xnu-12377: the KMA flags and kmem_alloc moved to the internal header */
#include "kernel.h"
#include "regulator.h"
#include "cache.h"
#include "scm.h"
#include "wifi3990.h"
#include "wifi3990_platform.h"

extern void hakios_rpmh_lock(void);
extern void hakios_rpmh_unlock(void);

/* ---- the XO clock ------------------------------------------------------------------------------- */

static uint32_t xo_address;	/* rfclka1 in the command database; 0: not looked up yet */
static bool xo_on;		/* voted on (set before the send, as board/regulator.h's *asked) */

/* rfclka1 <- value through RPMh, under its lock (board/regulator.c's regulator_write()) */
static const char *
xo_write(uint32_t value)
{
	uint32_t address = xo_address + 4;	/* clk-rpmh.c: the enable is at the address + 4 */
	const char *problem;

	hakios_rpmh_lock();
	problem = hakios_regulator_rpmh_send(&address, &value, 1);
	hakios_rpmh_unlock();
	return problem;
}

const char *
hakios_wifi3990_xo_enable(void)
{
	const char *problem;

	if (xo_on) {
		return NULL;
	}
	if (xo_address == 0) {
		xo_address = hakios_regulator_cmd_db_address("rfclka1");
	}
	if (xo_address == 0) {
		return "the rfclka1 clock is not in the command database";
	}
	if ((xo_address >> 16 & 0xf) != 4) {	/* a VRM clock, as board/regulator.c checks */
		return "rfclka1 is not a VRM clock";
	}
	xo_on = true;	/* before the send: a vote only not answered may be in force */
	problem = xo_write(1);
	return problem;
}

void
hakios_wifi3990_xo_disable(void)
{
	if (!xo_on) {
		return;
	}
	xo_on = false;
	(void)xo_write(0);
}

/* ---- the MSA memory, handed to the modem and the WLAN VMs --------------------------------------- */

#define VMID_HLOS		0x3	/* secure_buffer.h */
#define VMID_MSS_MSA		0xf
#define VMID_WLAN		0x18
#define VMID_WLAN_CE		0x19
#define VM_PERM_RW		6	/* PERM_READ | PERM_WRITE */

struct hyp_vm {				/* board/mpss.c's destination, as secure_buffer.c's scm_vm_info */
	uint32_t vmid, perm;
	uint64_t context;
	uint32_t context_size, unused;
};

/* The one page TrustZone reads, at board/mpss.c's rmtfs_share() offsets: the memory at +0,
 * the source at +64, the destinations at +128 (24 bytes each), the extra buffer at +240. */
struct hyp_page {
	uint64_t address, size;		/* +0: the memory (secure_buffer.c's mem_prot_info[]) */
	uint64_t pad0[6];
	uint32_t src[1];		/* +64: who has it: HLOS alone, 4 bytes of it */
	uint32_t pad1[15];
	struct hyp_vm dst[3];		/* +128: who is to have it */
	uint8_t pad2[40];
	uint64_t extra[7];		/* +240: the logical arguments past the third */
};

_Static_assert(sizeof(struct hyp_vm) == 24, "a destination is 24 bytes");
_Static_assert(sizeof(struct hyp_page) == 240 + 7 * 8, "the page ends with the extra buffer");

/*
 * One assignment of address+size from HLOS to the first `count' of dst, in a page of ours held
 * until the call returns (board/mpss.c's rmtfs_share()): the page flushed whole before the
 * call, x2 the memory table, x3 its 16 bytes, x4 the source, x5 the extra buffer holding
 * {source size, destinations, their size, 0, 0, 0, 0}. True when TrustZone has made it: the
 * call's status and its answer both say so (board/mpss.c).
 */
static bool
hyp_assign_to(uint64_t address, uint32_t size, const struct hyp_vm *dst, unsigned count)
{
	struct hyp_page *page;
	vm_offset_t memory = 0;
	uint64_t answer = ~0ull;
	int status;

	if (count > 3) {
		return false;
	}
	if (kmem_alloc(kernel_map, &memory, PAGE_SIZE, KMA_KOBJECT | KMA_ZERO | KMA_DATA, VM_KERN_MEMORY_IOKIT) != KERN_SUCCESS) {
		return false;
	}
	page = (void *)memory;
	page->address = address;
	page->size = size;
	page->src[0] = VMID_HLOS;
	for (unsigned i = 0; i < count; i++) {
		page->dst[i] = dst[i];
	}
	page->extra[0] = sizeof(page->src);	/* the fourth logical argument: the source's size */
	page->extra[1] = kvtophys((vm_offset_t)&page->dst[0]);
	page->extra[2] = count * sizeof(page->dst[0]);
	page->extra[3] = 0;			/* the rest of the zero page stays 0 */
	hakios_cache_flush(memory, memory + PAGE_SIZE);
	status = hakios_scm_call_ext(SCM_64 | SCM_SIP | SCM_MEM_PROT_ASSIGN, SCM_MEM_PROT_ARGS,
	    kvtophys(memory), 16, kvtophys((vm_offset_t)&page->src[0]),
	    kvtophys((vm_offset_t)page->extra), &answer);
	kmem_free(kernel_map, memory, PAGE_SIZE);
	return status == 0 && answer == 0;
}

const char *
hakios_wifi3990_hyp_assign(uint64_t address, uint32_t size)
{
	struct hyp_vm dst[3] = {
		{ VMID_MSS_MSA, VM_PERM_RW, 0, 0, 0 },
		{ VMID_WLAN, VM_PERM_RW, 0, 0, 0 },
		{ VMID_WLAN_CE, VM_PERM_RW, 0, 0, 0 },
	};

	if (address == 0 || size == 0) {
		return "no MSA memory is described for the WCN3990";
	}
	if (hyp_assign_to(address, size, dst, 3)) {
		return NULL;
	}
	/* refused: give it to HLOS alone again, as icnss.c does, then say so */
	dst[0] = (struct hyp_vm){ VMID_HLOS, VM_PERM_RW, 0, 0, 0 };
	(void)hyp_assign_to(address, size, dst, 1);
	return "TrustZone would not give the MSA memory to the modem and the WLAN";
}

const char *
hakios_wifi3990_hyp_release(uint64_t address, uint32_t size)
{
	struct hyp_vm dst[1] = { { VMID_HLOS, VM_PERM_RW, 0, 0, 0 } };

	if (address == 0 || size == 0) {
		return "no MSA memory is described for the WCN3990";
	}
	if (hyp_assign_to(address, size, dst, 1)) {
		return NULL;
	}
	return "TrustZone would not take the MSA memory back from the modem and the WLAN";
}
