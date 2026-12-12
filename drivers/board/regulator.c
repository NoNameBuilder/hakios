/*
 * A regulator asked of RPMh by name, and its vote given back: board/ft5x06.c's
 * supply_on/supply_off, once for the touch drivers that each had them
 * (board/ft5x06.c, board/fts.c, board/goodix.c).
 *
 * The command database and RPMh's sequencer (the SoC file's rpmh { },
 * board/board.h) are mapped here, lazily, on the first ask. The resource must
 * be a regulator: its address has 4 in bits 19:16. One request asks the
 * voltage verbatim, the enable and the LDO high-performance mode;
 * withdrawing asks only the enable, so another driver wanting the regulator
 * on is not undone. `*asked' is set to the regulator's address before the
 * asking request is sent, whether it goes through or not, so a vote that may
 * be in force is withdrawn again; a withdrawal when `*asked' is 0 asks
 * nothing. Without RPMh's lock when `leaving' (the run's end: the other
 * cores are stopped, one of them perhaps holding it), and spun waits then,
 * slept waits otherwise.
 */

#include "kernel.h"
#include "board.h"
#include "log.h"
#include "regulator.h"
#include "mmio.h"
#include "time.h"

extern void hakios_rpmh_lock(void);
extern void hakios_rpmh_unlock(void);

static bool regulator_leaving;          /* the call being made is on the way out */

static void __attribute__((unused))    /* (not where a test stands in for board/rpmh.h) */
regulator_wait_us(uint32_t us)
{
	if (regulator_leaving) {
		spin_us(us);
	} else {
		sleep_us(us);
	}
}

#define sleep_us regulator_wait_us      /* (for RPMh's waits, included below) */
#include "rpmh.h"                       /* a slot set's registers, and one request through it */
#undef sleep_us

#include "cmd_db.h"

#define CMD_DB_PHYS             (hakios_board()->rpmh.cmd_db)           /* the SoC file's rpmh { } */
#define CMD_DB_SIZE             (hakios_board()->rpmh.cmd_db_size)
#define RSC_PHYS                (hakios_board()->rpmh.rsc)      /* the application processor's "DRV 2" */
#define RSC_SIZE                0x10000UL

static vm_offset_t rsc, cmd_db;         /* mapped on the first ask, kept after */
static bool regulator_mapped;           /* the mapping has been tried */

/* RPMh and its command database mapped, if the SoC file says where they are. */
static bool
regulator_ensure_mapped(void)
{
	const struct hakios_board *b = hakios_board();

	if (b == NULL || b->rpmh.rsc == 0) {
		return false;
	}
	if (rsc != 0 && (cmd_db != 0 || b->rpmh.cmd_db == 0)) {
		return true;
	}
	if (!regulator_mapped) {
		regulator_mapped = true;
		rsc = ml_io_map(RSC_PHYS, RSC_SIZE);
		if (b->rpmh.cmd_db != 0) {
			cmd_db = ml_io_map_wcomb(CMD_DB_PHYS, CMD_DB_SIZE);
		}
	}
	return rsc != 0 && (cmd_db != 0 || b->rpmh.cmd_db == 0);
}

/* A named resource's board-data address (soc: rpmh { } fallback-*), for while no blob base is
 * known; 0 = none there. Exact name only, as in the command database. */
static uint32_t
regulator_fallback_address(const char *name)
{
	const struct hakios_board *b = hakios_board();

	if (b == NULL) {
		return 0;
	}
	for (unsigned i = 0; i < sizeof(b->rpmh.fallback_name) / sizeof(b->rpmh.fallback_name[0]); i++) {
		if (b->rpmh.fallback_name[i] != NULL && strcmp(b->rpmh.fallback_name[i], name) == 0) {
			return b->rpmh.fallback_addr[i];
		}
	}
	return 0;
}

/* The RPMh address of a regulator by its name in the command database the boot loader left, or --
 * while the SoC file names no blob (cmd_db == 0) -- in the board data's fallback table; 0 = none. */
static uint32_t
regulator_address(const char *name)
{
	const struct cmd_db_header *db;

	if (!regulator_ensure_mapped()) {
		hakios_say("regulator: RPMh or its command database is not mapped\n");
		return 0;
	}
	if (cmd_db == 0) {
		return regulator_fallback_address(name);
	}
	db = (const struct cmd_db_header *)cmd_db;
	if (!hakios_cmd_db_valid(db)) {
		hakios_say("regulator: no command database (magic %02x %02x %02x %02x)\n", db->magic[0], db->magic[1],
		    db->magic[2], db->magic[3]);
		return 0;
	}
	return hakios_cmd_db_address(db, CMD_DB_SIZE, name);
}

