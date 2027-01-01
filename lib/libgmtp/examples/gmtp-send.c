/* SPDX-License-Identifier: GPL-2.0-only OR Apache-2.0 */
/*
 * gmtp-send - send one GMTP-over-UDP Profile 1 message and exit.
 *
 *   gmtp-send <host> <port> [message]
 */
#include "gmtp/libgmtp.h"

#include <stdio.h>
#include <string.h>

int main(int argc, char **argv)
{
	gmtp_socket *s;
	const char *host, *msg;
	unsigned port;
	int rc, major = 0, minor = 0, patch = 0;

	if (argc < 3) {
		fprintf(stderr, "usage: gmtp-send <host> <port> [message]\n");
		return 2;
	}
	host = argv[1];
	port = 0;
	sscanf(argv[2], "%u", &port);
	if (port == 0 || port > 65535u) {
		fprintf(stderr, "gmtp-send: invalid port\n");
		return 2;
	}
	msg = (argc > 3) ? argv[3] : "hello from libgmtp";

	if (gmtp_lib_init() != GMTP_OK) {
		fprintf(stderr, "gmtp-send: library init failed\n");
		return 1;
	}
	gmtp_lib_version(&major, &minor, &patch);
	s = gmtp_socket_new(0);
	if (!s) {
		fprintf(stderr, "gmtp-send: cannot allocate socket\n");
		gmtp_lib_shutdown();
		return 1;
	}
	rc = gmtp_bind(s, 0, 0);
	if (rc != GMTP_OK) {
		fprintf(stderr, "gmtp-send: bind failed: %s\n",
			gmtp_lib_strerror(rc));
		gmtp_socket_free(s);
		gmtp_lib_shutdown();
		return 1;
	}
	(void)gmtp_set_recv_timeout(s, 5000);
	rc = gmtp_connect(s, host, (uint16_t)port);
	if (rc != GMTP_OK) {
		fprintf(stderr, "gmtp-send: connect: %s\n", gmtp_lib_strerror(rc));
		gmtp_socket_free(s);
		gmtp_lib_shutdown();
		return 1;
	}
	rc = gmtp_send(s, msg, strlen(msg));
	if (rc < 0) {
		fprintf(stderr, "gmtp-send: send: %s\n", gmtp_lib_strerror(rc));
		gmtp_socket_free(s);
		gmtp_lib_shutdown();
		return 1;
	}
	fprintf(stderr, "gmtp-send: sent %d bytes with libgmtp %d.%d.%d\n",
		rc, major, minor, patch);
	gmtp_socket_free(s);
	gmtp_lib_shutdown();
	return 0;
}
