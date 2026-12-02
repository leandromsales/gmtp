// SPDX-License-Identifier: GPL-2.0-or-later
/*
 *  net/gmtp/minisocks.c
 *
 *  Socket Options for the GMTP protocol
 *  Wendell Silva Soares <wendell@ic.ufal.br>
 */
#include <linux/gmtp.h>

#include <uapi/linux/gmtp.h>

#include <linux/sockptr.h>

#include "gmtp.h"

static int gmtp_setsockopt_flowname(struct gmtp_sock *gp, sockptr_t optval,
		unsigned int optlen)
{
	gmtp_print_function();

	if (optlen > GMTP_FLOWNAME_LEN)
		return -ENOBUFS;

	/*
	 * Bounce through the stack: the GMTP slab cache has no usercopy
	 * whitelist, so copying straight into gp->flowname trips
	 * CONFIG_HARDENED_USERCOPY (BUG at mm/usercopy.c).
	 */
	{
		__u8 buf[GMTP_FLOWNAME_LEN];

		if (copy_from_sockptr(buf, optval, optlen))
			return -EFAULT;
		memcpy(gp->flowname, buf, optlen);
	}
	return 0;
}


static int gmtp_ccid_registered(__u8 ccid)
{
	/* Only CCID-0 is built in #138; CCIDs 1-4 arrive in #139-#142. */
	return ccid == 0;
}

static int gmtp_ccid_allowed(__u8 ccid)
{
	char buf[64];
	char *p, *tok;
	unsigned long v;
	char *end;

	if (ccid == 0)
		return 1;
	memcpy(buf, sysctl_gmtp_cc_allowed, sizeof(buf));
	buf[sizeof(buf) - 1] = 0;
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
		end = NULL;
		v = simple_strtoul(tok, &end, 10);
		if (end && end != tok && *end == 0 && v == ccid)
			return 1;
	}
	return 0;
}

static int gmtp_pref_valid(const __u8 *pref, unsigned int n)
{
	unsigned int i, j;

	if (n < 1 || n > 8)
		return 0;
	for (i = 0; i < n; i++) {
		if (pref[i] == 255)
			return 0;
		for (j = i + 1; j < n; j++)
			if (pref[i] == pref[j])
				return 0;
	}
	return 1;
}

static int gmtp_apply_pref(struct gmtp_sock *gp, const __u8 *pref, unsigned int n)
{
	__u8 tmp[9];
	unsigned int i, has0 = 0;

	if (!gmtp_pref_valid(pref, n))
		return -EINVAL;
	for (i = 0; i < n; i++) {
		if (!gmtp_ccid_registered(pref[i]))
			return -ENOENT;
		if (!gmtp_ccid_allowed(pref[i]))
			return -EPERM;
		if (pref[i] == 0)
			has0 = 1;
	}
	memcpy(tmp, pref, n);
	if (!gp->cc_strict && !has0) {
		if (n >= 8)
			return -EINVAL;
		tmp[n++] = 0;
	}
	memcpy(gp->ccid_pref, tmp, n);
	gp->n_ccid_pref = n;
	gp->ccid = tmp[0];
	return 0;
}

static int gmtp_cc_locked(const struct sock *sk)
{
	return sk->sk_state != GMTP_CLOSED;
}

