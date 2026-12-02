#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
#
# check-core-hygiene.sh - CI guard rules of ADR-0001 (docs/architecture/
# multi-os.md, section 9) for the portable core and the HAL contract.
#
# Usage: tests/ci/check-core-hygiene.sh [repo-root]
# Exit status: 0 when clean, 1 when a rule is broken, 2 when the check
# itself cannot run (bad root, missing tool). Directories that do not
# exist yet (core/ before issue #61) are skipped; a missing
# hal/include/gmtp_hal.h is a failure.
#
# Needs POSIX sh, find, awk, sort and grep -E (no GNU extensions), plus a
# GCC-compatible C compiler (HYGIENE_CC, default: $CC or cc) and nm
# (HYGIENE_NM, default nm) once core/ or transport/ has C files. The
# compile of R8 and the nm checks of R9 run a second time with -m32 when
# the compiler accepts it (HYGIENE_M32=auto, the default; 0 skips, 1 makes
# a compiler without -m32 an error), which exposes 64-bit division helpers
# such as __udivdi3. Paths may contain spaces; they must not contain
# newlines. Self-test: tests/ci/hygiene-selftest.sh (make -C hal
# hygiene-selftest).

set -u
LC_ALL=C
export LC_ALL

HERE=$(cd "$(dirname "$0")" && pwd) || exit 2
ROOT=${1:-$HERE/../..}
if [ ! -d "$ROOT" ]; then
	echo "core-hygiene: ERROR: root '$ROOT' is not a directory" >&2
	exit 2
fi
cd "$ROOT" || exit 2

# Tool probe: the regexes below need POSIX ERE with bracket classes.
if ! printf 'a b\n' | grep -qE '^a[[:space:]](b|c)$'; then
	echo "core-hygiene: ERROR: grep -E lacks POSIX ERE support" >&2
	exit 2
fi

TMP=$(mktemp -d "${TMPDIR:-/tmp}/core-hygiene.XXXXXX") || exit 2
trap 'rm -rf "$TMP"' EXIT HUP INT TERM

fail=0
: > "$TMP/seen"
report() { # rule text; a message is printed once
	_m="core-hygiene: $1: $2"
	if grep -qxF -- "$_m" "$TMP/seen"; then
		return
	fi
	printf '%s\n' "$_m" >> "$TMP/seen"
	printf '%s\n' "$_m"
	fail=1
}

# list dir... -> newline-separated C files, sorted, appended to stdout
c_files() {
	for d in "$@"; do
		[ -d "$d" ] && find "$d" -type f \( -name '*.c' -o -name '*.h' \)
	done | sort
}

c_files core transport > "$TMP/portable"   # core/ + OS-free transport/
c_files hal > "$TMP/hal"
c_files hal/include > "$TMP/hal_hdrs"
grep '\.h$' "$TMP/portable" "$TMP/hal" 2>/dev/null | sed 's/^[^:]*://' \
	| sort -u > "$TMP/headers"

# strip FILE MODE: blank comments (MODE=c), or comments and string/char
# literals (MODE=cs), keeping line numbers. MODE=csf also hides the names
# of function-pointer declarators, "(*free)" in an ops table.
strip() {
	if [ "$2" = csf ]; then
		strip "$1" cs | sed 's/(\*[[:space:]]*[A-Za-z_][A-Za-z_0-9]*[[:space:]]*)/(*_)/g'
		return
	fi
	awk -v strs="$2" '
	BEGIN { st = 0 }
	{
		line = $0; out = ""; n = length(line); i = 1
		while (i <= n) {
			c = substr(line, i, 1); d = substr(line, i + 1, 1)
			if (st == 0) {
				if (c == "/" && d == "*") { st = 1; out = out "  "; i += 2; continue }
				if (c == "/" && d == "/") break
				if (strs == "cs" && c == "\"") { st = 2; out = out c; i++; continue }
				if (strs == "cs" && c == "\047") { st = 3; out = out c; i++; continue }
				out = out c; i++; continue
			}
			if (st == 1) {
				if (c == "*" && d == "/") { st = 0; out = out "  "; i += 2; continue }
				out = out " "; i++; continue
			}
			if (c == "\\") { out = out "  "; i += 2; continue }
			if ((st == 2 && c == "\"") || (st == 3 && c == "\047")) {
				st = 0; out = out c; i++; continue
			}
			out = out " "; i++
		}
		if (st >= 2) st = 0
		print out
	}' "$1"
}

