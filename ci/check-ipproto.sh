#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# check-ipproto.sh: guard for issue #59 (IANA IP protocol 100 for GMTP).
#
# Fails when the experimental protocol number 254 appears in active code or
# docs outside the files that define the compatibility option, or when
# kernel sources under gmtp/ use IPPROTO_GMTP instead of GMTP_IPPROTO.
# Historical sources (2015-2016 patches, old kernel trees, the dissertation,
# the 2014 site, the OpenWrt LuCI snapshot) are not checked.
set -euo pipefail
cd "$(git rev-parse --show-toplevel)"

# Files allowed to mention 254: they define or document the compat option.
ALLOW='^(docs/iana/.*|app/include/gmtp\.h|app/ns-3-dce/gmtp/(gmtp\.h|media-common\.h|dce-gmtp-exp\.h)|app/python/gmtp\.py|gmtp/common/net/gmtp/Kconfig|linux/patches/[^/]+/include/(linux|uapi/linux)/gmtp\.h|docs/iana-protocol-100\.md|ci/check-ipproto\.sh|ci/kernel-build\.sh|ci/kernel/ipproto-254\.fragment|\.github/workflows/(ci|nightly)\.yml|docs/ci\.md|tests/.*)$'

# Tokens that mark a line as describing the compat option.
COMPAT='GMTP_IPPROTO_EXPERIMENTAL|GMTP_IPPROTO_COMPAT_254|GMTP_IPPROTO=254'

HISTORICAL=(':!docs/master-wendell' ':!docs/related' ':!docs/related-work-ccn'
	':!docs/drafts' ':!patches' ':!linux/host/old' ':!linux/ns3/old'
	':!app/openwrt' ':!site' ':!app/vm-wendell')

fail=0
while IFS= read -r hit; do
	file=${hit%%:*}
	[[ $file =~ $ALLOW ]] && continue
	# A line that names the compat option itself is fine.
	[[ $hit =~ $COMPAT ]] && continue
	echo "hard-coded 254 outside the compat option: $hit"
	fail=1
done < <(git grep -nIwE '254' -- . "${HISTORICAL[@]}" || true)

# Kernel code must use GMTP_IPPROTO (honours CONFIG_GMTP_IPPROTO_EXPERIMENTAL).
while IFS= read -r hit; do
	echo "kernel code must use GMTP_IPPROTO, not IPPROTO_GMTP: $hit"
	fail=1
done < <(git grep -nIw 'IPPROTO_GMTP' -- 'gmtp/*.c' 'gmtp/*.h' || true)

# The registration patches must give IPPROTO_GMTP the IANA value.
for d in linux/patches/*/registration.diff; do
	grep -qE '^\+  IPPROTO_GMTP = 100,' "$d" || {
		echo "$d: IPPROTO_GMTP is not 100"; fail=1; }
done

if [[ $fail -ne 0 ]]; then
	echo "check-ipproto: FAILED (see docs/iana-protocol-100.md)"
	exit 1
fi
echo "check-ipproto: OK (IANA protocol 100 default, 254 only in the compat option)"