static int do_gmtp_setsockopt(struct sock *sk, int level, int optname,
		sockptr_t optval, unsigned int optlen)
{
	struct gmtp_sock *gp = gmtp_sk(sk);
	int val, err = 0;

	gmtp_print_function();
	gmtp_print_debug("Set optname: %d | optlen: %u (MAX: %u)", optname, optlen, GMTP_FLOWNAME_LEN);

	if (optname == GMTP_SOCKOPT_CCID ||
	    optname == GMTP_SOCKOPT_CCID_PREF_LIST ||
	    optname == GMTP_SOCKOPT_CC_PARAMS ||
	    optname == GMTP_SOCKOPT_CC_INFO) {
		__u8 pref[8];
		int err2 = 0;

		lock_sock(sk);
		if (optname == GMTP_SOCKOPT_CC_INFO) {
			err2 = -ENOPROTOOPT;
			goto cc_out;
		}
		if (gmtp_cc_locked(sk)) {
			err2 = -EISCONN;
			goto cc_out;
		}
		if (optname == GMTP_SOCKOPT_CCID) {
			int ccid;

			if (optlen < sizeof(int)) {
				err2 = -EINVAL;
				goto cc_out;
			}
			if (copy_from_sockptr(&ccid, optval, sizeof(ccid))) {
				err2 = -EFAULT;
				goto cc_out;
			}
			if (ccid < 0 || ccid > 0xFE) {
				err2 = -EINVAL;
				goto cc_out;
			}
			pref[0] = (__u8)ccid;
			err2 = gmtp_apply_pref(gp, pref, 1);
		} else if (optname == GMTP_SOCKOPT_CCID_PREF_LIST) {
			if (optlen < 1 || optlen > 8) {
				err2 = -EINVAL;
				goto cc_out;
			}
			if (copy_from_sockptr(pref, optval, optlen)) {
				err2 = -EFAULT;
				goto cc_out;
			}
			err2 = gmtp_apply_pref(gp, pref, optlen);
		} else { /* CC_PARAMS */
			struct gmtp_cc_params_user u;
			unsigned int i;

			if (optlen < sizeof(u)) {
				err2 = -EINVAL;
				goto cc_out;
			}
			if (copy_from_sockptr(&u, optval, sizeof(u))) {
				err2 = -EFAULT;
				goto cc_out;
			}
			if (u.struct_size < sizeof(u)) {
				err2 = -EINVAL;
				goto cc_out;
			}
			for (i = 0; i < 5; i++) {
				if (u.reserved[i]) {
					err2 = -EINVAL;
					goto cc_out;
				}
			}
			if (u.ecn > 2 || u.ucc_mode > 1) {
				err2 = -EINVAL;
				goto cc_out;
			}
			gp->cc_params = u;
			gp->cc_strict = !!(u.flags & GMTP_CC_PREF_STRICT);
			err2 = 0;
		}
cc_out:
		release_sock(sk);
		if (err2)
			pr_warn("gmtp_setsockopt error: %d\n", err2);
		return err2;
	}

	if (optlen < (int)sizeof(int))
		return -EINVAL;

	if (copy_from_sockptr(&val, optval, sizeof(val)))
		return -EFAULT;

	lock_sock(sk);
	switch(optname) {
	case GMTP_SOCKOPT_FLOWNAME:
		gmtp_pr_debug("GMTP_SOCKOPT_FLOWNAME");
		err = gmtp_setsockopt_flowname(gp, optval, optlen);
		break;
	case GMTP_SOCKOPT_MEDIA_RATE:
		gmtp_pr_debug("GMTP_SOCKOPT_MEDIA_RATE");
		if(val > 0)
			gp->tx_media_rate = (unsigned long)val;
		else
			err = -EINVAL;
		break;
	case GMTP_SOCKOPT_MAX_TX_RATE:
		gmtp_pr_debug("GMTP_SOCKOPT_MAX_TX_RATE");
		if(val > 0) {
			gp->tx_max_rate = (unsigned long)val;
			gp->tx_ucc_rate = gp->tx_max_rate;
		} else
			err = -EINVAL;
		break;
	case GMTP_SOCKOPT_UCC_TYPE:
		gmtp_pr_debug("GMTP_SOCKOPT_UCC_TYPE");
		if(val > 0)
			gp->tx_ucc_type = (enum gmtp_ucc_type)val;
		else
			err = -EINVAL;
		break;

	case GMTP_SOCKOPT_SERVER_TIMEWAIT:
		gmtp_pr_debug("GMTP_SOCKOPT_SERVER_TIMEWAIT");
		if(gp->role != GMTP_ROLE_SERVER)
			err = -EOPNOTSUPP;
		else
			gp->server_timewait = (val != 0)? 1 : 0;
		break;
	case GMTP_SOCKOPT_ROLE_RELAY:
		gmtp_pr_debug("GMTP_SOCKOPT_ROLE_RELAY");
		if(val != 0 && gp->role == GMTP_ROLE_UNDEFINED)
			gp->role = GMTP_ROLE_RELAY;
		else if(val == 0 && gp->role == GMTP_ROLE_RELAY)
			gp->role = GMTP_ROLE_UNDEFINED;
		else
			err = -EOPNOTSUPP;
		break;
	case GMTP_SOCKOPT_RELAY_ENABLED:
		gmtp_pr_debug("GMTP_SOCKOPT_RELAY_ENABLED");
		if(gp->role != GMTP_ROLE_RELAY)
			err = -EOPNOTSUPP;
		else
			gmtp_info->relay_enabled = (val != 0) ? 1 : 0;
		break;
	default:
		err = -ENOPROTOOPT;
		break;
	}
	release_sock(sk);

	if(err != 0)
		pr_warn("gmtp_setsockopt error: %d\n", err);

	return err;
}

int gmtp_setsockopt(struct sock *sk, int level, int optname,
		sockptr_t optval, unsigned int optlen)
{
	int ret;

	gmtp_print_function();

	if (level == SOL_GMTP)
		ret = do_gmtp_setsockopt(sk, level, optname, optval, optlen);
	else
		ret = inet_csk(sk)->icsk_af_ops->setsockopt(sk, level,
							     optname, optval,
							     optlen);
	return ret;
}
EXPORT_SYMBOL_GPL(gmtp_setsockopt);