# scan RULE MODE REGEX FILE: report each matching line of the stripped file
scan() {
	strip "$4" "$2" | grep -nE "$3" | while IFS= read -r hit; do
		printf '%s: %s\n' "$4" "$hit"
	done > "$TMP/hits"
	if [ -s "$TMP/hits" ]; then
		while IFS= read -r h; do report "$1" "$h"; done < "$TMP/hits"
	fi
}

B='(^|[^A-Za-z_0-9])'   # identifier boundaries without GNU \b
E='([^A-Za-z_0-9]|$)'
INC='^[[:space:]]*#[[:space:]]*include'
INCN='^[0-9]+:[[:space:]]*#[[:space:]]*include'   # after grep -n

LIBC='(assert|complex|ctype|errno|fenv|float|inttypes|iso646|limits|locale|math|setjmp|signal|stdalign|stdarg|stdatomic|stdbool|stddef|stdint|stdio|stdlib|stdnoreturn|string|tgmath|threads|time|uchar|wchar|wctype|unistd|pthread|windows|winsock2)\.h'

# R3 ignores member names (after "." or "->"): ops->free() is fine.
BM='(^|[^A-Za-z_0-9.>])'
FORBIDDEN="$BM(sk_buff|skb_[a-z_0-9]+|alloc_skb|sock|lock_sock|release_sock|bh_lock_sock|bh_unlock_sock|local_bh_disable|local_bh_enable|spinlock_t|spin_lock[a-z_]*|spin_unlock[a-z_]*|rwlock_t|rcu_[a-z_]+|jiffies|HZ|GFP_[A-Z]+|kmalloc|kzalloc|kcalloc|kfree|kmem_cache[a-z_]*|vmalloc|printk|pr_[a-z_]+|nf_[a-z_]+|NF_[A-Z_]+|ktime_[a-z_]+|timer_list|mod_timer|timer_setup|get_random_[a-z_0-9]+|prandom_[a-z_0-9]+|malloc|calloc|realloc|free|printf|fprintf|sprintf|snprintf|memcpy|memmove|memset|memcmp|strlen|strcpy|strncpy|strcmp|strncmp|errno|sockaddr[a-z_0-9]*|__be(16|32|64)|__le(16|32|64)|__u(8|16|32|64)|u(8|16|32|64)|s(8|16|32|64)|EXPORT_SYMBOL[A-Z_]*|MODULE_[A-Z_]+|float|double|_Atomic|setjmp|longjmp)$E"

PROTO_NUM='\(?[[:space:]]*(100|254|0[xX]0*(64|[fF][eE]))[uUlL]*[[:space:]]*\)?'
PROTO_ID='[A-Za-z_0-9]*([Pp][Rr][Oo][Tt][Oo])[A-Za-z_0-9]*'

