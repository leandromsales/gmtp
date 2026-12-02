# SPDX-License-Identifier: GPL-2.0-only
"""Floating-point TFRC / TFRC-SP reference (RFC 5348, RFC 4828) for #139."""
from __future__ import annotations
import math

def f(p: float) -> float:
    """RFC 5348 Section 3.1 with b = 1 and t_RTO = 4R."""
    return math.sqrt(2.0 * p / 3.0) + 12.0 * math.sqrt(3.0 * p / 8.0) * p * (1.0 + 32.0 * p * p)

def x_bps(s: float, rtt_us: float, p: float) -> float:
    return s / ((rtt_us / 1_000_000.0) * f(p))

def x_sp(s_nom: float, rtt_us: float, p: float, s_true: float, h: float) -> float:
    return x_bps(s_nom, rtt_us, p) * s_true / (s_true + h)
