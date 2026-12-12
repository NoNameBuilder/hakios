/* Part of the loader (included by loader.c, not compiled alone): the log kept across runs: a raw write to a partition (phone only). */
/* ------------------------------------------------------------------------ */
/* Log persistence: raw write to a GPT partition (phone only)               */

static efi_block_io *
find_log_partition(void)
{
	static const efi_guid part_guid = EFI_PARTITION_INFO_GUID;
	static const efi_guid blk_guid = EFI_BLOCK_IO_GUID;
	/* Only the build-time name: a board whose log partition is called "logfs" passes
	 * -DLOG_PARTITION='u"logfs"'. Naming it here as well would make every Samsung board
	 * write its log over that partition, whose format is the vendor's own (A71: never write logfs). */
	static const char16 *const wants[] = { LOG_PARTITION };
	efi_handle *handles;
	uint64_t count;

	if (EFI_ERROR(BS->locate_handle_buffer(ByProtocol, &part_guid, NULL, &count, &handles))) {
		return NULL;
	}
	for (unsigned w = 0; w < sizeof(wants) / sizeof(wants[0]); w++) {
		const char16 *want = wants[w];

		for (uint64_t i = 0; i < count; i++) {
			efi_partition_info *info;
			efi_block_io *bio;
			int match = 1;

			if (EFI_ERROR(BS->handle_protocol(handles[i], &part_guid, (void **)&info)) || info->type != 2) {
				continue;
			}
			for (unsigned k = 0; k < sizeof(info->name) / sizeof(info->name[0]) && (want[k] != 0 || info->name[k] != 0); k++) {
				if (info->name[k] != want[k]) {
					match = 0;
					break;
				}
			}
			if (match && !EFI_ERROR(BS->handle_protocol(handles[i], &blk_guid, (void **)&bio))) {
				BS->free_pool(handles);
				return bio;
			}
		}
	}
	BS->free_pool(handles);
	return NULL;
}

/*
 * The "staged" buffer holds the loader log followed by the kernel log of the
 * last run. It is what gets written to the log partition and what the host
 * fetches over USB (fastboot get_staged).
 */
static char out_buf[2 * 1024 * 1024];
/* the storage's reads for the kernel land here (block_poll); also where the log is read back */
#define BLOCK_BUFFER_SIZE  (4u << 20)
static uint8_t block_buffer[BLOCK_BUFFER_SIZE] __attribute__((aligned(0x2000)));
static const char *staged_data = out_buf;   /* what "upload" sends: normally the log in out_buf */
static uint64_t staged_len;
/*
 * Where the last run's kernel log is in out_buf, from its separator to its end marker. It stays after the
 * loader's own log until the next run begins: a log composed again ("oem log", a write of the partition)
 * used to be the loader's alone, and a host that asked for the log just after the kernel came back got
 * that and not what the kernel said.
 */
static uint64_t kernel_part_at, kernel_part_len;

/* what compose_logs() leaves for the loader's log beside the kernel's: all of log_buf, the two lines around, a block */
#define KERNEL_PART_ROOM        (sizeof(log_buf) + 2 * 32 + 512)

static void
compose_logs(const char *klog, uint64_t klog_len)
{
	static const char sep[] = "\nKERNEL LOG:\n", end[] = "\nEND OF LOG:\n";
	uint64_t n = log_len;

	staged_data = out_buf;
	if (klog == NULL && kernel_part_len != 0 && n + kernel_part_len <= sizeof(out_buf)) {
		memmove(out_buf + n, out_buf + kernel_part_at, kernel_part_len);     /* (the loader's log may have grown) */
		kernel_part_at = n;
		memcpy(out_buf, log_buf, log_len);
		n += kernel_part_len;
		memset(out_buf + n, 0, sizeof(out_buf) - n);
		staged_len = n;
		return;
	}
	memset(out_buf, 0, sizeof(out_buf));
	memcpy(out_buf, log_buf, log_len);
	kernel_part_len = 0;
	if (klog != NULL) {
		/*
		 * (room left for the loader's log to grow to its whole size, and the two lines around the kernel's: else a later
		 * compose_logs(NULL) would find no room for the kernel's part and leave it out for good)
		 */
		if (klog_len > sizeof(out_buf) - n - (KERNEL_PART_ROOM)) {
			klog_len = sizeof(out_buf) - n - (KERNEL_PART_ROOM);
		}
		kernel_part_at = n;
		memcpy(out_buf + n, sep, sizeof(sep) - 1);
		n += sizeof(sep) - 1;
		memcpy(out_buf + n, klog, klog_len);
		n += klog_len;
		memcpy(out_buf + n, end, sizeof(end) - 1);
		n += sizeof(end) - 1;
		kernel_part_len = n - kernel_part_at;
	}
	staged_len = n;
}

