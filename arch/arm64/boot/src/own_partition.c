/* Part of the loader (included by loader.c, not compiled alone): the one partition a write may reach: is this it?. */
/*
 * Is this partition the one a write may reach? Everything about it has to be what it was when the
 * port was set up; one field out of place and nothing is written this run. The GPT name is
 * never consulted: the entry keeps its stock name (userdata) on the phone, and it is this
 * partition by its place -- the GUIDs, LBAs and size storage { } gives, exactly.
 *
 * One exception, by name: an entry named exactly "hakios", "userdata" or
 * "darwin" is recognised by that name instead of its place, provided the
 * GUIDs, unit and size are still the ones storage { } gives and block 0
 * carries an APFS container (NXSB magic): a valid root. An invalid
 * candidate is skipped; a second valid one refuses every write this run.
 * With no candidate entry at all the fixed place above decides, exactly
 * as before. The scan covers every listed entry: firmware lists partitions
 * in its own order, so a GPT-number window cannot be applied there -- the
 * GUID/unit/size/NXSB checks below take its place.
 */
static int cand_name_seen;		/* a hakios/userdata/darwin entry was listed: no fixed-place fallback */
static int cand_valid_count;		/* candidates that passed every check this listing */
static int cand_place_accepted;	/* the fixed place was accepted before any candidate appeared */
static uint8_t cand_probe[4096];	/* candidate block 0, for the NXSB check */

static const char *
cand_name(const char *n)
{
	static const char *const wants[] = { "hakios", "userdata", "darwin" };
	unsigned w, i;

	for (w = 0; w < sizeof(wants) / sizeof(wants[0]); w++) {
		for (i = 0; wants[w][i] != 0; i++) {
			if (n[i] != wants[w][i]) {
				break;
			}
		}
		if (wants[w][i] == 0 && n[i] == 0) {
			return wants[w];
		}
	}
	return NULL;
}

static int
block_is_candidate(const char *cand, const efi_partition_info *info, const efi_block_io *bio, const struct loader_block_part *bp)
{
	const char *why = NULL;
	int entry = (int)(bp - block_shared.part);
	uint64_t lba;

	cand_name_seen = 1;
	if (BLOCK_DARWIN_LAST == 0 || BLOCK_DARWIN_LAST < BLOCK_DARWIN_FIRST) {
		why = "this board's file does not say which partition that is (storage { })";
	} else if (memcmp(&info->type_guid, &PLAT->own.type, sizeof(efi_guid)) != 0) {
		why = "its type GUID is not the one it had";
	} else if (memcmp(&info->unique_guid, &PLAT->own.unique, sizeof(efi_guid)) != 0) {
		why = "its unique GUID is not the one it had";
	} else if (bp->unit != 0) {
		why = "it is not on the first logical unit";
	} else if (bp->block_size != 4096 || bp->blocks != BLOCK_DARWIN_LAST - BLOCK_DARWIN_FIRST + 1) {
		why = "its blocks are not what they were";
	} else if (bio->media->read_only) {
		why = "UEFI gives it out read only";
	} else {
		/* a valid root is an APFS container: NXSB magic at block 0 offset 32
		 * (fs/apfs/apfs_format.h APFS_NX_MAGIC). On the raw-GPT path the bio is
		 * the whole unit, so block 0 is at the entry's start LBA there. */
		lba = (bp->flags & BLOCK_PART_RAW_GPT) != 0 ? info->start_lba : 0;
		if (EFI_ERROR(bio->read_blocks(bio, bio->media->media_id, lba, 1, cand_probe))) {
			why = "block 0 cannot be read";
		} else if (memcmp(cand_probe + 32, "NXSB", 4) != 0) {
			why = "no NXSB magic at block 0: not a valid root";
		}
	}
	if (why != NULL) {
		print("ufs: partition named %s (entry %d): invalid root: %s\n", cand, entry, why);
		if (cand_valid_count == 0 && cand_place_accepted) {
			block_write_part = -1;	/* a named candidate exists: the place does not decide */
			cand_place_accepted = 0;
		}
		return 0;
	}
	if (++cand_valid_count > 1) {
		print("ufs: partition named %s (entry %d): multiple valid roots: no write will be served\n", cand, entry);
		block_write_part = -1;
		cand_place_accepted = 0;
		return 0;
	}
	print("ufs: partition named %s (entry %d): valid root (NXSB at block 0): its blocks from %d on may be written this run\n",
	    cand, entry, BLOCK_WRITE_FIRST);
	return 1;
}

static int
block_is_darwin(const efi_partition_info *info, const efi_block_io *bio, const struct loader_block_part *bp)
{
	static const char name[] = "darwin";
	const char *why = NULL;

	{
		const char *cand = cand_name(bp->name);

		if (cand != NULL) {
			return block_is_candidate(cand, info, bio, bp);
		}
	}
	if (cand_name_seen) {
		return 0;		/* a named candidate exists: fixed place does not decide */
	}

	if (info->start_lba != BLOCK_DARWIN_FIRST || info->end_lba != BLOCK_DARWIN_LAST) {
		return 0;               /* another partition's place: nothing to say about it */
	}
	if (BLOCK_DARWIN_LAST == 0 || BLOCK_DARWIN_LAST < BLOCK_DARWIN_FIRST) {
		why = "this board's file does not say which partition that is (storage { })";
	} else if (memcmp(&info->type_guid, &PLAT->own.type, sizeof(efi_guid)) != 0) {
		why = "its type GUID is not the one it had";
	} else if (memcmp(&info->unique_guid, &PLAT->own.unique, sizeof(efi_guid)) != 0) {
		why = "its unique GUID is not the one it had";
	} else if (bp->unit != 0) {
		/* the first unit UEFI lists: this firmware's device paths say no logical unit number
		 * (device_path_print finds no 3.19 node), so bp->lun is 0xff for every unit */
		why = "it is not on the first logical unit";
	} else if (bp->block_size != 4096 || bp->blocks != BLOCK_DARWIN_LAST - BLOCK_DARWIN_FIRST + 1) {
		why = "its blocks are not what they were";
	} else if (bio->media->read_only) {
		why = "UEFI gives it out read only";
	}
	if (why != NULL) {
		print("ufs: darwin: no write will be served: %s\n", why);
		return 0;
	}
	{
		int same = 1;
		for (unsigned i = 0; i < sizeof(name); i++) {
			if (bp->name[i] != name[i]) {
				same = 0;
				break;
			}
		}
		if (!same) {
			print("ufs: darwin partition named %s accepted\n", bp->name);
		}
	}
	cand_place_accepted = 1;
	print("ufs: darwin: no partition named hakios, userdata or darwin: fixed slot32 place accepted\n");
	print("ufs: darwin (LBA %d..%d of unit 0): its blocks from %d on may be written this run\n",
	    info->start_lba, info->end_lba, BLOCK_WRITE_FIRST);
	return 1;
}
