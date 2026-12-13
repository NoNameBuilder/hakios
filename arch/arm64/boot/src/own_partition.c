/* Part of the loader (included by loader.c, not compiled alone): the one partition a write may reach: is this it?. */
/*
 * Is this partition the one a write may reach? Everything about it has to be what it was when the
 * port was set up; one field out of place and nothing is written this run. The GPT name is
 * never consulted: the entry keeps its stock name (userdata) on the phone, and it is this
 * partition by its place -- the GUIDs, LBAs and size storage { } gives, exactly.
 *
 * One exception, by name: an entry named exactly "hakios" (the triple-boot
 * layout) is recognised by that name instead of its place, provided the
 * GUIDs, unit and size are still the ones storage { } gives. A "hakios"
 * entry that fails those checks, or a second one, refuses every write this
 * run; with no "hakios" entry at all the fixed place above decides, exactly
 * as before. The scan covers every listed entry: firmware lists partitions
 * in its own order, so a GPT-number window cannot be applied there -- the
 * GUID/unit/size cross-checks below take its place.
 */
static int hakios_name_seen;		/* an entry named "hakios" was listed: no fixed-place fallback */
static int hakios_name_count;		/* how many entries the name has matched this listing */

static int
name_is_hakios(const char *n)
{
	static const char want[] = "hakios";
	unsigned i;

	for (i = 0; want[i] != 0; i++) {
		if (n[i] != want[i]) {
			return 0;
		}
	}
	return n[i] == 0;
}

static int
block_is_hakios(const efi_partition_info *info, const efi_block_io *bio, const struct loader_block_part *bp)
{
	const char *why = NULL;

	hakios_name_seen = 1;
	if (++hakios_name_count > 1) {
		print("ufs: hakios: name matches more than one partition: no write will be served\n");
		block_write_part = -1;
		return 0;
	}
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
	}
	if (why != NULL) {
		print("ufs: hakios: no write will be served: %s\n", why);
		block_write_part = -1;
		return 0;
	}
	print("ufs: hakios partition found by name (LBA %d..%d of unit 0): its blocks from %d on may be written this run\n",
	    info->start_lba, info->end_lba, BLOCK_WRITE_FIRST);
	return 1;
}

static int
block_is_darwin(const efi_partition_info *info, const efi_block_io *bio, const struct loader_block_part *bp)
{
	static const char name[] = "darwin";
	const char *why = NULL;

	if (name_is_hakios(bp->name)) {
		return block_is_hakios(info, bio, bp);
	}
	if (hakios_name_seen) {
		return 0;		/* a "hakios" entry exists: fixed place does not decide */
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
	print("ufs: darwin: no partition named hakios: fixed slot32 place accepted\n");
	print("ufs: darwin (LBA %d..%d of unit 0): its blocks from %d on may be written this run\n",
	    info->start_lba, info->end_lba, BLOCK_WRITE_FIRST);
	return 1;
}