static int hc_list_is_uefis(void);
static int hc_log_skips;                /* logs not written this run (said twice at most) */
static void hc_print_state(const char *when);
static void hc_take_back(const char *when);
static void console_clear(void);        /* console.c (before this part in loader.c; stubbed in the host test) */

/* Echo the returned kernel log on the console (QEMU / no log partition only,
 * the bio==NULL path in write_logs): there it is the only copy a reader of
 * the screen gets. Device builds never echo it (user order: no second
 * screen): on a failed write the short "log: ..." line is said, the kernel's
 * own console frame stays on screen, and the slack copy is the copy. */
static void
echo_kernel_log(const char *klog, uint64_t klog_len)
{
	uint64_t saved_len = log_len;

	if (klog == NULL) {
		return;
	}
	/* The kernel drew its log into the same framebuffer this console prints
	 * over. Without a clear the echo lands on those glyphs: two text layers
	 * at different offsets, scrolling apart. Clear first; the echo is the
	 * only copy on screen from here on. */
	console_clear();
	print("\nKERNEL LOG:\n");
	for (uint64_t i = 0; i < klog_len && i < sizeof(out_buf); i++) {      /* (as much as is staged, no more) */
		put_char(klog[i]);
	}
	print("\nEND OF LOG:\n");
	log_len = (uint32_t)saved_len;	/* the echo is screen-only: the kernel text is not loader log */
}

static int kernel_panicked;	/* set when a returned kernel log holds a panic (see log_hold_requested) */

static int
log_hold_requested(void)
{
	return kernel_panicked;
}

/*
 * Bytes to write from offset 0: the staged log rounded to blocks, extended with
 * the zeros compose_logs left past its end up to KERNEL_LOG_OFFSET, so a short
 * run leaves no previous run's log standing past its end. The fixed kernel copy
 * at KERNEL_LOG_OFFSET (write_logs) is not touched. Clamped to the partition and
 * to out_buf; the caller re-checks the bounds.
 */
static uint64_t
log_write_len(efi_block_io *bio, uint64_t bs, uint64_t staged)
{
	uint64_t len = bs != 0 ? (staged + 1 + bs - 1) / bs * bs : 0;
	uint64_t bytes, end = KERNEL_LOG_OFFSET;

	if (bs == 0 || bio->media->last_block >= ~0ULL / bs) {
		return len;
	}
	bytes = (bio->media->last_block + 1) * bs;
	if (LOG_PARTITION_OFFSET % bs != 0 || LOG_PARTITION_OFFSET > bytes) {
		return len;
	}
	if (end > bytes - LOG_PARTITION_OFFSET) {
		end = bytes - LOG_PARTITION_OFFSET;
	}
	if (end > sizeof(out_buf)) {
		end = sizeof(out_buf);
	}
	end = end / bs * bs;
	return len < end ? end : len;
}

