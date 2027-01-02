/* SPDX-License-Identifier: GPL-2.0-only OR Apache-2.0 */
#include "gmtp/relayd.h"
#include "gmtp/proto.h"
#include "gmtp_hal.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void relayd_config_default(struct relayd_config *c)
{
	if (!c)
		return;
	memset(c, 0, sizeof(*c));
	snprintf(c->listen_host, sizeof(c->listen_host), "127.0.0.1");
	c->listen_port = 61230;
	snprintf(c->metrics_host, sizeof(c->metrics_host), "127.0.0.1");
	c->metrics_port = 0; /* ephemeral when metrics are enabled in tests */
	c->unicast_fanout = 1;
	c->max_flows = 256;
	c->max_clients = 1024;
	c->log_level = RELAYD_LOG_INFO;
	c->cc_up_prefer[0] = 0;
	c->n_cc_up_prefer = 1;
	c->cc_down_prefer[0] = 0;
	c->n_cc_down_prefer = 1;
	c->cc_allowed[0] = 0;
	c->cc_allowed[1] = 1;
	c->cc_allowed[2] = 2;
	c->cc_allowed[3] = 3;
	c->cc_allowed[4] = 4;
	c->n_cc_allowed = 5;
	c->cc_ecn = 0;
	c->cc_params[0] = 0;
}

int relayd_config_parse_gateway(struct relayd_config *c, const char *val)
{
	char buf[64];
	char exp[8];
	char *p, *tok;
	int saw = 0;

	if (!c || !val)
		return GMTP_EINVAL;
	snprintf(exp, sizeof(exp), "%u", (unsigned)GMTP_IPPROTO_EXPERIMENTAL);
	snprintf(buf, sizeof(buf), "%s", val);
	if (strcmp(buf, "off") == 0 || strcmp(buf, "0") == 0) {
		c->gateway_iana = 0;
		c->gateway_experimental = 0;
		return GMTP_OK;
	}
	c->gateway_iana = 0;
	c->gateway_experimental = 0;
	p = buf;
	while (*p) {
		while (*p == ',' || *p == ' ' || *p == '\t')
			p++;
		if (!*p)
			break;
		tok = p;
		while (*p && *p != ',' && *p != ' ' && *p != '\t')
			p++;
		if (*p)
			*p++ = 0;
		if (strcmp(tok, "on") == 0 || strcmp(tok, "100") == 0) {
			c->gateway_iana = 1;
			saw = 1;
		} else if (strcmp(tok, "experimental") == 0 ||
			   strcmp(tok, exp) == 0) {
			c->gateway_experimental = 1;
			saw = 1;
		} else {
			return GMTP_EINVAL;
		}
	}
	return saw ? GMTP_OK : GMTP_EINVAL;
}

static void trim(char *s)
{
	char *e;
	while (*s && isspace((unsigned char)*s))
		memmove(s, s + 1, strlen(s));
	e = s + strlen(s);
	while (e > s && isspace((unsigned char)e[-1])) {
		e--;
		*e = 0;
	}
}

static int parse_hostport(const char *in, char *host, size_t host_cap,
			  uint16_t *port)
{
	char *colon;
	char tmp[RELAYD_HOST_LEN];
	unsigned long p;
	char *end = 0;

	if (!in || !host || !port)
		return GMTP_EINVAL;
	snprintf(tmp, sizeof(tmp), "%s", in);
	if (tmp[0] == '[') {
		char *rb = strchr(tmp, ']');

		if (!rb || rb[1] != ':')
			return GMTP_EINVAL;
		*rb = 0;
		snprintf(host, host_cap, "%s", tmp + 1);
		p = strtoul(rb + 2, &end, 10);
	} else {
		colon = strrchr(tmp, ':');
		if (!colon)
			return GMTP_EINVAL;
		if (strchr(tmp, ':') != colon) {
			/* bare IPv6 without port */
			return GMTP_EINVAL;
		}
		*colon = 0;
		snprintf(host, host_cap, "%s", tmp);
		p = strtoul(colon + 1, &end, 10);
	}
	if (!end || *end || p > 65535ul)
		return GMTP_EINVAL;
	*port = (uint16_t)p;
	return GMTP_OK;
}


