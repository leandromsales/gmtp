/* SPDX-License-Identifier: GPL-2.0-only OR Apache-2.0 */
#ifndef GMTP_LOOP_PRIV_H
#define GMTP_LOOP_PRIV_H

#include "gmtp/libgmtp.h"

int gmtp_loop_register(gmtp_loop *loop, gmtp_socket *s);
int gmtp_loop_unregister(gmtp_loop *loop, gmtp_socket *s);
void gmtp_loop_retain(gmtp_loop *loop);
void gmtp_loop_release(gmtp_loop *loop);

intptr_t gmtp_socket_os_handle(const gmtp_socket *s);
void gmtp_socket_on_readable(gmtp_socket *s);
void gmtp_socket_on_timer(gmtp_socket *s);

#endif
