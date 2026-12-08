/*
 * /sbin/launchd of the big system image: the first program the kernel runs.
 *
 * The system image (the Darwin files and the dyld shared cache) takes a minute
 * and a half to upload to the phone, so nothing that changes often lives in
 * it. All of that - the real init, its tests, the list of launchd jobs - is
 * in the small image that travels with the kernel (the second RAM disk,
 * /dev/md1), an APFS container (tools/apfs/mkapfs.py). This program
 * mounts it on /hakios and hands over.
 *
 * A loader with no resident-image channel (the A71's: no fastboot gadget)
 * never publishes /dev/md1. There the small image rides as the second
 * container of the payload ramdisk itself, mounted as /dev/md0,c=1 (the
 * form init's mount_cryptex already uses for a device's later containers).
 */
#include "mini.h"

int
main(int argc, char **argv, char **envp)
{
	char *init_argv[] = { "/hakios/sbin/init", NULL };
	int fd = open("/dev/console", O_RDWR, 0);

	(void)argc, (void)argv;
	dup2(fd, 0);
	dup2(fd, 1);
	dup2(fd, 2);
	if (fd > 2) {
		close(fd);
	}

	if (mount("apfs", "/hakios", MNT_RDONLY, (void *)"/dev/md1") != 0 &&
	    mount("apfs", "/hakios", MNT_RDONLY, (void *)"/dev/md0,c=1") != 0) {
		printf("stage0: cannot mount the small image (md1 or md0,c=1) on /hakios: error %d\n", errno);
	} else {
		execve(init_argv[0], init_argv, envp);
		printf("stage0: cannot run %s: error %d\n", init_argv[0], errno);
	}
	reboot(0x08 /* RB_HALT */);
	return 1;
}