static void
write_logs(const char *klog, uint64_t klog_len)
{
	efi_block_io *bio = find_log_partition();

	if (bio != NULL && bio->media == NULL) {
		bio = NULL;	/* (no media: no partition to write, echo path below) */
	}
	if (klog != NULL) {
		kernel_panicked = 0;	/* (each returned kernel log judged on its own) */
	}
	if (klog != NULL && klog_len >= 6) {
		for (uint64_t i = 0; i + 6 <= klog_len; i++) {
			if (memcmp(klog + i, "PANIC:", 6) == 0) {
				kernel_panicked = 1;
				break;
			}
		}
	}
	compose_logs(klog, klog_len);
	if (bio == NULL) {
		/* No log partition (QEMU): echo the returned kernel log on the console instead. */
		echo_kernel_log(klog, klog_len);
		return;
	}
	uint64_t bs = bio->media->block_size, len;
	efi_status ws, fs = 0, rs = 0;
	int same = 0;

	/* only through UEFI's own transfer list (see hc_take_back): no write at all until the controller is known to be
	 * in the state UEFI believes it is in, and that includes the panic log below. */
	if (!hc_list_is_uefis()) {
		if (hc_log_skips++ < 2) {
			hc_print_state("log not written");
			print("log: NOT WRITTEN to the log partition: UEFI's transfer list is not the one in the controller\n");
		}
		compose_logs(klog, klog_len);
		return;
	}

	/*
	 * The last kernel log goes to a fixed offset first: the loader writes its own log from block 0 again on the next
	 * run, so a panic's text saved just before a reset would otherwise be overwritten. The panic log is small (well
	 * under KERNEL_LOG_MAX), so it fits between that offset and the partition's end.
	 */
	if (klog != NULL && klog_len != 0 && bs != 0 && (LOG_PARTITION_OFFSET + KERNEL_LOG_OFFSET) % bs != 0) {
		print("log: the panic log is not written: its offset is not a block boundary on this medium\n");
	} else if (klog != NULL && klog_len != 0 && bs != 0 && bio->media->last_block < ~0ULL / bs) {
		uint64_t klen = klog_len < KERNEL_LOG_MAX ? klog_len : KERNEL_LOG_MAX;
		uint64_t kblocks = (klen + bs - 1) / bs;
		uint64_t kbytes = kblocks * bs;

		if (kbytes <= sizeof(block_buffer) && LOG_PARTITION_OFFSET + KERNEL_LOG_OFFSET + kbytes <= (bio->media->last_block + 1) * bs) {
			memcpy(block_buffer, klog, klen);
			memset(block_buffer + klen, 0, kbytes - klen);
			bio->write_blocks(bio, bio->media->media_id, (LOG_PARTITION_OFFSET + KERNEL_LOG_OFFSET) / bs, kbytes, block_buffer);
			bio->flush_blocks(bio);
		}
	}

	/*
	 * Nothing past the partition's end: the log is written from its first block, and a logdump smaller than the
	 * log (or a medium that says its blocks are of no size) is not written at all rather than written beyond.
	 */
	len = log_write_len(bio, bs, staged_len);
	if (bs == 0 || LOG_PARTITION_OFFSET % bs != 0 || bio->media->last_block >= ~0ULL / bs ||
	    LOG_PARTITION_OFFSET + len > (bio->media->last_block + 1) * bs || len > sizeof(out_buf)) {
		print("log: NOT WRITTEN to the log partition: %d bytes, the partition has %d blocks of %d\n", staged_len + 1,
		    bio->media->last_block + 1, bs);
		compose_logs(klog, klog_len);
		return;
	}
	/* only through UEFI's own transfer list (see hc_take_back) */
	ws = bio->write_blocks(bio, bio->media->media_id, LOG_PARTITION_OFFSET / bs, len, out_buf);

	if (!EFI_ERROR(ws)) {
		/*
		 * (out of the device's own cache first, and its answer taken: a flush that failed and a read
		 * back from that cache would have said "the same" of blocks that are not on the flash)
		 */
		fs = bio->flush_blocks(bio);
	}
	if (!EFI_ERROR(ws) && !EFI_ERROR(fs)) {
		/*
		 * And read back: that the log is in the partition is what a run of the kernel's own UFS
		 * driver must leave possible (the controller is shared with this one). The line goes into
		 * the copy the host fetches over USB, not into the partition, which already has the rest.
		 */
		if (len <= sizeof(block_buffer)) {
			rs = bio->read_blocks(bio, bio->media->media_id, LOG_PARTITION_OFFSET / bs, len, block_buffer);
			same = !EFI_ERROR(rs) && memcmp(block_buffer, out_buf, len) == 0;
		}
	}
	print("log: %d bytes written to the log partition (%x), flushed (%x), read back %s (%x)\n", len, ws, fs,
	    EFI_ERROR(ws) ? "not tried" : EFI_ERROR(fs) ? "not tried: the flush FAILED" : same ? "the same" : "DIFFERENT", rs);
	compose_logs(klog, klog_len);
	/* Device: never echo the kernel log here, verified or not (user order:
	 * no second screen). The slack/kernel copies are the copies; on failure
	 * the "log: ... read back ..." line above is all the screen gets. */
}

static void
flush_log(void)
{
	write_logs(NULL, 0);
}

/*
 * Write the staged log exactly as composed (a live kernel log, compose_live_log)
 * without recomposing it away, through the same gate as write_logs: only while
 * UEFI's transfer list is the controller's (hc_list_is_uefis). No fixed-offset
 * kernel copy: that is written only for a returned log. Zero-extension to
 * KERNEL_LOG_OFFSET as in write_logs, so a harvest past a shorter log leaves
 * no residue standing past its end.
 */
static void
write_staged_partition(void)
{
	efi_block_io *bio = find_log_partition();
	uint64_t bs, len;

	if (bio == NULL || bio->media == NULL || !hc_list_is_uefis()) {
		return;
	}
	bs = bio->media->block_size;
	len = log_write_len(bio, bs, staged_len);
	if (bs == 0 || LOG_PARTITION_OFFSET % bs != 0 || bio->media->last_block >= ~0ULL / bs ||
	    LOG_PARTITION_OFFSET + len > (bio->media->last_block + 1) * bs || len > sizeof(out_buf)) {
		return;
	}
	if (!EFI_ERROR(bio->write_blocks(bio, bio->media->media_id, LOG_PARTITION_OFFSET / bs, len, out_buf))) {
		bio->flush_blocks(bio);
	}
}
