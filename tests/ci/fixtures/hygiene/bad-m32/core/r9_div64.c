/* SPDX-License-Identifier: GPL-2.0-only */
/* R9-symbols with -m32 only: a 64-bit division by a variable calls a
 * compiler-runtime helper (__udivdi3 on x86). Native x86-64 code divides
 * inline, so the self-test runs this fixture only when -m32 works. */
unsigned long long gmtp_fx_div(unsigned long long a, unsigned long long b)
{
	return a / b;
}
