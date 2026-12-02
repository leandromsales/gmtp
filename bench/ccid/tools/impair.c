/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * gmtp-impair - seeded userspace L2 forwarder with delay, loss, rate
 * and a simple AQM (issue #143).
 *
 * Used when the host kernel has no netem / fq_codel / pie / dualpi2,
 * and to apply common-random-number loss/delay traces across arms
 * (the same --seed yields the same drop and delay decisions).
 *
 *   gmtp-impair --if-a IF --if-b IF [options]
 *
 * Runs until SIGINT/SIGTERM or --duration S. Writes a JSON counters
 * file to --out if given.
 */
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <inttypes.h>
#include <linux/if_ether.h>
#include <linux/if_packet.h>
#include <net/if.h>
#include <netinet/in.h>
#include <netinet/ip.h>
#include <netinet/ip6.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define PKT_CAP 2048
#define HEAP_MAX 65536

struct pkt {
	uint64_t release_ns;
	uint32_t len;
	int out_fd;
	uint8_t *data;
};

struct opts {
	const char *if_a;
	const char *if_b;
	uint64_t rate_bps;
	uint32_t delay_us;
	uint32_t jitter_us;
	double loss_p;
	int ge; /* Gilbert-Elliott */
	double p13, p31, p32, p23;
	uint32_t buffer_ms;
	const char *aqm; /* droptail, fq_codel, pie, dualpi2, ecn_off */
	int ecn; /* 0 off, 1 classic CE, 2 L4S CE on ECT */
	uint32_t seed;
	double duration_s;
	const char *out_path;
};

static volatile sig_atomic_t g_stop;
static uint64_t g_rng;
static int g_ge_bad;

static uint64_t now_ns(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static uint32_t rng32(void)
{
	/* xorshift64* */
	uint64_t x = g_rng;

	x ^= x >> 12;
	x ^= x << 25;
	x ^= x >> 27;
	g_rng = x;
	return (uint32_t)((x * 0x2545F4914F6CDD1Dull) >> 32);
}

static double rng_u01(void)
{
	return (double)rng32() / 4294967296.0;
}

static void on_sig(int sig)
{
	(void)sig;
	g_stop = 1;
}

static int open_packet(const char *ifname, int *ifindex)
{
	int fd, one = 1;
	struct sockaddr_ll sa;
	struct ifreq ifr;

	fd = socket(AF_PACKET, SOCK_RAW, htons(ETH_P_ALL));
	if (fd < 0) {
		perror("socket(AF_PACKET)");
		return -1;
	}
	memset(&ifr, 0, sizeof(ifr));
	snprintf(ifr.ifr_name, sizeof(ifr.ifr_name), "%s", ifname);
	if (ioctl(fd, SIOCGIFINDEX, &ifr) != 0) {
		perror("SIOCGIFINDEX");
		close(fd);
		return -1;
	}
	*ifindex = ifr.ifr_ifindex;
	if (ioctl(fd, SIOCGIFFLAGS, &ifr) == 0) {
		ifr.ifr_flags |= IFF_PROMISC;
		(void)ioctl(fd, SIOCSIFFLAGS, &ifr);
	}
	memset(&sa, 0, sizeof(sa));
	sa.sll_family = AF_PACKET;
	sa.sll_ifindex = *ifindex;
	sa.sll_protocol = htons(ETH_P_ALL);
	if (bind(fd, (struct sockaddr *)&sa, sizeof(sa)) != 0) {
		perror("bind");
		close(fd);
		return -1;
	}
	(void)setsockopt(fd, SOL_PACKET, PACKET_IGNORE_OUTGOING, &one,
			 sizeof(one));
	return fd;
}


static uint16_t ip_checksum(const uint8_t *p, int len)
{
	uint32_t sum = 0;
	int i;

	for (i = 0; i + 1 < len; i += 2)
		sum += (uint32_t)((p[i] << 8) | p[i + 1]);
	if (len & 1)
		sum += (uint32_t)p[len - 1] << 8;
	while (sum >> 16)
		sum = (sum & 0xffffu) + (sum >> 16);
	return (uint16_t)(~sum & 0xffffu);
}

static void fix_l4_checksum(uint8_t *l4, int l4len,
			    const uint8_t *src, const uint8_t *dst,
			    int addrlen, uint8_t proto)
{
	uint8_t pseudo[40];
	uint32_t sum = 0;
	int i, plen = 0;

	if (l4len < 4)
		return;
	if (addrlen == 4) {
		memcpy(pseudo, src, 4);
		memcpy(pseudo + 4, dst, 4);
		pseudo[8] = 0;
		pseudo[9] = proto;
		pseudo[10] = (uint8_t)(l4len >> 8);
		pseudo[11] = (uint8_t)l4len;
		plen = 12;
	} else if (addrlen == 16) {
		memcpy(pseudo, src, 16);
		memcpy(pseudo + 16, dst, 16);
		pseudo[32] = (uint8_t)(l4len >> 24);
		pseudo[33] = (uint8_t)(l4len >> 16);
		pseudo[34] = (uint8_t)(l4len >> 8);
		pseudo[35] = (uint8_t)l4len;
		pseudo[36] = 0;
		pseudo[37] = 0;
		pseudo[38] = 0;
		pseudo[39] = proto;
		plen = 40;
	} else {
		return;
	}
	/* Zero the checksum field (TCP offset 16, UDP offset 6, ICMP none). */
	if (proto == IPPROTO_TCP && l4len >= 18) {
		l4[16] = 0;
		l4[17] = 0;
	} else if (proto == IPPROTO_UDP && l4len >= 8) {
		l4[6] = 0;
		l4[7] = 0;
	} else if (proto == IPPROTO_ICMP && l4len >= 4) {
		l4[2] = 0;
		l4[3] = 0;
		plen = 0; /* ICMP has no pseudo-header */
	} else {
		return;
	}
	for (i = 0; i + 1 < plen; i += 2)
		sum += (uint32_t)((pseudo[i] << 8) | pseudo[i + 1]);
	for (i = 0; i + 1 < l4len; i += 2)
		sum += (uint32_t)((l4[i] << 8) | l4[i + 1]);
	if (l4len & 1)
		sum += (uint32_t)l4[l4len - 1] << 8;
	while (sum >> 16)
		sum = (sum & 0xffffu) + (sum >> 16);
	{
		uint16_t c = (uint16_t)(~sum & 0xffffu);

		if (proto == IPPROTO_UDP && c == 0)
			c = 0xffff;
		if (proto == IPPROTO_TCP && l4len >= 18) {
			l4[16] = (uint8_t)(c >> 8);
			l4[17] = (uint8_t)c;
		} else if (proto == IPPROTO_UDP && l4len >= 8) {
			l4[6] = (uint8_t)(c >> 8);
			l4[7] = (uint8_t)c;
		} else if (proto == IPPROTO_ICMP && l4len >= 4) {
			l4[2] = (uint8_t)(c >> 8);
			l4[3] = (uint8_t)c;
		}
	}
}

/* Recompute L3/L4 checksums so AF_PACKET injection works when the
 * original NIC left a partial (offloaded) transport checksum. */
static void fix_checksums(uint8_t *frame, uint32_t len)
{
	uint16_t eth;
	uint8_t *ip;
	unsigned ihl, tot;

	if (len < 14 + 20)
		return;
	eth = (uint16_t)((frame[12] << 8) | frame[13]);
	if (eth == 0x0800) {
		ip = frame + 14;
		if ((ip[0] >> 4) != 4)
			return;
		ihl = (unsigned)(ip[0] & 0x0f) * 4u;
		if (ihl < 20 || len < 14u + ihl)
			return;
		tot = ((unsigned)ip[2] << 8) | (unsigned)ip[3];
		if (tot < ihl || 14u + tot > len)
			tot = (unsigned)(len - 14u);
		ip[10] = 0;
		ip[11] = 0;
		{
			uint16_t c = ip_checksum(ip, (int)ihl);

			ip[10] = (uint8_t)(c >> 8);
			ip[11] = (uint8_t)c;
		}
		fix_l4_checksum(ip + ihl, (int)(tot - ihl),
				ip + 12, ip + 16, 4, ip[9]);
	} else if (eth == 0x86dd && len >= 14 + 40) {
		uint8_t proto = frame[14 + 6];
		uint16_t plen = (uint16_t)((frame[14 + 4] << 8) | frame[14 + 5]);
		int l4len;

		if (14u + 40u + (uint32_t)plen > len)
			l4len = (int)(len - 14 - 40);
		else
			l4len = (int)plen;
		if (proto == 6 || proto == 17)
			fix_l4_checksum(frame + 14 + 40, l4len,
					frame + 14 + 8, frame + 14 + 24, 16,
					proto);
	}
}

static int should_drop(const struct opts *o)
{
	if (o->ge) {
		double p;

		if (!g_ge_bad)
			p = o->p13;
		else
			p = o->p31;
		if (rng_u01() < p)
			g_ge_bad = !g_ge_bad;
		/* p32 = loss in bad state; p23 unused (kept for man-page parity) */
		(void)o->p23;
		if (g_ge_bad)
			return rng_u01() < o->p32;
		return 0;
	}
	if (o->loss_p > 0)
		return rng_u01() < o->loss_p;
	return 0;
}

static void mark_ecn(uint8_t *frame, uint32_t len, int mode)
{
	uint16_t eth;
	uint8_t *ip;
	unsigned ihl;

	if (len < 14 + 20)
		return;
	eth = (uint16_t)((frame[12] << 8) | frame[13]);
	if (eth == 0x0800) {
		ip = frame + 14;
		if ((ip[0] >> 4) != 4)
			return;
		ihl = (unsigned)(ip[0] & 0x0f) * 4u;
		if (len < 14u + ihl)
			return;
		{
			uint8_t tos = ip[1];
			uint8_t ecn = tos & 0x03;
			int i;
			uint32_t sum;

			if (mode == 0)
				return;
			if (ecn == 0)
				return; /* not-ECT: drop is the caller's choice */
			tos = (uint8_t)((tos & 0xfc) | 0x03); /* CE */
			ip[1] = tos;
			ip[10] = 0;
			ip[11] = 0;
			sum = 0;
			for (i = 0; i < (int)ihl; i += 2)
				sum += (uint32_t)((ip[i] << 8) | ip[i + 1]);
			while (sum >> 16)
				sum = (sum & 0xffff) + (sum >> 16);
			sum = ~sum & 0xffff;
			ip[10] = (uint8_t)(sum >> 8);
			ip[11] = (uint8_t)sum;
		}
	} else if (eth == 0x86dd && len >= 14 + 40) {
		uint8_t tc = (uint8_t)(((frame[14] & 0x0f) << 4) |
				       (frame[15] >> 4));
		uint8_t ecn = tc & 0x03;

		if (mode == 0 || ecn == 0)
			return;
		tc = (uint8_t)((tc & 0xfc) | 0x03);
		frame[14] = (uint8_t)((frame[14] & 0xf0) | (tc >> 4));
		frame[15] = (uint8_t)((frame[15] & 0x0f) | (tc << 4));
	}
}

/* min-heap of packets by release_ns */
static void heap_up(struct pkt **h, uint32_t i)
{
	while (i > 0) {
		uint32_t p = (i - 1) / 2;
		struct pkt *t;

		if (h[p]->release_ns <= h[i]->release_ns)
			break;
		t = h[p];
		h[p] = h[i];
		h[i] = t;
		i = p;
	}
}

static void heap_down(struct pkt **h, uint32_t n, uint32_t i)
{
	for (;;) {
		uint32_t l = 2 * i + 1, r = l + 1, s = i;
		struct pkt *t;

		if (l < n && h[l]->release_ns < h[s]->release_ns)
			s = l;
		if (r < n && h[r]->release_ns < h[s]->release_ns)
			s = r;
		if (s == i)
			break;
		t = h[s];
		h[s] = h[i];
		h[i] = t;
		i = s;
	}
}

static int arg_eq(const char *a, const char *b)
{
	return strcmp(a, b) == 0;
}

static void usage(void)
{
	fprintf(stderr,
		"usage: gmtp-impair --if-a IF --if-b IF [opts]\n"
		"opts: --rate-bps N --delay-ms N --jitter-ms N --loss-p P\n"
		"      --ge p13,p31,p32,p23 --buffer-ms N\n"
		"      --aqm droptail|fq_codel|pie|dualpi2|ecn_off\n"
		"      --ecn 0|1|2 --seed N --duration S --out FILE\n");
}

static int parse_opts(int argc, char **argv, struct opts *o)
{
	int i;

	memset(o, 0, sizeof(*o));
	o->aqm = "droptail";
	o->buffer_ms = 100;
	o->seed = 1;
	for (i = 1; i < argc; i++) {
		const char *k = argv[i];
		const char *v = (i + 1 < argc) ? argv[i + 1] : 0;

		if (arg_eq(k, "--help") || arg_eq(k, "-h"))
			return -1;
		if (!v)
			return -1;
		if (arg_eq(k, "--if-a"))
			o->if_a = v;
		else if (arg_eq(k, "--if-b"))
			o->if_b = v;
		else if (arg_eq(k, "--rate-bps"))
			o->rate_bps = (uint64_t)strtoull(v, 0, 10);
		else if (arg_eq(k, "--delay-ms"))
			o->delay_us = (uint32_t)(atof(v) * 1000.0);
		else if (arg_eq(k, "--jitter-ms"))
			o->jitter_us = (uint32_t)(atof(v) * 1000.0);
		else if (arg_eq(k, "--loss-p"))
			o->loss_p = atof(v);
		else if (arg_eq(k, "--ge")) {
			if (sscanf(v, "%lf,%lf,%lf,%lf",
				   &o->p13, &o->p31, &o->p32, &o->p23) < 3)
				return -1;
			o->ge = 1;
		} else if (arg_eq(k, "--buffer-ms"))
			o->buffer_ms = (uint32_t)atoi(v);
		else if (arg_eq(k, "--aqm"))
			o->aqm = v;
		else if (arg_eq(k, "--ecn"))
			o->ecn = atoi(v);
		else if (arg_eq(k, "--seed"))
			o->seed = (uint32_t)strtoul(v, 0, 10);
		else if (arg_eq(k, "--duration"))
			o->duration_s = atof(v);
		else if (arg_eq(k, "--out"))
			o->out_path = v;
		else
			return -1;
		i++;
	}
	if (!o->if_a || !o->if_b)
		return -1;
	return 0;
}

int main(int argc, char **argv)
{
	struct opts o;
	int fd_a, fd_b, if_a, if_b;
	struct pkt *heap[HEAP_MAX];
	uint32_t hn = 0;
	uint64_t qbytes = 0, qlimit, tokens, last_ns, t0, t_end;
	uint64_t n_in = 0, n_out = 0, n_drop = 0, n_ce = 0, bytes_in = 0, bytes_out = 0;
	uint64_t tbf_bps;
	char json[1200];

	if (parse_opts(argc, argv, &o) != 0) {
		usage();
		return 2;
	}
	g_rng = o.seed ? ((uint64_t)o.seed << 1) | 1ull : 1ull;
	signal(SIGINT, on_sig);
	signal(SIGTERM, on_sig);
	fd_a = open_packet(o.if_a, &if_a);
	fd_b = open_packet(o.if_b, &if_b);
	if (fd_a < 0 || fd_b < 0)
		return 1;
	tbf_bps = o.rate_bps ? o.rate_bps : 10ull * 1000ull * 1000ull * 1000ull;
	qlimit = o.rate_bps ?
		 (o.rate_bps * (uint64_t)o.buffer_ms) / 8000ull : (2ull << 20);
	if (qlimit < 2048)
		qlimit = 2048;
	tokens = qlimit;
	last_ns = now_ns();
	t0 = last_ns;
	t_end = o.duration_s > 0 ?
		t0 + (uint64_t)(o.duration_s * 1e9) : UINT64_MAX;

	while (!g_stop && now_ns() < t_end) {
		struct pollfd pfd[2];
		int timeout_ms = 5;
		uint64_t t = now_ns();
		uint64_t add;

		/* refill tokens */
		add = (t - last_ns) * tbf_bps / 8000000000ull;
		if (add) {
			tokens += add;
			if (tokens > qlimit)
				tokens = qlimit;
			last_ns = t;
		}
		/* emit due packets */
		while (hn > 0 && heap[0]->release_ns <= t) {
			struct pkt *pk = heap[0];
			struct sockaddr_ll sa;
			ssize_t n;

			heap[0] = heap[--hn];
			if (hn)
				heap_down(heap, hn, 0);
			memset(&sa, 0, sizeof(sa));
			sa.sll_family = AF_PACKET;
			sa.sll_ifindex = (pk->out_fd == fd_a) ? if_a : if_b;
			sa.sll_halen = ETH_ALEN;
			if (pk->len >= 6)
				memcpy(sa.sll_addr, pk->data, 6);
			fix_checksums(pk->data, pk->len);
			n = sendto(pk->out_fd, pk->data, pk->len, 0,
				   (struct sockaddr *)&sa, sizeof(sa));
			if (n > 0) {
				n_out++;
				bytes_out += (uint64_t)n;
			}
			qbytes -= pk->len;
			free(pk->data);
			free(pk);
		}
		if (hn > 0) {
			uint64_t wait = (heap[0]->release_ns - t) / 1000000ull;

			if (wait < 1)
				timeout_ms = 0;
			else if (wait < 50)
				timeout_ms = (int)wait;
		}
		pfd[0].fd = fd_a;
		pfd[0].events = POLLIN;
		pfd[1].fd = fd_b;
		pfd[1].events = POLLIN;
		if (poll(pfd, 2, timeout_ms) < 0) {
			if (errno == EINTR)
				continue;
			break;
		}
		for (int i = 0; i < 2; i++) {
			uint8_t buf[PKT_CAP];
			ssize_t n;
			int infd = (i == 0) ? fd_a : fd_b;
			int outfd = (i == 0) ? fd_b : fd_a;
			struct pkt *pk;
			uint64_t rel, delay;
			int mark = 0, drop = 0;
			double fill;

			if (!(pfd[i].revents & POLLIN))
				continue;
			{
				struct sockaddr_ll rsa;
				socklen_t rlen = sizeof(rsa);

				n = recvfrom(infd, buf, sizeof(buf), 0,
					     (struct sockaddr *)&rsa, &rlen);
				if (n <= 0)
					continue;
				if (rsa.sll_pkttype == PACKET_OUTGOING)
					continue;
			}
			if ((size_t)n < sizeof(struct ethhdr))
				continue;
			n_in++;
			bytes_in += (uint64_t)n;
			if (should_drop(&o)) {
				n_drop++;
				continue;
			}
			fill = qlimit ? (double)qbytes / (double)qlimit : 0;
			if (qbytes + (uint64_t)n > qlimit) {
				/* drop-tail or AQM drop */
				drop = 1;
			} else if (strcmp(o.aqm, "ecn_off") == 0) {
				drop = (fill > 0.90);
			} else if (strcmp(o.aqm, "fq_codel") == 0 ||
				   strcmp(o.aqm, "pie") == 0) {
				if (fill > 0.80)
					mark = (o.ecn != 0);
				if (fill > 0.95)
					drop = 1;
			} else if (strcmp(o.aqm, "dualpi2") == 0) {
				/* shallow L4S mark, deeper classic drop/mark */
				if (fill > 0.20 && o.ecn == 2)
					mark = 1;
				else if (fill > 0.70 && o.ecn != 0)
					mark = 1;
				if (fill > 0.95)
					drop = 1;
			} else {
				/* droptail: already handled by qlimit */
			}
			if (drop) {
				n_drop++;
				continue;
			}
			if (tokens < (uint64_t)n) {
				/* rate-limit: delay until tokens refill */
			}
			pk = calloc(1, sizeof(*pk));
			if (!pk) {
				n_drop++;
				continue;
			}
			pk->data = malloc((size_t)n);
			if (!pk->data) {
				free(pk);
				n_drop++;
				continue;
			}
			memcpy(pk->data, buf, (size_t)n);
			pk->len = (uint32_t)n;
			pk->out_fd = outfd;
			delay = (uint64_t)o.delay_us * 1000ull;
			if (o.jitter_us)
				delay += (uint64_t)(rng_u01() *
						    (double)o.jitter_us * 1000.0);
			if (o.rate_bps && tokens < (uint64_t)n) {
				uint64_t wait_ns =
					((uint64_t)n - tokens) * 8000000000ull /
					tbf_bps;
				delay += wait_ns;
			} else if (o.rate_bps && tokens >= (uint64_t)n) {
				tokens -= (uint64_t)n;
			}
			rel = now_ns() + delay;
			if (mark) {
				mark_ecn(pk->data, pk->len, o.ecn ? o.ecn : 1);
				n_ce++;
			}
			if (hn >= HEAP_MAX) {
				n_drop++;
				free(pk->data);
				free(pk);
				continue;
			}
			pk->release_ns = rel;
			heap[hn] = pk;
			heap_up(heap, hn);
			hn++;
			qbytes += (uint64_t)n;
		}
	}
	while (hn) {
		free(heap[hn - 1]->data);
		free(heap[hn - 1]);
		hn--;
	}
	snprintf(json, sizeof(json),
		 "{\n"
		 "  \"schema\": \"gmtp-ccid-bench-impair-v1\",\n"
		 "  \"if_a\": \"%s\",\n"
		 "  \"if_b\": \"%s\",\n"
		 "  \"seed\": %u,\n"
		 "  \"rate_bps\": %" PRIu64 ",\n"
		 "  \"delay_us\": %u,\n"
		 "  \"loss_p\": %.8f,\n"
		 "  \"aqm\": \"%s\",\n"
		 "  \"ecn\": %d,\n"
		 "  \"pkts_in\": %" PRIu64 ",\n"
		 "  \"pkts_out\": %" PRIu64 ",\n"
		 "  \"pkts_drop\": %" PRIu64 ",\n"
		 "  \"pkts_ce\": %" PRIu64 ",\n"
		 "  \"bytes_in\": %" PRIu64 ",\n"
		 "  \"bytes_out\": %" PRIu64 "\n"
		 "}\n",
		 o.if_a, o.if_b, o.seed, o.rate_bps, o.delay_us, o.loss_p,
		 o.aqm, o.ecn, n_in, n_out, n_drop, n_ce, bytes_in, bytes_out);
	if (o.out_path) {
		FILE *f = fopen(o.out_path, "w");

		if (f) {
			fputs(json, f);
			fclose(f);
		} else {
			fputs(json, stdout);
		}
	} else {
		fputs(json, stdout);
	}
	close(fd_a);
	close(fd_b);
	return 0;
}
