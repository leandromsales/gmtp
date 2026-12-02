/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * gmtp-relayd - portable GMTP relay / kernel-to-UDP gateway (#65).
 *
 *   gmtp-relayd [-c file] [--listen host:port] [--metrics host:port]
 *               [--gateway 100[,254]] [--log-level info]
 */
#include "gmtp/relayd.h"
#include "gmtp_hal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef _WIN32
#include <signal.h>
#else
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

static struct relayd *g_daemon;

#ifndef _WIN32
static void on_signal(int sig)
{
	(void)sig;
	if (g_daemon)
		relayd_request_stop(g_daemon);
}
#else
static BOOL WINAPI on_console(DWORD ev)
{
	if (ev == CTRL_C_EVENT || ev == CTRL_BREAK_EVENT ||
	    ev == CTRL_CLOSE_EVENT) {
		if (g_daemon)
			relayd_request_stop(g_daemon);
		return TRUE;
	}
	return FALSE;
}
#endif

static void usage(FILE *out)
{
	fprintf(out,
		"usage: gmtp-relayd [-c file] [--listen host:port] "
		"[--metrics host:port]\n"
		"                   [--gateway 100[,254]] [--log-level LEVEL]\n"
		"                   [--version] [--help]\n");
}

static int parse_hp(const char *in, char *host, size_t cap, uint16_t *port)
{
	char buf[RELAYD_HOST_LEN];
	{
		char *colon;

		if (!in || !host || !port)
			return GMTP_EINVAL;
		if (in[0] == '[') {
			const char *rb = strchr(in, ']');

			if (!rb || rb[1] != ':')
				return GMTP_EINVAL;
			if ((size_t)(rb - (in + 1)) >= cap)
				return GMTP_EINVAL;
			memcpy(host, in + 1, (size_t)(rb - (in + 1)));
			host[rb - (in + 1)] = 0;
			*port = (uint16_t)strtoul(rb + 2, 0, 10);
			return GMTP_OK;
		}
		snprintf(buf, sizeof(buf), "%s", in);
		colon = strrchr(buf, ':');
		if (!colon)
			return GMTP_EINVAL;
		*colon = 0;
		snprintf(host, cap, "%s", buf);
		*port = (uint16_t)strtoul(colon + 1, 0, 10);
		return GMTP_OK;
	}
}

int main(int argc, char **argv)
{
	struct relayd_config cfg;
	struct relayd *r;
	const char *cfgfile = 0;
	int i, rc;

	relayd_config_default(&cfg);
	for (i = 1; i < argc; i++) {
		if (strcmp(argv[i], "-h") == 0 ||
		    strcmp(argv[i], "--help") == 0) {
			usage(stdout);
			return 0;
		}
		if (strcmp(argv[i], "--version") == 0) {
			printf("gmtp-relayd %s\n", RELAYD_VERSION_STRING);
			return 0;
		}
		if ((strcmp(argv[i], "-c") == 0 ||
		     strcmp(argv[i], "--config") == 0) &&
		    i + 1 < argc) {
			cfgfile = argv[++i];
		} else if (strcmp(argv[i], "--listen") == 0 && i + 1 < argc) {
			if (parse_hp(argv[++i], cfg.listen_host,
				     sizeof(cfg.listen_host),
				     &cfg.listen_port) != GMTP_OK) {
				usage(stderr);
				return 2;
			}
		} else if (strcmp(argv[i], "--metrics") == 0 && i + 1 < argc) {
			if (parse_hp(argv[++i], cfg.metrics_host,
				     sizeof(cfg.metrics_host),
				     &cfg.metrics_port) != GMTP_OK) {
				usage(stderr);
				return 2;
			}
		} else if (strcmp(argv[i], "--gateway") == 0 && i + 1 < argc) {
			const char *v = argv[++i];

			if (strstr(v, "254"))
				cfg.gateway_experimental = 1;
			if (strstr(v, "100") || strcmp(v, "on") == 0)
				cfg.gateway_iana = 1;
		} else if (strcmp(argv[i], "--log-level") == 0 &&
			   i + 1 < argc) {
			const char *v = argv[++i];

			if (strcmp(v, "debug") == 0)
				cfg.log_level = RELAYD_LOG_DEBUG;
			else if (strcmp(v, "info") == 0)
				cfg.log_level = RELAYD_LOG_INFO;
			else if (strcmp(v, "warn") == 0)
				cfg.log_level = RELAYD_LOG_WARN;
			else if (strcmp(v, "error") == 0)
				cfg.log_level = RELAYD_LOG_ERROR;
		} else {
			usage(stderr);
			return 2;
		}
	}
	if (cfgfile) {
		struct relayd_config file_cfg;

		rc = relayd_config_load(&file_cfg, cfgfile);
		if (rc != GMTP_OK) {
			fprintf(stderr, "gmtp-relayd: cannot load %s\n",
				cfgfile);
			return 1;
		}
		/* CLI overrides: re-parse after the file by restarting. */
		cfg = file_cfg;
		for (i = 1; i < argc; i++) {
			if ((strcmp(argv[i], "-c") == 0 ||
			     strcmp(argv[i], "--config") == 0) &&
			    i + 1 < argc) {
				i++;
			} else if (strcmp(argv[i], "--listen") == 0 &&
				   i + 1 < argc) {
				(void)parse_hp(argv[++i], cfg.listen_host,
					       sizeof(cfg.listen_host),
					       &cfg.listen_port);
			} else if (strcmp(argv[i], "--metrics") == 0 &&
				   i + 1 < argc) {
				(void)parse_hp(argv[++i], cfg.metrics_host,
					       sizeof(cfg.metrics_host),
					       &cfg.metrics_port);
			} else if (strcmp(argv[i], "--gateway") == 0 &&
				   i + 1 < argc) {
				const char *v = argv[++i];

				if (strstr(v, "254"))
					cfg.gateway_experimental = 1;
				if (strstr(v, "100") || strcmp(v, "on") == 0)
					cfg.gateway_iana = 1;
			} else if (strcmp(argv[i], "--log-level") == 0 &&
				   i + 1 < argc) {
				i++;
			}
		}
	}
	r = relayd_new(&cfg);
	if (!r) {
		fprintf(stderr, "gmtp-relayd: cannot allocate daemon\n");
		return 1;
	}
	g_daemon = r;
#ifndef _WIN32
	signal(SIGINT, on_signal);
	signal(SIGTERM, on_signal);
#else
	SetConsoleCtrlHandler(on_console, TRUE);
#endif
	rc = relayd_run(r);
	g_daemon = 0;
	relayd_free(r);
	return rc == GMTP_OK ? 0 : 1;
}