static int gmtp_getsockopt_flowname(struct gmtp_sock *gp, char __user *optval,
		int __user *optlen)
{
	int len;

	if (get_user(len, optlen))
		return -EFAULT;
	if (len <= 0)
		return -EINVAL;
	if (len > GMTP_FLOWNAME_LEN)
		len = GMTP_FLOWNAME_LEN;
	{
		__u8 buf[GMTP_FLOWNAME_LEN];

		/* Stack bounce: see gmtp_setsockopt_flowname() */
		memcpy(buf, gp->flowname, len);
		if (put_user(len, optlen) || copy_to_user(optval, buf, len))
			return -EFAULT;
	}

	return 0;
}

static int do_gmtp_getsockopt(struct sock *sk, int level, int optname,
		    char __user *optval, int __user *optlen)
{
	struct gmtp_sock *gp;
	int val, len;

	gmtp_print_function();

	if (get_user(len, optlen))
		return -EFAULT;

	if (optname != GMTP_SOCKOPT_CCID_PREF_LIST &&
	    optname != GMTP_SOCKOPT_CC_PARAMS &&
	    optname != GMTP_SOCKOPT_CC_INFO &&
	    len < (int)sizeof(int))
		return -EINVAL;

	gp = gmtp_sk(sk);
	gmtp_print_debug("Get optname: %d | optlen: %d", optname, len);

	switch (optname) {
	case GMTP_SOCKOPT_FLOWNAME:
		return gmtp_getsockopt_flowname(gp, optval, optlen);
	case GMTP_SOCKOPT_MEDIA_RATE:
		val = (int)gp->tx_media_rate;
		break;
	case GMTP_SOCKOPT_MAX_TX_RATE:
		val = (int) gp->tx_max_rate;
		break;
	case GMTP_SOCKOPT_UCC_TX_RATE:
		val = (int) gp->tx_ucc_rate;
		break;
	case GMTP_SOCKOPT_GET_CUR_MSS:
		val = (int) gp->mss;
		break;
	case GMTP_SOCKOPT_SERVER_TIMEWAIT:
		val = (int) gp->server_timewait;
		break;
	case GMTP_SOCKOPT_ROLE_RELAY:
		val = (gp->role == GMTP_ROLE_RELAY)? 1 : 0;
		break;
	case GMTP_SOCKOPT_RELAY_ENABLED:
		val = gmtp_info->relay_enabled;
		break;
	case GMTP_SOCKOPT_NDP_RCV:
		gmtp_pr_debug("GMTP_SOCKOPT_NDP_RCV");
		val = (int) gp->ndp_count;
		break;
	case GMTP_SOCKOPT_NDP_SENT:
		gmtp_pr_debug("GMTP_SOCKOPT_NDP_SENT");
		val = (int) gp->ndp_sent;
		break;
	case GMTP_SOCKOPT_CCID:
		val = (int)gp->ccid;
		break;
	case GMTP_SOCKOPT_CCID_PREF_LIST: {
		unsigned int n = gp->n_ccid_pref ? gp->n_ccid_pref : 1;
		__u8 tmp[8];

		if (n > 8)
			n = 8;
		if (len < (int)n)
			return -EINVAL;
		memcpy(tmp, gp->ccid_pref, n);
		if (put_user((int)n, optlen) || copy_to_user(optval, tmp, n))
			return -EFAULT;
		return 0;
	}
	case GMTP_SOCKOPT_CC_PARAMS: {
		struct gmtp_cc_params_user u = gp->cc_params;

		if (u.struct_size == 0)
			u.struct_size = sizeof(u);
		if (len < (int)sizeof(u))
			return -EINVAL;
		if (put_user((int)sizeof(u), optlen) ||
		    copy_to_user(optval, &u, sizeof(u)))
			return -EFAULT;
		return 0;
	}
	case GMTP_SOCKOPT_CC_INFO: {
		struct gmtp_cc_info info;

		memset(&info, 0, sizeof(info));
		info.struct_size = sizeof(info);
		info.ccid = gp->ccid;
		info.ecn = gp->cc_params.ecn;
		info.allowed_rate = gp->tx_ucc_rate;
		info.pacing_rate = gp->tx_ucc_rate;
		if (len < (int)sizeof(info))
			return -EINVAL;
		if (put_user((int)sizeof(info), optlen) ||
		    copy_to_user(optval, &info, sizeof(info)))
			return -EFAULT;
		return 0;
	}
	default:
		return -ENOPROTOOPT;
	}

	len = sizeof(val);
	if (put_user(len, optlen) || copy_to_user(optval, &val, len))
		return -EFAULT;

	return 0;
}

int gmtp_getsockopt(struct sock *sk, int level, int optname,
		char __user *optval, int __user *optlen)
{
	gmtp_print_function();
	if (level != SOL_GMTP)
		return inet_csk(sk)->icsk_af_ops->getsockopt(sk, level,
				optname, optval,
				optlen);
	return do_gmtp_getsockopt(sk, level, optname, optval, optlen);
}
EXPORT_SYMBOL_GPL(gmtp_getsockopt);
