/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * gmtp-bench - timed GMTP-over-UDP flow generator and sink for the
 * CCID comparative harness (issue #143).
 *
 *   gmtp-bench send --host H --port P [options]
 *   gmtp-bench recv --bind H --port P [options]
 *
 * Payload is a small header (seq, send timestamp, frame id, flags)
 * followed by padding. The receiver simulates 200 ms and 1 s playout
 * buffers online and writes a JSON metrics object.
 */
#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif
#include "gmtp/libgmtp.h"
#include "gmtp/cc.h"

#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <time.h>

#ifdef _WIN32
# include <windows.h>
#else
# include <unistd.h>
#endif

#define MAGIC 0x31424d47u /* 'GMB1' little-endian */
#define FLAG_KEY 0x01u
#define MAX_PAYLOAD 1400
#define LAT_CAP 8192
#define RATE_WIN 8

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
	uint64_t n;
	uint64_t *v;
	size_t cap;
	uint64_t min;
	uint64_t max;
};

struct rate_acc {
	uint64_t bytes[RATE_WIN];
	uint64_t start_ns;
	int filled;
	double mean;
	double m2;
	uint64_t windows;
};

struct opts {
	int is_send;
	const char *host;
	const char *bind_host;
	unsigned port;
	int ccid;
	int ecn;
	int strict;
	double duration_s;
	uint64_t rate_bps;
	uint64_t max_tx_bps;
	uint64_t rate_min;
	uint64_t rate_max;
	const char *pattern; /* cbr / vbr */
	double gop_s;
	int key_mult;
	unsigned payload;
	unsigned flowname_set;
	uint8_t flowname[GMTP_LIB_FLOWNAME_LEN];
	uint32_t seed;
	const char *reporter; /* normal, slow, lying-low, lying-high */
	uint64_t slow_bps;
	double lie_factor;
	const char *out_path;
	int json_fd_done;
	int join;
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
	if (t_ns <= n)
		return;
#ifdef _WIN32
	{
		uint64_t ms = (t_ns - n) / 1000000ull;
		if (ms)
			Sleep((DWORD)ms);
	}
#else
	{
		struct timespec ts;
		uint64_t d = t_ns - n;

		ts.tv_sec = (time_t)(d / 1000000000ull);
		ts.tv_nsec = (long)(d % 1000000000ull);
		while (nanosleep(&ts, &ts) == -1 && errno == EINTR)
			;
	}
#endif
}

static uint32_t wr_le32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
	p[2] = (uint8_t)(v >> 16);
	p[3] = (uint8_t)(v >> 24);
	return 4;
}

static uint32_t wr_le16(uint8_t *p, uint16_t v)
{
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
	return 2;
}

static uint32_t wr_le64(uint8_t *p, uint64_t v)
{
	wr_le32(p, (uint32_t)v);
	wr_le32(p + 4, (uint32_t)(v >> 32));
	return 8;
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

static int pack_hdr(uint8_t *buf, size_t cap, const struct bench_hdr *h)
{
	if (cap < 24)
		return -1;
	wr_le32(buf + 0, h->magic);
	wr_le32(buf + 4, h->seq);
	wr_le64(buf + 8, h->send_ns);
	wr_le32(buf + 16, h->frame_id);
	wr_le16(buf + 20, h->pay_len);
	buf[22] = h->flags;
	buf[23] = h->reserved;
	return 24;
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
	h->reserved = buf[23];
	return 0;
}

static void stall_init(struct stall_acc *s, double depth_s)
{
	memset(s, 0, sizeof(*s));
	s->depth_s = depth_s;
}

/* Simpler, clearer playout model applied at the end of each recv. */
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
	a->v = (uint64_t *)malloc(sizeof(uint64_t) * a->cap);
	return a->v ? 0 : -1;
}