static int parse_ccid_list(const char *in, uint8_t *out, uint8_t *n, uint8_t cap)
{
	char buf[128];
	char *p, *tok;
	unsigned got = 0;
	unsigned long v;
	char *end;

	if (!in || !out || !n)
		return GMTP_EINVAL;
	snprintf(buf, sizeof(buf), "%s", in);
	p = buf;
	while (*p) {
		while (*p == ' ' || *p == '\t' || *p == ',')
			p++;
		if (!*p)
			break;
		tok = p;
		while (*p && *p != ' ' && *p != '\t' && *p != ',')
			p++;
		if (*p)
			*p++ = 0;
		end = 0;
		v = strtoul(tok, &end, 10);
		if (!end || *end || v > 0xFE)
			return GMTP_EINVAL;
		if (got >= cap)
			return GMTP_ENOBUFS;
		out[got++] = (uint8_t)v;
	}
	if (!got)
		return GMTP_EINVAL;
	*n = (uint8_t)got;
	return GMTP_OK;
}

static int parse_hex_flow(const char *in, uint8_t out[RELAYD_FLOWNAME_LEN])
{
	unsigned i;
	char buf[3];

	if (!in || strlen(in) != 32)
		return GMTP_EINVAL;
	buf[2] = 0;
	for (i = 0; i < RELAYD_FLOWNAME_LEN; i++) {
		unsigned v;
		char *end = 0;

		buf[0] = in[i * 2];
		buf[1] = in[i * 2 + 1];
		if (!isxdigit((unsigned char)buf[0]) ||
		    !isxdigit((unsigned char)buf[1]))
			return GMTP_EINVAL;
		v = (unsigned)strtoul(buf, &end, 16);
		if (!end || *end)
			return GMTP_EINVAL;
		out[i] = (uint8_t)v;
	}
	return GMTP_OK;
}

static int add_str(char table[][64], unsigned *n, const char *val)
{
	if (*n >= RELAYD_MAX_ALLOW)
		return GMTP_ENOBUFS;
	snprintf(table[*n], 64, "%s", val);
	(*n)++;
	return GMTP_OK;
}

