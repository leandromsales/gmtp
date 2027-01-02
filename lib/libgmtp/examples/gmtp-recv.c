/* SPDX-License-Identifier: GPL-2.0-only OR Apache-2.0 */
/*
 * gmtp-recv - accept one GMTP-over-UDP Profile 1 client and print the
 * first payload to stdout.
 *
 *   gmtp-recv [host] <port>
 *
 * host defaults to "*" (dual-stack any). Use 127.0.0.1 or ::1 to restrict
 * the bind. port 0 asks the OS for an ephemeral port, which is then
 * printed to stderr so a peer can connect.
 */
#include "gmtp/libgmtp.h"

#include <stdio.h>
#include <string.h>

int main(int argc, char **argv)
{
	gmtp_socket *s, *c;
	const char *host = "*";
	unsigned port = 0;
	char buf[2048];
	int rc, n;
	struct gmtp_lib_endpoint ep;

	if (argc < 2) {
		fprintf(stderr, "usage: gmtp-recv [host] <port>\n");
		return 2;
	}
	if (argc == 2)
		sscanf(argv[1], "%u", &port);
	else {
		host = argv[1];
		sscanf(argv[2], "%u", &port);
	}
	if (port > 65535u) {
		fprintf(stderr, "gmtp-recv: invalid port\n");
		return 2;
	}

	if (gmtp_lib_init() != GMTP_OK) {
		fprintf(stderr, "gmtp-recv: library init failed\n");
		return 1;
	}
	s = gmtp_socket_new(0);
	if (!s) {
		gmtp_lib_shutdown();
		return 1;
	}
	rc = gmtp_bind(s, host, (uint16_t)port);
	if (rc != GMTP_OK) {
		fprintf(stderr, "gmtp-recv: bind: %s\n", gmtp_lib_strerror(rc));
		gmtp_socket_free(s);
		gmtp_lib_shutdown();
		return 1;
	}
	(void)gmtp_getsockname(s, &ep);
	fprintf(stderr, "gmtp-recv: listening on UDP port %u\n",
		(unsigned)ep.port);
	rc = gmtp_listen(s, 1);
	if (rc != GMTP_OK) {
		fprintf(stderr, "gmtp-recv: listen: %s\n", gmtp_lib_strerror(rc));
		gmtp_socket_free(s);
		gmtp_lib_shutdown();
		return 1;
	}
	(void)gmtp_set_recv_timeout(s, 30000);
	c = gmtp_accept(s);
	if (!c) {
		fprintf(stderr, "gmtp-recv: accept failed or timed out\n");
		gmtp_socket_free(s);
		gmtp_lib_shutdown();
		return 1;
	}
	(void)gmtp_set_recv_timeout(c, 30000);
	n = gmtp_recv(c, buf, sizeof(buf) - 1);
	if (n < 0) {
		fprintf(stderr, "gmtp-recv: recv: %s\n", gmtp_lib_strerror(n));
		gmtp_socket_free(c);
		gmtp_socket_free(s);
		gmtp_lib_shutdown();
		return 1;
	}
	fwrite(buf, 1, (size_t)n, stdout);
	if (n == 0 || buf[n - 1] != '\n')
		fputc('\n', stdout);
	gmtp_socket_free(c);
	gmtp_socket_free(s);
	gmtp_lib_shutdown();
	return 0;
}