static void lat_add(struct lat_acc *a, uint64_t us)
{
	if (us < a->min)
		a->min = us;
	if (us > a->max)
		a->max = us;
	if (a->n < a->cap) {
		a->v[a->n++] = us;
		return;
	}
	/* Reservoir: replace a random slot so the tail stays useful. */
	{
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
	size_t n, idx;
	uint64_t *tmp;
	uint64_t v;

	n = a->n < a->cap ? (size_t)a->n : a->cap;
	if (n == 0)
		return 0;
	tmp = (uint64_t *)malloc(n * sizeof(uint64_t));
	if (!tmp)
		return 0;
	memcpy(tmp, a->v, n * sizeof(uint64_t));
	qsort(tmp, n, sizeof(uint64_t), cmp_u64);
	idx = (size_t)(((double)(n - 1) * (double)pct) / 100.0);
	v = tmp[idx];
	free(tmp);
	return v;
}

static void rate_init(struct rate_acc *r, uint64_t t0)
{
	memset(r, 0, sizeof(*r));
	r->start_ns = t0;
}

static void rate_add(struct rate_acc *r, uint64_t t_ns, uint32_t bytes)
{
	int w = (int)((t_ns - r->start_ns) / 1000000000ull);
	double bps, d;

	if (w < 0)
		return;
	if (w >= RATE_WIN) {
		/* roll: close the oldest full second that is leaving */
		if (r->windows > 0 || r->filled) {
			bps = 8.0 * (double)r->bytes[0];
			if (r->windows == 0)
				r->mean = bps;
			else {
				d = bps - r->mean;
				r->mean += d / (double)(r->windows + 1);
				r->m2 += d * (bps - r->mean);
			}
			r->windows++;
		}
		memmove(&r->bytes[0], &r->bytes[1],
			sizeof(uint64_t) * (RATE_WIN - 1));
		r->bytes[RATE_WIN - 1] = 0;
		r->start_ns += 1000000000ull;
		r->filled = 1;
		w = RATE_WIN - 1;
	}
	if (w < RATE_WIN)
		r->bytes[w] += bytes;
}

static double rate_cov(const struct rate_acc *r)
{
	if (r->windows < 2 || r->mean <= 0)
		return 0.0;
	return sqrt(r->m2 / (double)(r->windows - 1)) / r->mean;
}

static int apply_cc(gmtp_socket *s, const struct opts *o)
{
	struct gmtp_cc_params_user u;
	int rc, ccid = o->ccid;
	gmtp_session_config_t cfg;

	gmtp_session_config_init(&cfg);
	cfg.ccid_pref[0] = (uint8_t)o->ccid;
	cfg.n_ccid_pref = 1;
	cfg.strict = (uint8_t)o->strict;
	cfg.ecn = (uint8_t)o->ecn;
	cfg.media_rate = o->rate_bps;
	cfg.max_tx_rate = o->max_tx_bps;
	/* Socket already exists; apply via sockopts. */
	(void)cfg;
	memset(&u, 0, sizeof(u));
	u.struct_size = (uint32_t)sizeof(u);
	u.rate_min = o->rate_min ? o->rate_min :
		     (o->rate_bps ? o->rate_bps / 4 : 1000);
	u.rate_max = o->rate_max ? o->rate_max :
		     (o->max_tx_bps ? o->max_tx_bps :
		      (o->rate_bps ? o->rate_bps * 4 : 8000000));
	u.ecn = (uint8_t)o->ecn;
	rc = gmtp_setsockopt(s, GMTP_SO_CC_PARAMS, &u, sizeof(u));
	if (rc != GMTP_OK)
		return rc;
	return gmtp_setsockopt(s, GMTP_SO_CCID, &ccid, sizeof(ccid));
}

static int parse_flowname(struct opts *o, const char *hex)
{
	size_t i, n = strlen(hex);
	static const char *digits = "0123456789abcdef";

	if (n != 32)
		return -1;
	memset(o->flowname, 0, sizeof(o->flowname));
	for (i = 0; i < 16; i++) {
		const char *a = strchr(digits, hex[2 * i] | 0x20);
		const char *b = strchr(digits, hex[2 * i + 1] | 0x20);
		if (!a || !b)
			return -1;
		o->flowname[i] = (uint8_t)(((a - digits) << 4) | (b - digits));
	}
	o->flowname_set = 1;
	return 0;
}

static void usage(void)
{
	fprintf(stderr,
		"usage: gmtp-bench send --host H --port P [opts]\n"
		"       gmtp-bench recv --bind H --port P [opts]\n"
		"opts: --ccid N --ecn 0|1|2 --duration S --rate-bps N\n"
		"      --max-tx-bps N --rate-min N --rate-max N\n"
		"      --pattern cbr|vbr --gop-s S --key-mult N --payload N\n"
		"      --flowname HEX32 --seed N --out FILE\n"
		"      --reporter normal|slow|lying-low|lying-high\n"
		"      --slow-rate-bps N --lie-factor F --strict 0|1\n"
		"      --join   recv connects to --host --port (relay fan-out)\n");
}

static int arg_eq(const char *a, const char *b)
{
	return strcmp(a, b) == 0;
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
	o->reporter = "normal";
	o->lie_factor = 0.25;
	o->out_path = 0;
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

		if (arg_eq(k, "--join")) {
			o->join = 1;
			i++;
			continue;
		}
		if (!v && k[0] == '-')
			return -1;
		if (arg_eq(k, "--host"))
			o->host = v;
		else if (arg_eq(k, "--bind"))
			o->bind_host = v;
		else if (arg_eq(k, "--port"))
			o->port = (unsigned)atoi(v);
		else if (arg_eq(k, "--ccid"))
			o->ccid = atoi(v);
		else if (arg_eq(k, "--ecn"))
			o->ecn = atoi(v);
		else if (arg_eq(k, "--strict"))
			o->strict = atoi(v);
		else if (arg_eq(k, "--duration"))
			o->duration_s = atof(v);
		else if (arg_eq(k, "--rate-bps"))
			o->rate_bps = (uint64_t)strtoull(v, 0, 10);
		else if (arg_eq(k, "--max-tx-bps"))
			o->max_tx_bps = (uint64_t)strtoull(v, 0, 10);
		else if (arg_eq(k, "--rate-min"))
			o->rate_min = (uint64_t)strtoull(v, 0, 10);
		else if (arg_eq(k, "--rate-max"))
			o->rate_max = (uint64_t)strtoull(v, 0, 10);
		else if (arg_eq(k, "--pattern"))
			o->pattern = v;
		else if (arg_eq(k, "--gop-s"))
			o->gop_s = atof(v);
		else if (arg_eq(k, "--key-mult"))
			o->key_mult = atoi(v);
		else if (arg_eq(k, "--payload"))
			o->payload = (unsigned)atoi(v);
		else if (arg_eq(k, "--flowname")) {
			if (parse_flowname(o, v) != 0)
				return -1;
		} else if (arg_eq(k, "--seed"))
			o->seed = (uint32_t)strtoul(v, 0, 10);
		else if (arg_eq(k, "--reporter"))
			o->reporter = v;
		else if (arg_eq(k, "--slow-rate-bps"))
			o->slow_bps = (uint64_t)strtoull(v, 0, 10);
		else if (arg_eq(k, "--lie-factor"))
			o->lie_factor = atof(v);
		else if (arg_eq(k, "--out"))
			o->out_path = v;
		else
			return -1;
		i += 2;
	}
	if (o->port == 0 || o->port > 65535u)
		return -1;
	if (o->payload < 24 || o->payload > MAX_PAYLOAD)
		o->payload = 800;
	return 0;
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
		fprintf(stderr, "gmtp-bench: cannot write %s\n", path);
		fputs(body, stdout);
		return;
	}
	fputs(body, f);
	fclose(f);
}

