/*
 * The WCN3990's XO clock and the hypervisor assignment of its MSA memory (board/wifi3990.h's
 * hooks, board/wifi3990_platform.h): defined here strong, over board/wifi3990.c's weak "not
 * wired" defaults, and not called by anything yet -- no build-list entry, as board/wifi3990.c
 * itself (board/lcdb.c's company).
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
 * rmtfs_share() makes the same call: SCM_MEM_PROT_ASSIGN (board/scm.h) with seven arguments --
 * the memory, who has it (HLOS), who is to have it (the modem's MSA and the WLAN VMs, read and
 * write) -- the tables written out to memory first. A refusal is rolled back to HLOS alone, as
 * icnss.c rolls it back, before it is said.
 *
 * Not done, on purpose: giving the memory back on switch-off. board/wifi3990.c's rollback is
 * transport, XO, rails, with no point in it where the firmware is stopped and the MSA memory
 * can safely change hands (it runs until its rails fall, and hakios_wifi3990_quiesce() sends
 * nothing), and no state tracking an assignment to undo. hakios_wifi3990_hyp_release() below
 * is that undo, ready for whoever gives the rollback that shape; until then a failed
 * assignment undoes itself and a successful one is simply assigned again at the next on().
 */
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

struct hyp_info {			/* secure_buffer.c's mem_prot_info[] */
	uint64_t address, size;
};
struct hyp_vm {				/* secure_buffer.c's scm_vm_info */
	uint32_t vmid, perm, reserved[2];
};

static struct hyp_info hyp_memory;
static struct hyp_vm hyp_src[1], hyp_dst[3];

/*
 * One assignment of hyp_memory from hyp_src to the first `count' of hyp_dst, tables flushed to
 * memory first (secure_buffer.c flushes before the call, as board/mpss.c's rmtfs_share() does).
 * True when TrustZone has made it: the caller's status and its answer both say so (board/mpss.c).
 */
static bool
hyp_assign_to(const struct hyp_vm *dst, unsigned count)
{
	uint64_t answer = ~0ull;
	int status;

	hakios_cache_flush((uintptr_t)&hyp_memory, (uintptr_t)&hyp_memory + sizeof(hyp_memory));
	hakios_cache_flush((uintptr_t)hyp_src, (uintptr_t)hyp_src + sizeof(hyp_src));
	hakios_cache_flush((uintptr_t)dst, (uintptr_t)dst + count * sizeof(*dst));
	status = hakios_scm_call7(SCM_64 | SCM_SIP | SCM_MEM_PROT_ASSIGN, SCM_MEM_PROT_ARGS,
	    kvtophys((vm_offset_t)&hyp_memory), sizeof(hyp_memory), kvtophys((vm_offset_t)hyp_src),
	    sizeof(hyp_src), kvtophys((vm_offset_t)dst), count * sizeof(*dst), 0, &answer);
	return status == 0 && answer == 0;
}

const char *
hakios_wifi3990_hyp_assign(uint64_t address, uint32_t size)
{
	if (address == 0 || size == 0) {
		return "no MSA memory is described for the WCN3990";
	}
	hyp_memory = (struct hyp_info){ address, size };
	hyp_src[0] = (struct hyp_vm){ VMID_HLOS, VM_PERM_RW, { 0, 0 } };
	hyp_dst[0] = (struct hyp_vm){ VMID_MSS_MSA, VM_PERM_RW, { 0, 0 } };
	hyp_dst[1] = (struct hyp_vm){ VMID_WLAN, VM_PERM_RW, { 0, 0 } };
	hyp_dst[2] = (struct hyp_vm){ VMID_WLAN_CE, VM_PERM_RW, { 0, 0 } };
	if (hyp_assign_to(hyp_dst, 3)) {
		return NULL;
	}
	/* refused: give it to HLOS alone again, as icnss.c does, then say so */
	hyp_dst[0] = (struct hyp_vm){ VMID_HLOS, VM_PERM_RW, { 0, 0 } };
	(void)hyp_assign_to(hyp_dst, 1);
	return "TrustZone would not give the MSA memory to the modem and the WLAN";
}

const char *
hakios_wifi3990_hyp_release(uint64_t address, uint32_t size)
{
	if (address == 0 || size == 0) {
		return "no MSA memory is described for the WCN3990";
	}
	hyp_memory = (struct hyp_info){ address, size };
	hyp_src[0] = (struct hyp_vm){ VMID_HLOS, VM_PERM_RW, { 0, 0 } };
	hyp_dst[0] = (struct hyp_vm){ VMID_HLOS, VM_PERM_RW, { 0, 0 } };
	if (hyp_assign_to(hyp_dst, 1)) {
		return NULL;
	}
	return "TrustZone would not take the MSA memory back from the modem and the WLAN";
}
