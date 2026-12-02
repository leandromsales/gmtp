# Floating-point NADA rate-law reference (RFC 8698 Eqs. 3-7) for CCID-4.
# Times are in seconds; rates are in bytes per second.

GAMMA_MAX = 0.5
QBOUND = 0.050
DELTA = 0.100
DFILT = 0.120
KAPPA = 0.5
ETA = 2.0
TAU = 0.500
PRIO = 1.0
XREF = 0.010


def ramp_up(r_ref, r_recv, rtt):
    gamma = min(GAMMA_MAX, QBOUND / (rtt + DELTA + DFILT))
    return max(r_ref, (1.0 + gamma) * r_recv)


def gradual(r_ref, x_curr, x_prev, rmax, xref=XREF, delta=DELTA):
    if r_ref <= 0.0:
        return 0.0
    x_offset = x_curr - PRIO * xref * rmax / r_ref
    x_diff = x_curr - x_prev
    r_ref = (r_ref
             - KAPPA * (delta / TAU) * (x_offset / TAU) * r_ref
             - KAPPA * ETA * (x_diff / TAU) * r_ref)
    return 0.0 if r_ref < 0.0 else r_ref