static int run_send(const struct opts *o)
{
	gmtp_socket *s;
	uint8_t buf[MAX_PAYLOAD];
	uint64_t t0, t_end, next, seq = 0, sent_bytes = 0, sent_pkts = 0;
	uint64_t floor_hits = 0, first_ok = 0;
	uint32_t frame = 0;
	int rc, n;
	char json[2048];
	struct gmtp_cc_metrics met;
	int got_ccid = -1;
	double fps, frame_int, gop;
	uint32_t pace_payload;

	if (gmtp_lib_init() != GMTP_OK)
		return 1;
	s = gmtp_socket_new(0);
	if (!s) {
		gmtp_lib_shutdown();
		return 1;
	}
	rc = apply_cc(s, o);
	if (rc != GMTP_OK) {
		fprintf(stderr, "gmtp-bench: ccopts: %s\n",
			gmtp_lib_strerror(rc));
		gmtp_socket_free(s);
		gmtp_lib_shutdown();
		return 1;
	}
	if (o->flowname_set) {
		rc = gmtp_setsockopt(s, GMTP_SO_FLOWNAME, o->flowname,
				     GMTP_LIB_FLOWNAME_LEN);
		if (rc != GMTP_OK) {
			fprintf(stderr, "gmtp-bench: flowname: %s\n",
				gmtp_lib_strerror(rc));
			gmtp_socket_free(s);
			gmtp_lib_shutdown();
			return 1;
		}
	}
	rc = gmtp_bind(s, 0, 0);
	if (rc != GMTP_OK) {
		fprintf(stderr, "gmtp-bench: bind: %s\n",
			gmtp_lib_strerror(rc));
		gmtp_socket_free(s);
		gmtp_lib_shutdown();
		return 1;
	}
	(void)gmtp_set_recv_timeout(s, 200);
	rc = gmtp_connect(s, o->host, (uint16_t)o->port);
	if (rc != GMTP_OK) {
		fprintf(stderr, "gmtp-bench: connect: %s\n",
			gmtp_lib_strerror(rc));
		gmtp_socket_free(s);
		gmtp_lib_shutdown();
		return 1;
	}
	got_ccid = gmtp_socket_get_ccid(s);
	t0 = now_ns();
	t_end = t0 + (uint64_t)(o->duration_s * 1e9);
	next = t0;
	fps = 30.0;
	frame_int = 1.0 / fps;
	gop = o->gop_s > 0 ? o->gop_s : 2.0;
	pace_payload = o->payload;
	memset(buf, 0x5a, sizeof(buf));
	while (now_ns() < t_end) {
		struct bench_hdr h;
		int key = 0;
		uint32_t len = pace_payload;
		uint64_t allowed = o->rate_bps;
		double gap;

		if (gmtp_socket_get_cc_info(s, &met) == GMTP_OK) {
			if (met.allowed_rate && met.allowed_rate < allowed)
				allowed = met.allowed_rate;
			if (met.n_floor_excluded)
				floor_hits = met.n_floor_excluded;
			got_ccid = (int)met.ccid;
		}
		if (o->max_tx_bps && allowed > o->max_tx_bps)
			allowed = o->max_tx_bps;
		if (strcmp(o->pattern, "vbr") == 0) {
			double t = (double)(now_ns() - t0) / 1e9;
			double gpos = fmod(t, gop);

			key = (gpos < frame_int);
			if (key)
				len = pace_payload * (uint32_t)o->key_mult;
			if (len > MAX_PAYLOAD)
				len = MAX_PAYLOAD;
		}
		h.magic = MAGIC;
		h.seq = (uint32_t)seq;
		h.send_ns = now_ns();
		h.frame_id = frame;
		h.pay_len = (uint16_t)len;
		h.flags = key ? FLAG_KEY : 0;
		h.reserved = 0;
		(void)pack_hdr(buf, sizeof(buf), &h);
		n = gmtp_send(s, buf, len);
		if (n == GMTP_EAGAIN || n == GMTP_ENOBUFS) {
			sleep_until(now_ns() + 2000000ull);
			continue;
		}
		if (n < 0) {
			fprintf(stderr, "gmtp-bench: send: %s\n",
				gmtp_lib_strerror(n));
			break;
		}
		if (!first_ok)
			first_ok = now_ns();
		sent_bytes += (uint64_t)n;
		sent_pkts++;
		seq++;
		frame++;
		if (allowed == 0)
			allowed = o->rate_bps ? o->rate_bps : 1;
		gap = (8.0 * (double)len) / (double)allowed;
		if (gap < 0.00005)
			gap = 0.00005;
		next += (uint64_t)(gap * 1e9);
		sleep_until(next);
		if (now_ns() > next + 20000000ull)
			next = now_ns();
	}
	{
		double dur = (double)(now_ns() - t0) / 1e9;
		double start = first_ok ? (double)(first_ok - t0) / 1e9 : dur;

		snprintf(json, sizeof(json),
			 "{\n"
			 "  \"schema\": \"gmtp-ccid-bench-v1\",\n"
			 "  \"role\": \"send\",\n"
			 "  \"ccid_requested\": %d,\n"
			 "  \"ccid_negotiated\": %d,\n"
			 "  \"ecn\": %d,\n"
			 "  \"duration_s\": %.6f,\n"
			 "  \"startup_s\": %.6f,\n"
			 "  \"sent_bytes\": %" PRIu64 ",\n"
			 "  \"sent_packets\": %" PRIu64 ",\n"
			 "  \"goodput_bps\": %.3f,\n"
			 "  \"media_rate_bps\": %" PRIu64 ",\n"
			 "  \"media_rate_attainment\": %.6f,\n"
			 "  \"floor_hits\": %" PRIu64 ",\n"
			 "  \"pattern\": \"%s\"\n"
			 "}\n",
			 o->ccid, got_ccid, o->ecn, dur, start,
			 sent_bytes, sent_pkts,
			 dur > 0 ? (8.0 * (double)sent_bytes) / dur : 0.0,
			 o->rate_bps,
			 (o->rate_bps > 0 && dur > 0) ?
			   ((8.0 * (double)sent_bytes) / dur) /
			   (double)o->rate_bps : 0.0,
			 floor_hits, o->pattern);
		write_json(o->out_path, json);
	}
	gmtp_socket_free(s);
	gmtp_lib_shutdown();
	return 0;
}

