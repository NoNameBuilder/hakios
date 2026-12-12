/*
 * gpu: the Adreno's state as the kernel driver sees it (/dev/hakios-adreno,
 * board/adreno.c), printed. Read-only: asking for a speed is the GMU power
 * sequence's business, not a tool's (the node only drains writes).
 *
 * usage: gpu
 *
 * Exit codes: 0 state printed; 1 no node (the GPU was not kept: probe
 * failed or adreno_keep was not given), or a short read.
 *
 * The struct below mirrors board/adreno.c's hakios_gpu_state verbatim
 * (the header is not in userland's include path). ponytail: local copy,
 * resync if the kernel struct changes layout. The kernel read is
 * one-shot (torch_read's shape): one read gets the whole struct, the
 * next gets 0; the loop below is wifi.c's, kept for symmetry.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

struct hakios_gpu_state {
	uint32_t chip_id;
	uint32_t cur_khz;
	uint32_t default_level;
	uint32_t speeds;
	uint32_t zap_loaded;
	uint32_t gmu_runs;
	uint32_t writes;
};

int
main(int argc, char **argv)
{
	struct hakios_gpu_state st;
	unsigned char *p = (unsigned char *)&st;
	size_t have = 0;
	int device;

	(void)argv;
	setvbuf(stdout, NULL, _IONBF, 0);
	if (argc != 1) {
		printf("usage: gpu\n");
		return 1;
	}
	device = open("/dev/hakios-adreno", O_RDONLY);
	if (device < 0) {
		printf("gpu: no /dev/hakios-adreno (%s)\n", strerror(errno));
		return 1;
	}
	while (have < sizeof(st)) {
		ssize_t n = read(device, p + have, sizeof(st) - have);

		if (n <= 0) {
			break;
		}
		have += (size_t)n;
	}
	close(device);
	if (have != sizeof(st)) {
		printf("gpu: short read from /dev/hakios-adreno (%zu of %zu)\n", have, sizeof(st));
		return 1;
	}
	printf("gpu: chip %#x, speed %u kHz (default level %u of %u speeds)\n",
	    st.chip_id, st.cur_khz, st.default_level, st.speeds);
	printf("gpu: zap shader loaded: %s; GMU firmware runs: %s; drained writes: %u\n",
	    st.zap_loaded ? "yes" : "no", st.gmu_runs ? "yes" : "no", st.writes);
	return 0;
}
