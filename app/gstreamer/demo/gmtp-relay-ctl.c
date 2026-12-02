// SPDX-License-Identifier: AGPL-3.0-only
/*
 * gmtp-relay-ctl on|off: turn GMTP-Inter (the in-kernel relay) on or off
 * on this host. Same calls as app/ns-3-dce/gmtp/gmtp-inter.cc, in C.
 *
 *   cc -O2 -Wall -static -I../../include -o gmtp-relay-ctl gmtp-relay-ctl.c
 *
 * Copyright (C) 2026 Leandro Melo de Sales <leandroal@gmail.com>
 */
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <sys/socket.h>
#include <netinet/in.h>

#include "gmtp.h"

int main(int argc, char **argv)
{
	int one = 1, on, fd;

	if (argc != 2 || (strcmp(argv[1], "on") && strcmp(argv[1], "off"))) {
		fprintf(stderr, "usage: %s on|off\n", argv[0]);
		return 2;
	}
	on = !strcmp(argv[1], "on");
	fd = socket(AF_INET, SOCK_GMTP, gmtp_ipproto());
	if (fd < 0) {
		perror("socket(SOCK_GMTP)");
		return 1;
	}
	if (setsockopt(fd, SOL_GMTP, GMTP_SOCKOPT_ROLE_RELAY, &one,
		       sizeof(one)) < 0 ||
	    setsockopt(fd, SOL_GMTP, GMTP_SOCKOPT_RELAY_ENABLED, &on,
		       sizeof(on)) < 0) {
		perror("setsockopt");
		close(fd);
		return 1;
	}
	printf("GMTP-Inter relay %s\n", on ? "enabled" : "disabled");
	close(fd);
	return 0;
}