/* Up to three register writes through RPMh; NULL when done, else what went wrong, said. */
static const char *
regulator_write(const uint32_t *address, const uint32_t *data, unsigned count, bool leaving)
{
	const char *problem;
	bool locking = !leaving;

	regulator_leaving = leaving;
	if (locking) {
		hakios_rpmh_lock();
	}
	problem = hakios_rpmh_send_rsc(rsc, hakios_board()->rpmh.tcs_offset, address, data, count);
	if (locking) {
		hakios_rpmh_unlock();
	}
	regulator_leaving = false;
	if (problem != NULL) {
		hakios_say("regulator: RPMh: %s\n", problem);
	}
	return problem;
}

/* The address of a named resource in the command database mapped above; 0 = none there. */
uint32_t
hakios_regulator_cmd_db_address(const char *name)
{
	return regulator_address(name);
}

/* A rail by level: the command database's entry and its level list, or -- while no blob base is
 * known -- the board data's fallback slot for that name (address and levels alike). */
uint32_t
hakios_regulator_cmd_db_levels(const char *name, uint16_t *levels, unsigned max, unsigned *count)
{
	const struct hakios_board *b = hakios_board();

	if (count != NULL) {
		*count = 0;
	}
	if (!regulator_ensure_mapped()) {
		return 0;
	}
	if (cmd_db != 0) {
		const struct cmd_db_header *db = (const struct cmd_db_header *)cmd_db;

		if (!hakios_cmd_db_valid(db)) {
			return 0;
		}
		return hakios_cmd_db_levels(db, CMD_DB_SIZE, name, levels, max, count);
	}
	if (b == NULL) {
		return 0;
	}
	for (unsigned i = 0; i < sizeof(b->rpmh.fallback_name) / sizeof(b->rpmh.fallback_name[0]); i++) {
		if (b->rpmh.fallback_name[i] != NULL && strcmp(b->rpmh.fallback_name[i], name) == 0) {
			if (levels != NULL && count != NULL) {
				unsigned n = b->rpmh.fallback_level_count[i];

				if (n > max) {
					n = max;
				}
				if (n > sizeof(b->rpmh.fallback_levels[i]) / sizeof(b->rpmh.fallback_levels[i][0])) {
					n = sizeof(b->rpmh.fallback_levels[i]) / sizeof(b->rpmh.fallback_levels[i][0]);
				}
				for (unsigned l = 0; l < n; l++) {
					levels[l] = b->rpmh.fallback_levels[i][l];
				}
				*count = n;
			}
			return b->rpmh.fallback_addr[i];
		}
	}
	return 0;
}

/* One write through RPMh where regulator_write() sends it, without the lock (the caller's). */
const char *
hakios_regulator_rpmh_send(const uint32_t *address, const uint32_t *data, unsigned count)
{
	if (!regulator_ensure_mapped()) {
		return "not mapped";
	}
	return hakios_rpmh_send_rsc(rsc, hakios_board()->rpmh.tcs_offset, address, data, count);
}

const char *
hakios_regulator_vote(const char *name, uint32_t millivolts, uint32_t *asked, bool leaving)
{
	uint32_t base, address[3], data[3];

	if (name == NULL) {
		return "no regulator named";
	}
	base = regulator_address(name);
	if (base == 0 || (base >> 16 & 0xf) != 4) {
		hakios_say("regulator: no RPMh regulator %s (address 0x%x)\n", name, base);
		return "no such regulator";
	}
	address[0] = base + VRM_VOLTAGE;
	address[1] = base + VRM_ENABLE;
	address[2] = base + VRM_MODE;
	data[0] = millivolts;
	data[1] = 1;
	data[2] = VRM_MODE_LDO_HPM;
	hakios_say("regulator %s at 0x%x: %u mV\n", name, base, millivolts);
	*asked = base;
	return regulator_write(address, data, 3, leaving);
}

bool
hakios_regulator_on(const char *name, uint32_t millivolts, uint32_t *asked, bool leaving)
{
	return hakios_regulator_vote(name, millivolts, asked, leaving) == NULL;
}

const char *
hakios_regulator_withdraw(const char *name, uint32_t *asked, bool leaving)
{
	uint32_t address, off = 0;

	if (*asked == 0) {
		return NULL;
	}
	if (!regulator_ensure_mapped()) {
		hakios_say("regulator: RPMh or its command database is not mapped\n");
		return "not mapped";
	}
	address = *asked + VRM_ENABLE;
	hakios_say("regulator %s: vote withdrawn\n", name != NULL ? name : "?");
	{
		const char *problem = regulator_write(&address, &off, 1, leaving);

		if (problem != NULL) {
			return problem;
		}
	}
	*asked = 0;
	return NULL;
}

void
hakios_regulator_off(const char *name, uint32_t *asked, bool leaving)
{
	uint32_t address, off = 0;

	if (*asked == 0) {
		return;
	}
	address = *asked + VRM_ENABLE;
	*asked = 0;
	if (!regulator_ensure_mapped()) {
		return;
	}
	hakios_say("regulator %s: vote withdrawn\n", name != NULL ? name : "?");
	(void)regulator_write(&address, &off, 1, leaving);
}
