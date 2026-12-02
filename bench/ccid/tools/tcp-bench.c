/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * tcp-bench - timed TCP CUBIC/BBR flow generator for the CCID harness
 * (issue #143). Same payload header and JSON metrics as gmtp-bench.
 *
 *   tcp-bench send --host H --port P --cc cubic|bbr [opts]
 *   tcp-bench recv --bind H --port P [opts]
 */
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <inttypes.h>
#include <math.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define MAGIC 0x31424d47u
#define FLAG_KEY 0x01u
#define MAX_PAYLOAD 1400
#define LAT_CAP 8192

struct bench_hdr {
	uint32_t magic;
	uint32_t seq;
	uint64_t send_ns;
	uint32_t frame_id;
	uint16_t pay_len;
	uint8_t  flags;
	uint8_t  reserved;
};

struct stall_acc {
	double depth_s;
	double buf_s;
	int started;
	int stalling;
	uint64_t stall_count;
	uint64_t stall_ns;
	uint64_t stall_start_ns;
	uint64_t last_ns;
};

struct lat_acc {
	uint64_t n, cap, min, max;
	uint64_t *v;
};

struct opts {
	int is_send;
	const char *host;
	const char *bind_host;
	unsigned port;
	const char *cc; /* cubic, bbr, reno */
	double duration_s;
	uint64_t rate_bps;
	const char *pattern;
	double gop_s;
	int key_mult;
	unsigned payload;
	const char *out_path;
};

static uint64_t now_ns(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static void sleep_until(uint64_t t_ns)
{
	uint64_t n = now_ns();
	struct timespec ts;
	uint64_t d;

	if (t_ns <= n)
		return;
	d = t_ns - n;
	ts.tv_sec = (time_t)(d / 1000000000ull);
	ts.tv_nsec = (long)(d % 1000000000ull);
	while (nanosleep(&ts, &ts) == -1 && errno == EINTR)
		;
}

static void wr_le32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
	p[2] = (uint8_t)(v >> 16);
	p[3] = (uint8_t)(v >> 24);
}

static void wr_le16(uint8_t *p, uint16_t v)
{
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
}

static void wr_le64(uint8_t *p, uint64_t v)
{
	wr_le32(p, (uint32_t)v);
	wr_le32(p + 4, (uint32_t)(v >> 32));
}

static uint32_t rd_le32(const uint8_t *p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
	       ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint16_t rd_le16(const uint8_t *p)
{
	return (uint16_t)((uint32_t)p[0] | ((uint32_t)p[1] << 8));
}

static uint64_t rd_le64(const uint8_t *p)
{
	return (uint64_t)rd_le32(p) | ((uint64_t)rd_le32(p + 4) << 32);
}

static int unpack_hdr(const uint8_t *buf, int n, struct bench_hdr *h)
{
	if (n < 24)
		return -1;
	h->magic = rd_le32(buf + 0);
	if (h->magic != MAGIC)
		return -1;
	h->seq = rd_le32(buf + 4);
	h->send_ns = rd_le64(buf + 8);
	h->frame_id = rd_le32(buf + 16);
	h->pay_len = rd_le16(buf + 20);
	h->flags = buf[22];
	return 0;
}

static void stall_init(struct stall_acc *s, double depth_s)
{
	memset(s, 0, sizeof(*s));
	s->depth_s = depth_s;
}

static void stall_on_packet(struct stall_acc *s, uint64_t t_ns, uint32_t bytes,
			    uint64_t media_bps)
{
	double dt, consume, add;

	if (media_bps == 0) {
		s->last_ns = t_ns;
		return;
	}
	if (!s->started) {
		s->started = 1;
		s->last_ns = t_ns;
		s->buf_s = 0.0;
		s->stalling = 0;
	}
	dt = (t_ns >= s->last_ns) ? (double)(t_ns - s->last_ns) / 1e9 : 0.0;
	/* Consume only after the playout buffer has been filled once. */
	if (s->buf_s >= s->depth_s)
		s->stall_start_ns = 1; /* reuse as "have_started_playback" */
	if (s->stall_start_ns == 1 && dt > 0) {
		consume = dt;
		if (consume > s->buf_s) {
			double miss = consume - s->buf_s;

			if (!s->stalling) {
				s->stalling = 1;
				s->stall_count++;
			}
			s->stall_ns += (uint64_t)(miss * 1e9);
			s->buf_s = 0.0;
		} else {
			s->buf_s -= consume;
			s->stalling = 0;
		}
	}
	add = (8.0 * (double)bytes) / (double)media_bps;
	s->buf_s += add;
	if (s->buf_s >= s->depth_s) {
		s->stall_start_ns = 1;
		s->stalling = 0;
	}
	s->last_ns = t_ns;
}

static void stall_finish(struct stall_acc *s, uint64_t t_ns)
{
	(void)t_ns;
	s->stalling = 0;
}

static int lat_init(struct lat_acc *a)
{
	a->n = 0;
	a->cap = LAT_CAP;
	a->min = UINT64_MAX;
	a->max = 0;
	a->v = malloc(sizeof(uint64_t) * a->cap);
	return a->v ? 0 : -1;
}

static void lat_add(struct lat_acc *a, uint64_t us)
{
	if (us < a->min)
		a->min = us;
	if (us > a->max)
		a->max = us;
	if (a->n < a->cap)
		a->v[a->n++] = us;
	else {
		uint64_t i = ((a->n + 1) * 1103515245ull + 12345ull) % a->cap;

		a->v[i] = us;
		a->n++;
	}
}

static int cmp_u64(const void *a, const void *b)
{
	uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;

	return (x > y) - (x < y);
}

static uint64_t lat_pct(struct lat_acc *a, int pct)
{
	size_t n = a->n < a->cap ? (size_t)a->n : a->cap, idx;
	uint64_t *tmp, v;

	if (n == 0)
		return 0;
	tmp = malloc(n * sizeof(uint64_t));
	if (!tmp)
		return 0;
	memcpy(tmp, a->v, n * sizeof(uint64_t));
	qsort(tmp, n, sizeof(uint64_t), cmp_u64);
	idx = (size_t)(((double)(n - 1) * (double)pct) / 100.0);
	v = tmp[idx];
	free(tmp);
	return v;
}

static void write_json(const char *path, const char *body)
{
	FILE *f;

	if (!path) {
		fputs(body, stdout);
		return;
	}
	f = fopen(path, "w");
	if (!f) {
		fprintf(stderr, "tcp-bench: cannot write %s\n", path);
		fputs(body, stdout);
		return;
	}
	fputs(body, f);
	fclose(f);
}

static int set_cc(int fd, const char *cc)
{
#ifdef TCP_CONGESTION
	if (!cc || !cc[0])
		return 0;
	if (setsockopt(fd, IPPROTO_TCP, TCP_CONGESTION, cc, (socklen_t)strlen(cc)) != 0) {
		fprintf(stderr, "tcp-bench: TCP_CONGESTION %s: %s\n",
			cc, strerror(errno));
		return -1;
	}
	return 0;
#else
	(void)fd;
	(void)cc;
	return 0;
#endif
}

static int connect_tcp(const struct opts *o)
{
	int fd, one = 1;
	struct sockaddr_in sa;

	fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
	if (fd < 0)
		return -1;
	(void)setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
	if (set_cc(fd, o->cc) != 0) {
		close(fd);
		return -1;
	}
	memset(&sa, 0, sizeof(sa));
	sa.sin_family = AF_INET;
	sa.sin_port = htons((uint16_t)o->port);
	if (inet_pton(AF_INET, o->host, &sa.sin_addr) != 1) {
		fprintf(stderr, "tcp-bench: bad host %s\n", o->host);
		close(fd);
		return -1;
	}
	if (connect(fd, (struct sockaddr *)&sa, sizeof(sa)) != 0) {
		fprintf(stderr, "tcp-bench: connect: %s\n", strerror(errno));
		close(fd);
		return -1;
	}
	return fd;
}

static int listen_tcp(const struct opts *o, unsigned *live_port)
{
	int fd, one = 1, cfd;
	struct sockaddr_in sa;
	socklen_t slen = sizeof(sa);

	fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
	if (fd < 0)
		return -1;
	(void)setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
	memset(&sa, 0, sizeof(sa));
	sa.sin_family = AF_INET;
	sa.sin_port = htons((uint16_t)o->port);
	if (inet_pton(AF_INET, o->bind_host, &sa.sin_addr) != 1) {
		fprintf(stderr, "tcp-bench: bad bind %s\n", o->bind_host);
		close(fd);
		return -1;
	}
	if (bind(fd, (struct sockaddr *)&sa, sizeof(sa)) != 0) {
		fprintf(stderr, "tcp-bench: bind: %s\n", strerror(errno));
		close(fd);
		return -1;
	}
	if (getsockname(fd, (struct sockaddr *)&sa, &slen) == 0)
		*live_port = ntohs(sa.sin_port);
	if (listen(fd, 8) != 0) {
		close(fd);
		return -1;
	}
	fprintf(stderr, "tcp-bench: listening on TCP port %u\n", *live_port);
	cfd = accept(fd, 0, 0);
	close(fd);
	if (cfd < 0)
		return -1;
	(void)setsockopt(cfd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
	(void)set_cc(cfd, o->cc);
	return cfd;
}

static int run_send(const struct opts *o)
{
	int fd;
	uint8_t buf[MAX_PAYLOAD];
	uint64_t t0, t_end, next, seq = 0, sent_bytes = 0, sent_pkts = 0;
	uint64_t first_ok = 0, frame = 0;
	char json[1600];

	fd = connect_tcp(o);
	if (fd < 0)
		return 1;
	t0 = now_ns();
	t_end = t0 + (uint64_t)(o->duration_s * 1e9);
	next = t0;
	memset(buf, 0x5a, sizeof(buf));
	while (now_ns() < t_end) {
		int key = 0;
		uint32_t len = o->payload;
		double gap;
		ssize_t n;
		uint64_t allowed = o->rate_bps;

		if (strcmp(o->pattern, "vbr") == 0) {
			double t = (double)(now_ns() - t0) / 1e9;
			double gpos = fmod(t, o->gop_s > 0 ? o->gop_s : 2.0);

			key = (gpos < (1.0 / 30.0));
			if (key)
				len = o->payload * (uint32_t)o->key_mult;
			if (len > MAX_PAYLOAD)
				len = MAX_PAYLOAD;
		}
		wr_le32(buf + 0, MAGIC);
		wr_le32(buf + 4, (uint32_t)seq);
		wr_le64(buf + 8, now_ns());
		wr_le32(buf + 16, (uint32_t)frame);
		wr_le16(buf + 20, (uint16_t)len);
		buf[22] = key ? FLAG_KEY : 0;
		buf[23] = 0;
		n = send(fd, buf, len, 0);
		if (n < 0) {
			if (errno == EINTR)
				continue;
			break;
		}
		if (!first_ok)
			first_ok = now_ns();
		sent_bytes += (uint64_t)n;
		sent_pkts++;
		seq++;
		frame++;
		if (allowed) {
			gap = (8.0 * (double)len) / (double)allowed;
			if (gap < 0.00005)
				gap = 0.00005;
			next += (uint64_t)(gap * 1e9);
			sleep_until(next);
			if (now_ns() > next + 20000000ull)
				next = now_ns();
		}
	}
	{
		double dur = (double)(now_ns() - t0) / 1e9;
		double start = first_ok ? (double)(first_ok - t0) / 1e9 : dur;

		snprintf(json, sizeof(json),
			 "{\n"
			 "  \"schema\": \"gmtp-ccid-bench-v1\",\n"
			 "  \"role\": \"send\",\n"
			 "  \"transport\": \"tcp\",\n"
			 "  \"cc\": \"%s\",\n"
			 "  \"duration_s\": %.6f,\n"
			 "  \"startup_s\": %.6f,\n"
			 "  \"sent_bytes\": %" PRIu64 ",\n"
			 "  \"sent_packets\": %" PRIu64 ",\n"
			 "  \"goodput_bps\": %.3f,\n"
			 "  \"media_rate_bps\": %" PRIu64 ",\n"
			 "  \"media_rate_attainment\": %.6f,\n"
			 "  \"pattern\": \"%s\"\n"
			 "}\n",
			 o->cc ? o->cc : "", dur, start, sent_bytes, sent_pkts,
			 dur > 0 ? (8.0 * (double)sent_bytes) / dur : 0.0,
			 o->rate_bps,
			 (o->rate_bps > 0 && dur > 0) ?
			   ((8.0 * (double)sent_bytes) / dur) /
			   (double)o->rate_bps : 0.0,
			 o->pattern);
		write_json(o->out_path, json);
	}
	close(fd);
	return 0;
}

static int recv_full(int fd, uint8_t *buf, int want)
{
	int got = 0;

	while (got < want) {
		ssize_t n = recv(fd, buf + got, (size_t)(want - got), 0);

		if (n == 0)
			return got;
		if (n < 0) {
			if (errno == EINTR)
				continue;
			return got > 0 ? got : -1;
		}
		got += (int)n;
	}
	return got;
}

static int run_recv(const struct opts *o)
{
	int fd;
	unsigned live = o->port;
	uint8_t buf[MAX_PAYLOAD + 64];
	uint64_t t0, t_end, recv_bytes = 0, recv_pkts = 0, lost = 0;
	uint64_t expect = 0, first = 0, last_t = 0;
	int have_seq = 0;
	struct stall_acc s200, s1s;
	struct lat_acc lat;
	char json[3200];

	if (lat_init(&lat) != 0)
		return 1;
	stall_init(&s200, 0.200);
	stall_init(&s1s, 1.000);
	fd = listen_tcp(o, &live);
	if (fd < 0) {
		free(lat.v);
		return 1;
	}
	t0 = now_ns();
	t_end = t0 + (uint64_t)(o->duration_s * 1e9) + 2000000000ull;
	/* Read length-delimited messages: first 24 bytes, then rest of pay_len. */
	while (now_ns() < t_end) {
		struct bench_hdr h;
		struct timeval tv;
		uint64_t t, lat_us;
		int n, rest;
		uint32_t len;

		tv.tv_sec = 0;
		tv.tv_usec = 250000;
		(void)setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
		n = recv_full(fd, buf, 24);
		t = now_ns();
		if (n < 24) {
			if (t >= t_end)
				break;
			stall_on_packet(&s200, t, 0, o->rate_bps);
			stall_on_packet(&s1s, t, 0, o->rate_bps);
			if (n <= 0 && errno != EAGAIN && errno != EWOULDBLOCK &&
			    errno != EINTR)
				break;
			continue;
		}
		if (unpack_hdr(buf, 24, &h) != 0)
			continue;
		len = h.pay_len;
		if (len < 24 || len > MAX_PAYLOAD)
			len = 24;
		rest = (int)len - 24;
		if (rest > 0 && recv_full(fd, buf + 24, rest) < rest)
			break;
		t = now_ns();
		if (!first)
			first = t;
		if (!have_seq) {
			expect = h.seq;
			have_seq = 1;
		}
		if (h.seq > expect)
			lost += (h.seq - expect);
		expect = (uint64_t)h.seq + 1;
		last_t = t;
		recv_bytes += len;
		recv_pkts++;
		lat_us = (t >= h.send_ns) ? (t - h.send_ns) / 1000ull : 0;
		lat_add(&lat, lat_us);
		stall_on_packet(&s200, t, len, o->rate_bps);
		stall_on_packet(&s1s, t, len, o->rate_bps);
	}
	stall_finish(&s200, now_ns());
	stall_finish(&s1s, now_ns());
	{
		uint64_t t1 = now_ns();
		double dur = (double)(t1 - t0) / 1e9;
		double play = first ? (double)((last_t ? last_t : t1) - first) / 1e9 : 0;
		double start = first ? (double)(first - t0) / 1e9 : dur;
		double goodput = play > 0 ? (8.0 * (double)recv_bytes) / play : 0;
		double r200 = play > 0 ? ((double)s200.stall_ns / 1e9) / play : 0;
		double r1 = play > 0 ? ((double)s1s.stall_ns / 1e9) / play : 0;
		uint64_t denom = recv_pkts + lost;

		snprintf(json, sizeof(json),
			 "{\n"
			 "  \"schema\": \"gmtp-ccid-bench-v1\",\n"
			 "  \"role\": \"recv\",\n"
			 "  \"transport\": \"tcp\",\n"
			 "  \"cc\": \"%s\",\n"
			 "  \"bind_port\": %u,\n"
			 "  \"duration_s\": %.6f,\n"
			 "  \"startup_s\": %.6f,\n"
			 "  \"recv_bytes\": %" PRIu64 ",\n"
			 "  \"recv_packets\": %" PRIu64 ",\n"
			 "  \"lost_packets\": %" PRIu64 ",\n"
			 "  \"loss_ratio\": %.8f,\n"
			 "  \"goodput_bps\": %.3f,\n"
			 "  \"media_rate_bps\": %" PRIu64 ",\n"
			 "  \"media_rate_attainment\": %.6f,\n"
			 "  \"stall_200ms\": {\"count\": %" PRIu64
			 ", \"duration_s\": %.6f, \"ratio\": %.6f},\n"
			 "  \"stall_1s\": {\"count\": %" PRIu64
			 ", \"duration_s\": %.6f, \"ratio\": %.6f},\n"
			 "  \"latency_us\": {\"n\": %" PRIu64
			 ", \"p50\": %" PRIu64 ", \"p95\": %" PRIu64
			 ", \"p99\": %" PRIu64 ", \"min\": %" PRIu64
			 ", \"max\": %" PRIu64 "}\n"
			 "}\n",
			 o->cc ? o->cc : "", live, dur, start,
			 recv_bytes, recv_pkts, lost,
			 denom ? (double)lost / (double)denom : 0.0,
			 goodput, o->rate_bps,
			 o->rate_bps ? goodput / (double)o->rate_bps : 0.0,
			 s200.stall_count, (double)s200.stall_ns / 1e9, r200,
			 s1s.stall_count, (double)s1s.stall_ns / 1e9, r1,
			 lat.n, lat_pct(&lat, 50), lat_pct(&lat, 95),
			 lat_pct(&lat, 99),
			 lat.n ? lat.min : 0, lat.n ? lat.max : 0);
		write_json(o->out_path, json);
	}
	free(lat.v);
	close(fd);
	return 0;
}

static int arg_eq(const char *a, const char *b)
{
	return strcmp(a, b) == 0;
}

static void usage(void)
{
	fprintf(stderr,
		"usage: tcp-bench send --host H --port P --cc cubic|bbr [opts]\n"
		"       tcp-bench recv --bind H --port P [opts]\n");
}

static int parse_opts(int argc, char **argv, struct opts *o)
{
	int i;

	memset(o, 0, sizeof(*o));
	o->bind_host = "0.0.0.0";
	o->host = "127.0.0.1";
	o->duration_s = 5.0;
	o->rate_bps = 1000000;
	o->pattern = "cbr";
	o->gop_s = 2.0;
	o->key_mult = 4;
	o->payload = 800;
	o->cc = "cubic";
	if (argc < 2)
		return -1;
	if (arg_eq(argv[1], "send"))
		o->is_send = 1;
	else if (arg_eq(argv[1], "recv"))
		o->is_send = 0;
	else
		return -1;
	for (i = 2; i < argc; ) {
		const char *k = argv[i];
		const char *v = (i + 1 < argc) ? argv[i + 1] : 0;

		if (!v)
			return -1;
		if (arg_eq(k, "--host"))
			o->host = v;
		else if (arg_eq(k, "--bind"))
			o->bind_host = v;
		else if (arg_eq(k, "--port"))
			o->port = (unsigned)atoi(v);
		else if (arg_eq(k, "--cc"))
			o->cc = v;
		else if (arg_eq(k, "--duration"))
			o->duration_s = atof(v);
		else if (arg_eq(k, "--rate-bps"))
			o->rate_bps = (uint64_t)strtoull(v, 0, 10);
		else if (arg_eq(k, "--pattern"))
			o->pattern = v;
		else if (arg_eq(k, "--gop-s"))
			o->gop_s = atof(v);
		else if (arg_eq(k, "--key-mult"))
			o->key_mult = atoi(v);
		else if (arg_eq(k, "--payload"))
			o->payload = (unsigned)atoi(v);
		else if (arg_eq(k, "--out"))
			o->out_path = v;
		else
			return -1;
		i += 2;
	}
	if (o->is_send && (o->port == 0 || o->port > 65535u))
		return -1;
	if (!o->is_send && o->port > 65535u)
		return -1;
	if (o->payload < 24 || o->payload > MAX_PAYLOAD)
		o->payload = 800;
	return 0;
}

int main(int argc, char **argv)
{
	struct opts o;

	if (parse_opts(argc, argv, &o) != 0) {
		usage();
		return 2;
	}
	return o.is_send ? run_send(&o) : run_recv(&o);
}
