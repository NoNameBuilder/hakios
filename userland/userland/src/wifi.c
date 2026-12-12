/*
 * wifi: the WCN3990's state as the kernel driver sees it (/dev/hakios-wifi,
 * board/wifi3990.c), printed; with --apply, the bound lease put on en0 by
 * hand (the kernel's own DHCP bound it driver-side; --wait, run by the
 * boot job launchd/wifiapply.plist, connects them at boot).
 *
 * usage: wifi [--apply|--wait]
 * --wait polls the node (bounded 120 s, silent exit 1 with no radio or
 * profile) until the lease is bound, then applies: the boot job
 * (launchd/wifiapply.plist) runs it at load.
 *
 * Exit codes: 0 state printed and bound (or applied); 1 no node (the radio
 * has not reached vdev-up, or there is no such radio); 2 the node is there
 * but the lease is not bound (state printed; --apply refuses); 3 usage, or
 * an apply syscall failed.
 *
 * Apply mechanism: SIOCAIFADDR for the address/mask and IFF_UP on en0, a
 * PF_ROUTE socket RTM_ADD for the default route (the BSD route(4) idiom;
 * no route tool exists in this tree). DNS is printed only: configd owns
 * resolver config (State:/Network/.../DNS, as net_test reads it), and
 * configd may also reconfigure en0 over this -- --apply is a manual
 * override, not a configd service. The node holds no passphrase (by
 * design, board/wifi3990.c), so there is none to print or leak here.
 *
 * The struct below mirrors board/wifi3990.c's hakios_wifi_state verbatim
 * (the header is not in userland's include path). ponytail: local copy,
 * resync if the kernel struct changes layout.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#ifdef __APPLE__
#include <arpa/inet.h>
#include <net/if.h>
#include <net/route.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/select.h>
#include <netinet/in.h>
#endif

struct hakios_wifi_state {
	uint32_t stage;
	uint32_t flags;
	uint8_t ssid[33];
	uint8_t bssid[6];
	uint8_t mac[6];
	uint8_t ip[4], mask[4], gw[4], dns[4];
	uint32_t lease_s;
	int32_t rssi_dbm;
	uint32_t aid;
	uint32_t freq;
	uint32_t if_rx, if_tx;
};

#define WIFI_FLAG_JOINED	1
#define WIFI_FLAG_KEYS		2
#define WIFI_FLAG_BOUND		4
#define WIFI_FLAG_IFNET		8

static const char *stage_names[] = {
	"off", "fw-ready", "scanned", "associated", "vdev-up", "keys", "dhcp-bound",
};

static void
print_ip(const char *what, const uint8_t *ip)
{
	printf("wifi: %s %u.%u.%u.%u\n", what, ip[0], ip[1], ip[2], ip[3]);
}

static void
print_state(const struct hakios_wifi_state *st)
{
	printf("wifi: stage %u (%s) flags %u%s%s%s%s\n", st->stage,
	    st->stage < sizeof(stage_names) / sizeof(*stage_names) ? stage_names[st->stage] : "?",
	    st->flags, st->flags & WIFI_FLAG_JOINED ? " joined" : "",
	    st->flags & WIFI_FLAG_KEYS ? " keys" : "", st->flags & WIFI_FLAG_BOUND ? " bound" : "",
	    st->flags & WIFI_FLAG_IFNET ? " ifnet" : "");
	printf("wifi: ssid %s bssid %02x:%02x:%02x:%02x:%02x:%02x aid %u freq %u rssi %d dBm\n",
	    st->ssid, st->bssid[0], st->bssid[1], st->bssid[2], st->bssid[3], st->bssid[4],
	    st->bssid[5], st->aid, st->freq, st->rssi_dbm);
	printf("wifi: mac %02x:%02x:%02x:%02x:%02x:%02x\n", st->mac[0], st->mac[1], st->mac[2],
	    st->mac[3], st->mac[4], st->mac[5]);
	print_ip("ip", st->ip);
	print_ip("mask", st->mask);
	print_ip("gw", st->gw);
	print_ip("dns", st->dns);
	printf("wifi: lease %u s (total; remaining is not in the node)\n", st->lease_s);
	printf("wifi: frames rx %u tx %u\n", st->if_rx, st->if_tx);
}

#ifdef __APPLE__
static int
apply_addr(const char *ifname, const uint8_t *ip, const uint8_t *mask)
{
	int fd = socket(AF_INET, SOCK_DGRAM, 0);
	struct ifaliasreq req;
	struct ifreq flags;
	struct sockaddr_in *addr, *netmask;

	if (fd < 0) {
		return -1;
	}
	memset(&flags, 0, sizeof(flags));
	strncpy(flags.ifr_name, ifname, sizeof(flags.ifr_name) - 1);
	if (ioctl(fd, SIOCGIFFLAGS, &flags) == 0) {
		flags.ifr_flags |= IFF_UP;
		ioctl(fd, SIOCSIFFLAGS, &flags);
	}
	memset(&req, 0, sizeof(req));
	strncpy(req.ifra_name, ifname, sizeof(req.ifra_name) - 1);
	addr = (struct sockaddr_in *)&req.ifra_addr;
	addr->sin_family = AF_INET;
	memcpy(&addr->sin_addr, ip, 4);
	netmask = (struct sockaddr_in *)&req.ifra_mask;
	netmask->sin_family = AF_INET;
	memcpy(&netmask->sin_addr, mask, 4);
	if (ioctl(fd, SIOCAIFADDR, &req) != 0) {
		close(fd);
		return -1;
	}
	close(fd);
	return 0;
}

static int
apply_route(const uint8_t *gw)
{
	int fd = socket(PF_ROUTE, SOCK_RAW, 0);
	union {
		struct rt_msghdr hdr;
		char buf[512];
	} msg;
	struct sockaddr_in *dst, *gateway;
	fd_set ready;
	struct timeval timeout;
	ssize_t sent;

	if (fd < 0) {
		return -1;
	}
	memset(&msg, 0, sizeof(msg));
	msg.hdr.rtm_msglen = sizeof(msg.hdr) + 2 * sizeof(struct sockaddr_in);
	msg.hdr.rtm_version = RTM_VERSION;
	msg.hdr.rtm_type = RTM_ADD;
	msg.hdr.rtm_flags = RTF_UP | RTF_GATEWAY | RTF_STATIC;
	msg.hdr.rtm_addrs = RTA_DST | RTA_GATEWAY;
	msg.hdr.rtm_pid = getpid();
	dst = (struct sockaddr_in *)((char *)&msg.hdr + sizeof(msg.hdr));
	gateway = dst + 1;
	dst->sin_family = AF_INET;
	gateway->sin_family = AF_INET;
	memcpy(&gateway->sin_addr, gw, 4);
	sent = write(fd, &msg, msg.hdr.rtm_msglen);
	if (sent < 0) {
		close(fd);
		return -1;
	}
	FD_ZERO(&ready);
	FD_SET(fd, &ready);
	timeout.tv_sec = 2;
	timeout.tv_usec = 0;
	if (select(fd + 1, &ready, NULL, NULL, &timeout) > 0) {
		char reply[512];
		ssize_t got = read(fd, reply, sizeof(reply));

		if (got >= (ssize_t)sizeof(msg.hdr)) {
			struct rt_msghdr *r = (struct rt_msghdr *)reply;

			if (r->rtm_errno != 0) {
				errno = r->rtm_errno;
				close(fd);
				return -1;
			}
		}
	}
	close(fd);
	return 0;
}
#else
static int
apply_addr(const char *ifname, const uint8_t *ip, const uint8_t *mask)
{
	(void)ifname; (void)ip; (void)mask;
	errno = ENOSYS;
	return -1;
}

static int
apply_route(const uint8_t *gw)
{
	(void)gw;
	errno = ENOSYS;
	return -1;
}
#endif

/* -1 no node, -2 short read, 0 state in *st */
static int
read_state(struct hakios_wifi_state *st)
{
	unsigned char *p = (unsigned char *)st;
	size_t have = 0;
	int device = open("/dev/hakios-wifi", O_RDONLY);

	if (device < 0) {
		return -1;
	}
	while (have < sizeof(*st)) {
		ssize_t n = read(device, p + have, sizeof(*st) - have);

		if (n <= 0) {
			break;
		}
		have += (size_t)n;
	}
	close(device);
	return have == sizeof(*st) ? 0 : -2;
}

