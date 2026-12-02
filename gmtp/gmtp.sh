#!/usr/bin/env bash
# Link the tracked GMTP sources into the kernel checkouts, or remove those links.
# Sources keep the kernel-relative paths under gmtp/host and gmtp/ns3.
set -euo pipefail

SCRIPT_DIR=$(cd "$(dirname "$0")" && pwd)
REPO_ROOT=$(cd "$SCRIPT_DIR/.." && pwd)

HOST_SRC="$SCRIPT_DIR/host"
HOST_KERN="$REPO_ROOT/linux/host/linux-net-next-latest"
NS3_SRC="$SCRIPT_DIR/ns3"
NS3_KERN="$REPO_ROOT/linux/ns3/linux-net-next-nuse-latest"

usage() {
	echo "Usage: gmtp.sh --apply | --remove [--host | --ns3]" >&2
	exit 2
}

rel_link() {
	python3 -c 'import os, sys; print(os.path.relpath(sys.argv[1], os.path.dirname(sys.argv[2])))' "$1" "$2"
}

apply_tree() {
	local src_root="$1"
	local kern_root="$2"
	local src rel dest expected actual

	if [[ ! -d "$kern_root" ]]; then
		echo "kernel tree not found: $kern_root" >&2
		exit 1
	fi
	if [[ ! -d "$src_root/net/gmtp" ]]; then
		echo "GMTP sources not found: $src_root/net/gmtp" >&2
		exit 1
	fi

	while IFS= read -r -d '' src; do
		rel="${src#"$src_root"/}"
		dest="$kern_root/$rel"
		expected=$(rel_link "$src" "$dest")
		if [[ -L "$dest" ]]; then
			actual=$(readlink "$dest")
			if [[ "$actual" == "$expected" ]]; then
				continue
			fi
			echo "refusing to replace symlink: $dest -> $actual" >&2
			exit 1
		fi
		if [[ -e "$dest" ]]; then
			echo "refusing to replace existing file: $dest" >&2
			exit 1
		fi
		mkdir -p "$(dirname "$dest")"
		ln -s "$expected" "$dest"
	done < <(find "$src_root" \( -type f -o -type l \) -print0)
}

remove_tree() {
	local src_root="$1"
	local kern_root="$2"
	local src rel dest expected actual dir

	if [[ ! -d "$kern_root" ]]; then
		echo "kernel tree not found: $kern_root" >&2
		exit 1
	fi

	while IFS= read -r -d '' src; do
		rel="${src#"$src_root"/}"
		dest="$kern_root/$rel"
		if [[ ! -L "$dest" ]]; then
			continue
		fi
		expected=$(rel_link "$src" "$dest")
		actual=$(readlink "$dest")
		if [[ "$actual" != "$expected" ]]; then
			echo "leaving unexpected symlink: $dest -> $actual" >&2
			continue
		fi
		rm "$dest"
	done < <(find "$src_root" \( -type f -o -type l \) -print0)

	dir="$kern_root/net/gmtp"
	if [[ -d "$dir" ]]; then
		find "$dir" -depth -type d -empty -exec rmdir {} \;
	fi
}


# Shared portable core, HAL header and Linux adapter (#71).
# Linked next to the existing net/gmtp sources so Kbuild can compile them
# with -DGMTP_HAL_ENV_LINUX_KERNEL and -I$(src)/core/include -I$(src)/hal
# -I$(src)/os-linux. Destination layout under net/gmtp/:
#   core/**, hal/gmtp_hal.h, os-linux/*
shared_dest() {
	local src="$1"
	local rel="${src#"$REPO_ROOT"/}"
	case "$rel" in
	core/*) printf '%s\n' "$rel" ;;
	hal/include/gmtp_hal.h) printf 'hal/gmtp_hal.h\n' ;;
	os/linux/kernel/*) printf 'os-linux/%s\n' "${rel#os/linux/kernel/}" ;;
	*) return 1 ;;
	esac
}

list_shared_sources() {
	find "$REPO_ROOT/core" -type f \( -name '*.c' -o -name '*.h' \)
	printf '%s\n' "$REPO_ROOT/hal/include/gmtp_hal.h"
	if [[ -d "$REPO_ROOT/os/linux/kernel" ]]; then
		find "$REPO_ROOT/os/linux/kernel" -type f \( -name '*.c' -o -name '*.h' -o -name 'README.md' \)
	fi
}

apply_shared() {
	local kern_root="$1"
	local src dest expected actual rel

	if [[ ! -d "$kern_root" ]]; then
		echo "kernel tree not found: $kern_root" >&2
		exit 1
	fi
	if [[ ! -d "$kern_root/net/gmtp" ]]; then
		echo "net/gmtp not found in $kern_root (apply the tracked sources first)" >&2
		exit 1
	fi

	while IFS= read -r src; do
		rel=$(shared_dest "$src") || continue
		dest="$kern_root/net/gmtp/$rel"
		expected=$(rel_link "$src" "$dest")
		if [[ -L "$dest" ]]; then
			actual=$(readlink "$dest")
			if [[ "$actual" == "$expected" ]]; then
				continue
			fi
			echo "refusing to replace symlink: $dest -> $actual" >&2
			exit 1
		fi
		if [[ -e "$dest" ]]; then
			echo "refusing to replace existing file: $dest" >&2
			exit 1
		fi
		mkdir -p "$(dirname "$dest")"
		ln -s "$expected" "$dest"
	done < <(list_shared_sources)
}

remove_shared() {
	local kern_root="$1"
	local src dest expected actual rel dir

	if [[ ! -d "$kern_root" ]]; then
		return 0
	fi

	while IFS= read -r src; do
		rel=$(shared_dest "$src") || continue
		dest="$kern_root/net/gmtp/$rel"
		if [[ ! -L "$dest" ]]; then
			continue
		fi
		expected=$(rel_link "$src" "$dest")
		actual=$(readlink "$dest")
		if [[ "$actual" != "$expected" ]]; then
			echo "leaving unexpected symlink: $dest -> $actual" >&2
			continue
		fi
		rm "$dest"
	done < <(list_shared_sources)

	for dir in "$kern_root/net/gmtp/core" "$kern_root/net/gmtp/hal" "$kern_root/net/gmtp/os-linux"; do
		if [[ -d "$dir" ]]; then
			find "$dir" -depth -type d -empty -exec rmdir {} \;
		fi
	done
}

if [[ $# -lt 1 || $# -gt 2 ]]; then
	usage
fi

WANT_HOST=1
WANT_NS3=1
case "${2:-}" in
"") ;;
--host) WANT_NS3=0 ;;
--ns3) WANT_HOST=0 ;;
*) usage ;;
esac

case "$1" in
--apply)
	if [[ "$WANT_HOST" -eq 1 ]]; then
		apply_tree "$HOST_SRC" "$HOST_KERN"
		apply_shared "$HOST_KERN"
	fi
	if [[ "$WANT_NS3" -eq 1 ]]; then
		apply_tree "$NS3_SRC" "$NS3_KERN"
		apply_shared "$NS3_KERN"
	fi
	;;
--remove)
	if [[ "$WANT_HOST" -eq 1 ]]; then
		remove_shared "$HOST_KERN"
		remove_tree "$HOST_SRC" "$HOST_KERN"
	fi
	if [[ "$WANT_NS3" -eq 1 ]]; then
		remove_shared "$NS3_KERN"
		remove_tree "$NS3_SRC" "$NS3_KERN"
	fi
	;;
*)
	usage
	;;
esac