# ---------------------------------------------------------------- rules
while IFS= read -r f; do
	case $f in
	core/*) own='(os|lib|relayd|gst|transport)/' ;;
	*)      own='(os|lib|relayd|gst)/' ;;        # transport/ may self-include
	esac
	# R1: no system, OS or out-of-tree includes in portable code.
	scan R1-include-angle c "${INC}[[:space:]]*<" "$f"
	scan R1-include-next c '^[[:space:]]*#[[:space:]]*include_next' "$f"
	scan R1-include-macro c "${INC}[[:space:]]+[A-Za-z_]" "$f"
	scan R1-include-abs c "${INC}[[:space:]]*\"/" "$f"
	scan R1-include-os c "${INC}[[:space:]]*\"(\\.\\./)*$own" "$f"
	scan R1-include-osdir c "${INC}[[:space:]]*\"([^\"]*/)?(linux|sys|asm|asm-generic|uapi|net|netinet|arpa|machine)/" "$f"
	scan R1-include-libc c "${INC}[[:space:]]*\"([^\"]*/)?$LIBC\"" "$f"
	# Quoted includes: no ".." component, and the file the compiler finds
	# (the includer's directory, then core/include, hal/include, the repo
	# root, tests/ci) must lie in the includer's own tree: core/ files in
	# core/ or hal/include; transport/ files in transport/, core/include
	# or hal/include.
	strip "$f" c | sed -n 's/^[[:space:]]*#[[:space:]]*include[[:space:]]*"\([^"]*\)".*/\1/p' > "$TMP/incs"
	while IFS= read -r inc; do
		if printf '%s\n' "$inc" | grep -qE '(^|/)\.\.(/|$)'; then
			report R1-include-dotdot "$f: include \"$inc\" has a .. component"
			continue
		fi
		res=
		for cand in "$(dirname "$f")/$inc" "core/include/$inc" \
			    "hal/include/$inc" "./$inc" "$HERE/$inc"; do
			if [ -f "$cand" ]; then res=$cand; break; fi
		done
		[ -n "$res" ] || continue         # R8 reports a missing file
		res=${res#./}
		case $f in
		core/*)  okre='^(core/|hal/include/)' ;;
		*)       okre='^(transport/|core/include/|hal/include/)' ;;
		esac
		printf '%s\n' "$res" | grep -qE "$okre" ||
			report R1-include-tree "$f: include \"$inc\" resolves to $res, outside the allowed trees"
	done < "$TMP/incs"
	# R3: no OS, kernel or libc identifiers (comments and strings ignored).
	scan R3-forbidden-identifier csf "$FORBIDDEN" "$f"
	# R4: no bitfields, no packed layouts (wire formats use explicit
	# shifts and byte copies, issue #24).
	strip "$f" cs | grep -nE '(^|[{;])[[:space:]]*[A-Za-z_][A-Za-z_0-9]*([[:space:]*]+[A-Za-z_][A-Za-z_0-9]*)+[[:space:]]*:[[:space:]]*[A-Za-z_0-9(][A-Za-z_0-9()+*/ -]*[[:space:]]*[;,]' \
		| grep -vE '^[0-9]+:([^;{]*[;{])?[[:space:]]*(case|default)([^A-Za-z_0-9]|$)' > "$TMP/bf" || true
	while IFS= read -r h; do report R4-bitfield "$f: $h"; done < "$TMP/bf"
	scan R4-packed cs '__packed|__attribute__[[:space:]]*\(\([[:space:]]*_*packed|#[[:space:]]*pragma[[:space:]]+pack' "$f"
	# R7: the IP protocol number lives only in core/include/gmtp/proto.h.
	if [ "$f" != core/include/gmtp/proto.h ]; then
		scan R7-proto-literal c "(#[[:space:]]*define[[:space:]]+${PROTO_ID}[[:space:]]+$PROTO_NUM$E)|($B${PROTO_ID}[[:space:]]*(=|==|!=)[[:space:]]*$PROTO_NUM$E)|(${B}IPPROTO[A-Z_0-9]*[[:space:]]*\\(?[[:space:]]*(100|254)$E)" "$f"
	fi
done < "$TMP/portable"

# R2: the HAL header exists and includes only the environment headers of
# ADR section 6.1.
if [ ! -f hal/include/gmtp_hal.h ]; then
	report R2-hal-missing "hal/include/gmtp_hal.h: not found"
fi
while IFS= read -r f; do
	strip "$f" c | grep -nE "$INC|^[[:space:]]*#[[:space:]]*include_next" \
		| grep -vE "${INCN}[[:space:]]*<(stdbool|stddef|stdint|string)\\.h>|${INCN}[[:space:]]*<linux/(types|stddef|string)\\.h>|${INCN}[[:space:]]+GMTP_HAL_ENV_HEADER[[:space:]]*$" \
		> "$TMP/r2" || true
	while IFS= read -r h; do report R2-hal-include "$f: $h"; done < "$TMP/r2"
done < "$TMP/hal_hdrs"

# R5: every C file under core/, transport/ and hal/ starts with SPDX.
cat "$TMP/portable" "$TMP/hal" | while IFS= read -r f; do
	head -n 2 "$f" | grep -q 'SPDX-License-Identifier:' ||
		printf '%s\n' "$f"
done > "$TMP/r5"
while IFS= read -r f; do
	report R5-spdx "$f: missing SPDX-License-Identifier in the first two lines"
done < "$TMP/r5"

# R6: header guards are GMTP_*_H and the #define matches the #ifndef.
while IFS= read -r f; do
	g=$(awk '
		/^[[:space:]]*#[[:space:]]*ifndef[[:space:]]/ && !n { n = $2; next }
		/^[[:space:]]*#[[:space:]]*define[[:space:]]/ && n && !d { d = $2 }
		/^[[:space:]]*#[[:space:]]*(if|ifdef|include|define)/ && !n { bad = 1 }
		END { if (bad || !n || n != d) print "x"; else print n }' "$f")
	case $g in
	GMTP_*_H) printf '%s\n' "$g" | grep -qE '^GMTP_[A-Z0-9_]+_H$' ||
		report R6-guard "$f: header guard must be #ifndef/#define GMTP_<NAME>_H" ;;
	*) report R6-guard "$f: header guard must be #ifndef/#define GMTP_<NAME>_H" ;;
	esac
done < "$TMP/headers"

# R8: every portable file compiles freestanding, without any system
# header (-nostdinc), against the HAL and the CI environment stub; -Wvla
# rejects variable-length arrays. R9: objects only define gmtp_* symbols,
# define no writable data (nm types b B d D c C s S g G: no global or
# static mutable state; const tables are r or R), and only need gmtp_hal_*
# symbols, symbols defined by other portable objects, and the four
# functions GCC requires from a freestanding environment (memcpy, memmove,
# memset, memcmp). A second pass with -m32 turns 64-bit divisions and other
# compiler-runtime calls into undefined symbols (__udivdi3, ...).
# What no rule here checks is listed in ADR section 9 ("manual review").
M32=n/a
if [ -s "$TMP/portable" ]; then
	CCX=${HYGIENE_CC:-${CC:-cc}}
	NMX=${HYGIENE_NM:-nm}
	command -v "$CCX" >/dev/null 2>&1 ||
		{ echo "core-hygiene: ERROR: compiler '$CCX' not found" >&2; exit 2; }
	command -v "$NMX" >/dev/null 2>&1 ||
		{ echo "core-hygiene: ERROR: nm '$NMX' not found" >&2; exit 2; }
	BASEFLAGS="-std=c11 -ffreestanding -nostdinc -fno-stack-protector -fno-pic -fno-pie"
	M32=no
	case ${HYGIENE_M32:-auto} in
	0) ;;
	1|auto)
		# shellcheck disable=SC2086
		if "$CCX" $BASEFLAGS -m32 -c -x c /dev/null -o "$TMP/m32probe.o" >/dev/null 2>&1; then
			M32=yes
		elif [ "${HYGIENE_M32:-auto}" = 1 ]; then
			echo "core-hygiene: ERROR: '$CCX' does not accept -m32" >&2
			exit 2
		fi ;;
	*) echo "core-hygiene: ERROR: HYGIENE_M32 must be auto, 0 or 1" >&2; exit 2 ;;
	esac
	: > "$TMP/r8failed"
	: > "$TMP/defined"
	for variant in native m32; do
		if [ "$variant" = m32 ]; then
			[ "$M32" = yes ] || continue
			vflag=-m32
		else
			vflag=
		fi
		mkdir "$TMP/obj-$variant"
		i=0
		: > "$TMP/objs-$variant"
		while IFS= read -r f; do
			i=$((i + 1))
			if [ "$variant" = m32 ] && grep -qxF -- "$f" "$TMP/r8failed"; then
				continue          # already reported natively
			fi
			# shellcheck disable=SC2086
			set -- $BASEFLAGS $vflag -Wall -Wextra -Wvla -Werror -pedantic \
				-I core/include -I hal/include -I . -I "$HERE" \
				-DGMTP_HAL_ENV_HEADER='"env_stub.h"'
			case $f in
			*.h)	# a header may hold only macros: add one declaration
				printf '#include "%s"\ntypedef int gmtp_hygiene_tu_;\n' \
					"$PWD/$f" > "$TMP/tu.c"
				"$CCX" "$@" -fsyntax-only "$TMP/tu.c" > "$TMP/cc.log" 2>&1 ;;
			*)   "$CCX" "$@" -c "$f" -o "$TMP/obj-$variant/$i.o" > "$TMP/cc.log" 2>&1 &&
				printf '%s\t%s\n' "$TMP/obj-$variant/$i.o" "$f" >> "$TMP/objs-$variant" ;;
			esac || {
				printf '%s\n' "$f" >> "$TMP/r8failed"
				report R8-freestanding-compile "$f: does not compile with $CCX ${vflag:+$vflag }-std=c11 -ffreestanding -nostdinc -Wvla -Werror -pedantic"
				sed 's/^/    /' "$TMP/cc.log" | head -n 5
			}
		done < "$TMP/portable"
		while IFS="	" read -r o f; do
			"$NMX" -P "$o" | awk '$2 ~ /^[A-TV-Z]$/ { print $1 }' >> "$TMP/defined"
		done < "$TMP/objs-$variant"
	done
	sort -u "$TMP/defined" -o "$TMP/defined"
	for variant in native m32; do
		[ -f "$TMP/objs-$variant" ] || continue
		while IFS="	" read -r o f; do
			"$NMX" -P "$o" | awk '$2 ~ /^[A-TV-Z]$/ { print $1 }' \
				| grep -vE '^gmtp_' > "$TMP/r9d" || true
			while IFS= read -r sym; do
				report R9-symbols "$f: defines $sym (portable symbols are gmtp_*)"
			done < "$TMP/r9d"
			"$NMX" -P "$o" | awk '$2 ~ /^[bBdDcCsSgG]$/ { print $1 }' > "$TMP/r9w"
			while IFS= read -r sym; do
				report R9-data "$f: defines writable data $sym (no global or static mutable state; use const tables)"
			done < "$TMP/r9w"
			"$NMX" -P "$o" | awk '$2 == "U" { print $1 }' \
				| grep -vE '^(gmtp_hal_[A-Za-z_0-9]+|memcpy|memmove|memset|memcmp)$' \
				| grep -vxF -f "$TMP/defined" > "$TMP/r9u" || true
			while IFS= read -r sym; do
				report R9-symbols "$f: needs $sym (allowed: gmtp_hal_*, portable objects, mem*)"
			done < "$TMP/r9u"
		done < "$TMP/objs-$variant"
	done
fi

if [ "$fail" -ne 0 ]; then
	echo "core-hygiene: FAILED (see docs/architecture/multi-os.md section 9)"
	exit 1
fi
nport=$(grep -c . "$TMP/portable")
nhal=$(grep -c . "$TMP/hal")
echo "core-hygiene: OK (core+transport: $nport files, hal: $nhal files, -m32 pass: ${M32:-no})"