static int
apply_state(const struct hakios_wifi_state *st)
{
	if (apply_addr("en0", st->ip, st->mask) != 0 || apply_route(st->gw) != 0) {
		printf("wifi: apply failed: %s\n", strerror(errno));
		return 3;
	}
	printf("wifi: applied %u.%u.%u.%u via %u.%u.%u.%u\n", st->ip[0], st->ip[1],
	    st->ip[2], st->ip[3], st->gw[0], st->gw[1], st->gw[2], st->gw[3]);
	printf("wifi: dns %u.%u.%u.%u not applied (configd owns resolver config)\n", st->dns[0],
	    st->dns[1], st->dns[2], st->dns[3]);
	return 0;
}

int
main(int argc, char **argv)
{
	struct hakios_wifi_state st;
	int apply = 0, wait = 0, rc;

	setvbuf(stdout, NULL, _IONBF, 0);
	if (argc == 2 && strcmp(argv[1], "--apply") == 0) {
		apply = 1;
	} else if (argc == 2 && strcmp(argv[1], "--wait") == 0) {
		wait = 1;
	} else if (argc != 1) {
		printf("usage: wifi [--apply|--wait]\n");
		return 3;
	}
	if (wait) {	/* the boot job: poll until the driver binds, then apply */
		for (unsigned tries = 0; tries < 240; tries++) {
			if (read_state(&st) == 0 && (st.flags & WIFI_FLAG_BOUND)) {
				print_state(&st);
				return apply_state(&st);
			}
			usleep(500000);	/* node lands at vdev-up, lease after */
		}
		return 1;	/* no radio/profile in 120 s: silent skip */
	}
	rc = read_state(&st);
	if (rc == -1) {
		printf("wifi: no /dev/hakios-wifi (%s)\n", strerror(errno));
		return 1;
	}
	if (rc != 0) {
		printf("wifi: short read from /dev/hakios-wifi\n");
		return 1;
	}
	print_state(&st);
	if (!(st.flags & WIFI_FLAG_BOUND)) {
		printf("wifi: not bound (stage %u)\n", st.stage);
		return 2;
	}
	if (!apply) {
		return 0;
	}
	return apply_state(&st);
}