int relayd_config_load(struct relayd_config *c, const char *path)
{
	FILE *f;
	char line[512];
	int lineno = 0;

	if (!c || !path)
		return GMTP_EINVAL;
	relayd_config_default(c);
	f = fopen(path, "r");
	if (!f)
		return GMTP_ENOENT;
	while (fgets(line, sizeof(line), f)) {
		char *key, *val, *hash;

		lineno++;
		hash = strchr(line, '#');
		if (hash)
			*hash = 0;
		trim(line);
		if (!line[0])
			continue;
		key = line;
		val = line;
		while (*val && !isspace((unsigned char)*val))
			val++;
		if (*val) {
			*val = 0;
			val++;
			trim(val);
		}
		if (strcmp(key, "listen") == 0) {
			if (parse_hostport(val, c->listen_host,
					   sizeof(c->listen_host),
					   &c->listen_port) != GMTP_OK) {
				fclose(f);
				return GMTP_EINVAL;
			}
		} else if (strcmp(key, "metrics") == 0) {
			if (parse_hostport(val, c->metrics_host,
					   sizeof(c->metrics_host),
					   &c->metrics_port) != GMTP_OK) {
				fclose(f);
				return GMTP_EINVAL;
			}
		} else if (strcmp(key, "gateway") == 0) {
			if (relayd_config_parse_gateway(c, val) != GMTP_OK) {
				fclose(f);
				return GMTP_EINVAL;
			}
		} else if (strcmp(key, "unicast") == 0) {
			c->unicast_fanout = (strcmp(val, "0") != 0 &&
					     strcmp(val, "off") != 0);
		} else if (strcmp(key, "mcast-egress") == 0) {
			if (parse_hostport(val, c->mcast_group,
					   sizeof(c->mcast_group),
					   &c->mcast_port) != GMTP_OK) {
				fclose(f);
				return GMTP_EINVAL;
			}
		} else if (strcmp(key, "mcast-egress-v6") == 0) {
			if (parse_hostport(val, c->mcast6_group,
					   sizeof(c->mcast6_group),
					   &c->mcast6_port) != GMTP_OK) {
				fclose(f);
				return GMTP_EINVAL;
			}
		} else if (strcmp(key, "upstream") == 0) {
			if (parse_hostport(val, c->upstream_host,
					   sizeof(c->upstream_host),
					   &c->upstream_port) != GMTP_OK) {
				fclose(f);
				return GMTP_EINVAL;
			}
		} else if (strcmp(key, "max-flows") == 0) {
			c->max_flows = (uint32_t)strtoul(val, 0, 10);
		} else if (strcmp(key, "max-clients") == 0) {
			c->max_clients = (uint32_t)strtoul(val, 0, 10);
		} else if (strcmp(key, "log-level") == 0) {
			if (strcmp(val, "debug") == 0)
				c->log_level = RELAYD_LOG_DEBUG;
			else if (strcmp(val, "info") == 0)
				c->log_level = RELAYD_LOG_INFO;
			else if (strcmp(val, "warn") == 0)
				c->log_level = RELAYD_LOG_WARN;
			else if (strcmp(val, "error") == 0)
				c->log_level = RELAYD_LOG_ERROR;
		} else if (strcmp(key, "allow-peer") == 0) {
			if (add_str(c->allow_peer, &c->n_allow_peer, val) !=
			    GMTP_OK) {
				fclose(f);
				return GMTP_ENOBUFS;
			}
		} else if (strcmp(key, "allow-target") == 0) {
			if (add_str(c->allow_target, &c->n_allow_target, val) !=
			    GMTP_OK) {
				fclose(f);
				return GMTP_ENOBUFS;
			}
		} else if (strcmp(key, "allow-flow") == 0) {
			if (c->n_allow_flow >= RELAYD_MAX_ALLOW) {
				fclose(f);
				return GMTP_ENOBUFS;
			}
			if (parse_hex_flow(val, c->allow_flow[c->n_allow_flow]) !=
			    GMTP_OK) {
				fclose(f);
				return GMTP_EINVAL;
			}
			c->n_allow_flow++;
		} else if (strcmp(key, "relay-id") == 0) {
			if (parse_hex_flow(val, c->relay_id) != GMTP_OK) {
				fclose(f);
				return GMTP_EINVAL;
			}
			c->has_relay_id = 1;
		} else if (strcmp(key, "cc.up.prefer") == 0) {
			if (parse_ccid_list(val, c->cc_up_prefer,
					    &c->n_cc_up_prefer, 8) != GMTP_OK) {
				fclose(f);
				return GMTP_EINVAL;
			}
		} else if (strcmp(key, "cc.down.prefer") == 0) {
			if (parse_ccid_list(val, c->cc_down_prefer,
					    &c->n_cc_down_prefer, 8) != GMTP_OK) {
				fclose(f);
				return GMTP_EINVAL;
			}
		} else if (strcmp(key, "cc.allowed") == 0) {
			if (parse_ccid_list(val, c->cc_allowed,
					    &c->n_cc_allowed, 8) != GMTP_OK) {
				fclose(f);
				return GMTP_EINVAL;
			}
		} else if (strcmp(key, "cc.ecn") == 0) {
			if (strcmp(val, "off") == 0)
				c->cc_ecn = 0;
			else if (strcmp(val, "classic") == 0)
				c->cc_ecn = 1;
			else if (strcmp(val, "l4s") == 0)
				c->cc_ecn = 2;
			else {
				fclose(f);
				return GMTP_EINVAL;
			}
		} else if (strcmp(key, "cc.params") == 0) {
			size_t n = strlen(val);

			if (n >= sizeof(c->cc_params)) {
				fclose(f);
				return GMTP_EINVAL;
			}
			memcpy(c->cc_params, val, n + 1);
		} else {
			(void)lineno;
			fclose(f);
			return GMTP_EINVAL;
		}
	}
	fclose(f);
	if (c->max_flows == 0)
		c->max_flows = 256;
	if (c->max_clients == 0)
		c->max_clients = 1024;
	return GMTP_OK;
}