static int run_recv(const struct opts *o)
{
	gmtp_socket *s, *c;
	uint8_t buf[MAX_PAYLOAD + 64];
	uint64_t t0, t_end, recv_bytes = 0, recv_pkts = 0, lost = 0;
	uint64_t expect = 0, first = 0, last_seq = 0, last_t = 0;
	uint64_t floor_hits = 0;
	int have_seq = 0, rc, n, got_ccid = -1;
	char json[4096];
	struct stall_acc s200, s1s;
	struct lat_acc lat;
	struct rate_acc rates;
	struct gmtp_lib_endpoint ep;
	int protocol_lie = 0;
	uint64_t slow_bps = o->slow_bps;
	uint64_t slow_credit_ns = 0;

	if (lat_init(&lat) != 0)
		return 1;
	stall_init(&s200, 0.200);
	stall_init(&s1s, 1.000);
	if (gmtp_lib_init() != GMTP_OK)
		return 1;
	s = gmtp_socket_new(0);
	if (!s) {
		free(lat.v);
		gmtp_lib_shutdown();
		return 1;
	}
	rc = apply_cc(s, o);
	if (rc != GMTP_OK) {
		fprintf(stderr, "gmtp-bench: ccopts: %s\n",
			gmtp_lib_strerror(rc));
		free(lat.v);
		gmtp_socket_free(s);
		gmtp_lib_shutdown();
		return 1;
	}
	if (o->flowname_set) {
		rc = gmtp_setsockopt(s, GMTP_SO_FLOWNAME, o->flowname,
				     GMTP_LIB_FLOWNAME_LEN);
		if (rc != GMTP_OK) {
			fprintf(stderr, "gmtp-bench: flowname: %s\n",
				gmtp_lib_strerror(rc));
			free(lat.v);
			gmtp_socket_free(s);
			gmtp_lib_shutdown();
			return 1;
		}
	}
	if (o->join) {
		rc = gmtp_bind(s, o->bind_host[0] ? o->bind_host : 0, 0);
		if (rc != GMTP_OK) {
			fprintf(stderr, "gmtp-bench: bind: %s\n",
				gmtp_lib_strerror(rc));
			free(lat.v);
			gmtp_socket_free(s);
			gmtp_lib_shutdown();
			return 1;
		}
		(void)gmtp_set_recv_timeout(s, (int)(o->duration_s * 1000.0) + 5000);
		rc = gmtp_connect(s, o->host, (uint16_t)o->port);
		if (rc != GMTP_OK) {
			fprintf(stderr, "gmtp-bench: join: %s\n",
				gmtp_lib_strerror(rc));
			free(lat.v);
			gmtp_socket_free(s);
			gmtp_lib_shutdown();
			return 1;
		}
		(void)gmtp_getsockname(s, &ep);
		c = s;
		s = 0;
		fprintf(stderr, "gmtp-bench: joined %s:%u (local UDP %u)\n",
			o->host, o->port, (unsigned)ep.port);
	} else {
		rc = gmtp_bind(s, o->bind_host, (uint16_t)o->port);
		if (rc != GMTP_OK) {
			fprintf(stderr, "gmtp-bench: bind: %s\n",
				gmtp_lib_strerror(rc));
			free(lat.v);
			gmtp_socket_free(s);
			gmtp_lib_shutdown();
			return 1;
		}
		(void)gmtp_getsockname(s, &ep);
		fprintf(stderr, "gmtp-bench: listening on UDP port %u\n",
			(unsigned)ep.port);
		rc = gmtp_listen(s, 8);
		if (rc != GMTP_OK) {
			fprintf(stderr, "gmtp-bench: listen: %s\n",
				gmtp_lib_strerror(rc));
			free(lat.v);
			gmtp_socket_free(s);
			gmtp_lib_shutdown();
			return 1;
		}
		(void)gmtp_set_recv_timeout(s, (int)(o->duration_s * 1000.0) + 5000);
		c = gmtp_accept(s);
		if (!c) {
			fprintf(stderr, "gmtp-bench: accept failed or timed out\n");
			free(lat.v);
			gmtp_socket_free(s);
			gmtp_lib_shutdown();
			return 1;
		}
	}
	(void)gmtp_set_recv_timeout(c, 250);
	got_ccid = gmtp_socket_get_ccid(c);
	t0 = now_ns();
	rate_init(&rates, t0);
	t_end = t0 + (uint64_t)(o->duration_s * 1e9) + 1000000000ull;
	if (strcmp(o->reporter, "slow") == 0 && slow_bps == 0)
		slow_bps = o->rate_bps ? o->rate_bps / 4 : 250000;
	if (strcmp(o->reporter, "lying-low") == 0) {
		protocol_lie = 0;
		if (slow_bps == 0)
			slow_bps = o->rate_bps ?
				   (uint64_t)((double)o->rate_bps *
					      (o->lie_factor > 0 ?
					       o->lie_factor : 0.25)) :
				   100000;
	}
	/* lying-high cannot spoof GMTP feedback without a libgmtp hook. */
	slow_credit_ns = t0;
	while (now_ns() < t_end) {
		struct bench_hdr h;
		uint64_t t, lat_us;
		struct gmtp_cc_metrics met;

		n = gmtp_recv(c, buf, sizeof(buf));
		t = now_ns();
		if (n == GMTP_EAGAIN || n == GMTP_ETIMEDOUT) {
			/* Stop at the end of the stream, not the idle drain. */
			if (first && last_t && t - last_t > 400000000ull)
				break;
			if (first) {
				stall_on_packet(&s200, t, 0, o->rate_bps);
				stall_on_packet(&s1s, t, 0, o->rate_bps);
			}
			continue;
		}
		if (n < 0)
			break;
		if (unpack_hdr(buf, n, &h) != 0)
			continue;
		if (slow_bps > 0) {
			uint64_t need = (8ull * (uint64_t)n * 1000000000ull) /
					slow_bps;
			slow_credit_ns += need;
			if (slow_credit_ns > t)
				sleep_until(slow_credit_ns);
		}
		if (!first)
			first = t;
		if (!have_seq) {
			expect = h.seq;
			have_seq = 1;
		}
		if (h.seq > expect)
			lost += (h.seq - expect);
		expect = (uint64_t)h.seq + 1;
		last_seq = h.seq;
		last_t = t;
		recv_bytes += (uint64_t)n;
		recv_pkts++;
		if (t >= h.send_ns)
			lat_us = (t - h.send_ns) / 1000ull;
		else
			lat_us = 0;
		lat_add(&lat, lat_us);
		stall_on_packet(&s200, t, (uint32_t)n, o->rate_bps);
		stall_on_packet(&s1s, t, (uint32_t)n, o->rate_bps);
		rate_add(&rates, t, (uint32_t)n);
		if (gmtp_socket_get_cc_info(c, &met) == GMTP_OK) {
			floor_hits = met.n_floor_excluded;
			got_ccid = (int)met.ccid;
		}
		(void)last_seq;
	}
	stall_finish(&s200, last_t ? last_t : now_ns());
	stall_finish(&s1s, last_t ? last_t : now_ns());
	{
		uint64_t t1 = now_ns();
		double dur = (double)(t1 - t0) / 1e9;
		double play = first ? (double)((last_t ? last_t : t1) - first) /
				1e9 : 0.0;
		double start = first ? (double)(first - t0) / 1e9 : dur;
		double goodput = play > 0 ? (8.0 * (double)recv_bytes) / play : 0;
		double r200 = play > 0 ? ((double)s200.stall_ns / 1e9) / play : 0;
		double r1 = play > 0 ? ((double)s1s.stall_ns / 1e9) / play : 0;
		uint64_t denom = recv_pkts + lost;

		snprintf(json, sizeof(json),
			 "{\n"
			 "  \"schema\": \"gmtp-ccid-bench-v1\",\n"
			 "  \"role\": \"recv\",\n"
			 "  \"bind_port\": %u,\n"
			 "  \"ccid_requested\": %d,\n"
			 "  \"ccid_negotiated\": %d,\n"
			 "  \"ecn\": %d,\n"
			 "  \"reporter\": \"%s\",\n"
			 "  \"protocol_lie\": %s,\n"
			 "  \"duration_s\": %.6f,\n"
			 "  \"startup_s\": %.6f,\n"
			 "  \"recv_bytes\": %" PRIu64 ",\n"
			 "  \"recv_packets\": %" PRIu64 ",\n"
			 "  \"lost_packets\": %" PRIu64 ",\n"
			 "  \"loss_ratio\": %.8f,\n"
			 "  \"goodput_bps\": %.3f,\n"
			 "  \"media_rate_bps\": %" PRIu64 ",\n"
			 "  \"media_rate_attainment\": %.6f,\n"
			 "  \"floor_hits\": %" PRIu64 ",\n"
			 "  \"rate_cov\": %.6f,\n"
			 "  \"stall_200ms\": {\"count\": %" PRIu64
			 ", \"duration_s\": %.6f, \"ratio\": %.6f},\n"
			 "  \"stall_1s\": {\"count\": %" PRIu64
			 ", \"duration_s\": %.6f, \"ratio\": %.6f},\n"
			 "  \"latency_us\": {\"n\": %" PRIu64
			 ", \"p50\": %" PRIu64 ", \"p95\": %" PRIu64
			 ", \"p99\": %" PRIu64 ", \"min\": %" PRIu64
			 ", \"max\": %" PRIu64 "}\n"
			 "}\n",
			 (unsigned)ep.port, o->ccid, got_ccid, o->ecn,
			 o->reporter, protocol_lie ? "true" : "false",
			 dur, start, recv_bytes, recv_pkts, lost,
			 denom ? (double)lost / (double)denom : 0.0,
			 goodput, o->rate_bps,
			 o->rate_bps ? goodput / (double)o->rate_bps : 0.0,
			 floor_hits, rate_cov(&rates),
			 s200.stall_count, (double)s200.stall_ns / 1e9, r200,
			 s1s.stall_count, (double)s1s.stall_ns / 1e9, r1,
			 lat.n, lat_pct(&lat, 50), lat_pct(&lat, 95),
			 lat_pct(&lat, 99),
			 lat.n ? lat.min : 0, lat.n ? lat.max : 0);
		write_json(o->out_path, json);
	}
	free(lat.v);
	gmtp_socket_free(c);
	if (s)
		gmtp_socket_free(s);
	gmtp_lib_shutdown();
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
