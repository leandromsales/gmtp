Global Media Transmission Protocol (GMTP)
=========================================

Repository for the Global Media Transmission Protocol (GMTP).

Documentation and platform support: see [docs/index.md](docs/index.md) and the [platform support matrix](docs/platforms/README.md).

## Platform support

The table below is a short summary of every platform GMTP targets. The authoritative matrix, with licence notes, install links and issue numbers, is [docs/platforms/README.md](docs/platforms/README.md). Status values follow that matrix and never claim more than its evidence. None of these ports has a release, package or stability promise. How CI exercises them is described in [docs/ci.md](docs/ci.md).

**Status.** Prototype: code exists in this repository and has run in experiments. In progress: an implementation PR is open or code is only partly merged. Planned: an issue exists; no port yet. Study: feasibility work; the outcome may be "not pursued". Excluded: evaluated and rejected.

**Tested how.** Real run: booted or executed on a real OS or VM, with a recorded result. CI run: tests executed on a GitHub-hosted runner (usually loopback). Compile-only: the code builds in CI but was not executed. None: no build or run yet.

| Platform | Version/variant | Strategy | Status | Tested how |
| --- | --- | --- | --- | --- |
| Linux host kernel | net-next 7.3, IPv4, IP protocol 100 (experimental 254 only with `GMTP_IPPROTO_EXPERIMENTAL`) | In-kernel transport (`SOCK_GMTP`) and netfilter relays | Prototype | Real run: QEMU guests boot a patched `bzImage` and stream H.264 over GMTP ([`app/gstreamer/demo`](app/gstreamer/demo/README.md), results 2 Dec 2026; CI interop job, last green on `main` in [run 46958432493](https://github.com/leandromsales/gmtp/actions/runs/46958432493), 2 Dec 2026, 17:00 America/Maceio). Real run: 100 W-VM trials on AWS m7i.2xlarge with four QEMU/KVM guests, 21–22 Nov 2026, tag [`v0.3.0`](https://github.com/leandromsales/gmtp/releases/tag/v0.3.0). CI also builds the x86_64 `bzImage` (protocol 100 and 254). arm64 and i386 `net/gmtp` are compile-only (defconfig). |
| Linux NUSE / ns-3 DCE | ns-3.35 + DCE 1.12 + `liblinux.so` | Same kernel code linked for simulation | Prototype | Real run (simulation): 480 DCE trials on AWS m6i.8xlarge, 21–22 Nov 2026, tag `v0.3.0` ([#11](https://github.com/leandromsales/gmtp/issues/11) closed). |
| Linux PREEMPT_RT | Same kernel with `CONFIG_PREEMPT_RT` | Validation of the in-kernel port | Planned | CI run: workflow `rt.yml` builds the K1 PREEMPT_RT kernel and boots the QEMU demo (last success 2 Dec 2026). No real-time latency claim yet. |
| Linux user space | Ubuntu 24.04 | GMTP over UDP (`libgmtp`) and `relayd` | Prototype | CI run: `tests/` on ubuntu-24.04 with gcc and clang (plain, ASan+UBSan, TSan), including `libgmtp` and `relayd` loopback. Portable tests also run under qemu-user for i686, aarch64 and s390x. |
| GStreamer plugin | Linux, macOS 15, Windows Server 2022, FreeBSD 14.2 | `gst-plugin-gmtp` (kernel `SOCK_GMTP` and/or `libgmtp`) | Prototype | Real run on Linux with the kernel backend in the QEMU demo (2 Dec 2026). CI run: `gst-inspect-1.0 gmtp` and the GMTP-over-UDP loopback test on Linux, macOS, Windows and FreeBSD. |
| Windows user space | Windows Server 2022 | `libgmtp` (Winsock2) and portable `relayd` | Prototype | CI run: tests with MSVC and ClangCL on windows-2022. |
| Windows raw IP, WSK, WFP, SPI, WSL 2 | — | Raw-IP or kernel ports | Planned | None |
| Windows NDIS | — | Protocol or filter driver | Study | None |
| Windows LSP, TDI | — | Deprecated Microsoft APIs | Excluded | None |
| Android (apps) | NDK arm64-v8a, API 24 | User-space GMTP over UDP (JNI/AAR planned) | Planned | Compile-only: CI builds `tests/` with the Android NDK; no device or emulator run. |
| Android (kernel) | GKI KMI vendor module | In-kernel module | Study | None |
| macOS | macOS 15, Apple silicon | POSIX `libgmtp` and `relayd` | Prototype | CI run: tests with Apple clang arm64 and ASan+UBSan on macos-15. |
| iOS, iPadOS, tvOS | XCFramework / Network.framework | Packaging of the POSIX library | Planned | None |
| FreeBSD user space | FreeBSD 14.2 | POSIX `libgmtp` and `relayd` | Prototype | CI run: `tests/` in a FreeBSD 14.2 VM (`vmactions/freebsd-vm`). |
| FreeBSD kernel | KLD + `pfil(9)` | In-kernel transport and relays | Planned | None |
| ARM Cortex-M4 | Bare metal, freestanding | Wire codec only (not a full port) | — | Compile-only: CI compiles selected `core/` files with `arm-none-eabi-gcc`; not executed on hardware. |
| Zephyr | Out-of-tree module | Registered socket backend | Planned | None |
| Apache NuttX | Out-of-tree | usrsock daemon, then a native port | Planned | None |
| RIOT | Out-of-tree | GNRC network-protocol module | Planned | None |
| lwIP | Out-of-tree | RAW API (IP protocol) and UDP | Planned | None |
| FreeRTOS+TCP | Out-of-tree | GMTP over UDP | Planned | None |
| Web browsers | WASM core and edge gateways | WebTransport, WebRTC DataChannel, WebSocket, or Direct Sockets | In progress | None. Reference code merged in [PR #122](https://github.com/leandromsales/gmtp/pull/122); the WASM core and the gateways are still open, and CI does not run a browser session. |

Contents
========
- Introduction
- Environment
- Install dependencies
- Getting GMTP source 
- Compile Kernel with GMTP code
- Compile and load GMTP modules
- Running example gmtp-apps
- Missing features
- Known Issues


## Introduction ##

This guide intended to help the user to reproduce an environment and test the features of the protocol implemented. Detailing the steps and requirements, how to download from the project repository, compile the kernel, load the required modules and run the sample programs.

## Environment ##

It was used as a base to run a linux environment, using protocol GMTP, a Dell Inspiron 7460 notebook, Intel(R) Core(TM) i7-7500U CPU @ 2.70GHz processor, 16GB of RAM, running Ubuntu 19.10 64bit kernel version 5.3.0-42-generic. The virtual machines were created using Vagrant version 2.2.3, with libvirt provider version 5.4.0 and QEMU API version 5.4.0 (hypersvisor QEMU 4.0.0). Each VM has 512MB of RAM, virtual disk with 30gb and running Ubuntu Server 19.10 64bit, using the "generic/ubuntu1910" vagrant vmbox.

### Install dependencies (Host) ###

For the environment used in the tests, you need to install git to get the source GMTP project, besides the packages for run virtual machines and build the linux kernel.

    $ sudo apt install qemu qemu-kvm libvirt-daemon-system libvirt-clients ebtables dnsmasq-base
    $ sudo apt install libxslt-dev libxml2-dev libvirt-dev zlib1g-dev ruby-dev
    $ sudo apt install git make gcc build-essential flex bison linux-source libtinfo-dev libncurses-dev libelf-dev
    $ sudo apt install kernel-package

ALl dependencies required by guest machines are defined in the Vagrantfile.

## Getting GMTP source ##

Clone this repository and recreate the gitignored live kernel trees:

    $ git clone https://github.com/leandromsales/gmtp.git
    $ cd gmtp
    $ ./linux/checkout-trees.sh

The script fetches the pinned host (`netdev/net-next`, `45ad84d2800e`) and
ns-3 (`ParthPratim/net-next-nuse-5.10.47`, `4c7510b860629f`) commits with a
blob-filtered clone, applies `linux/patches/`, and runs `gmtp/gmtp.sh --apply`
so each tree's `net/gmtp` is a symlink into the tracked sources under `gmtp/`.
See `linux/patches/README.md` if a SHA fetch from kernel.org is refused.

The older `compelab/gmtp` branch `linux-5.4.21` is a historical snapshot.
Protocol edits belong in `gmtp/` in this repository, not in that branch.

    
## Compile Kernel with GMTP code (host) ##

The host kernel is `linux/host/linux-net-next-latest` (netdev `net-next`, Linux 7.3.0-rc5). GMTP is built into that kernel (`CONFIG_GMTP`, on by default with `INET`). It is not a library kernel.

DCE and NUSE use `liblinux.so` from `linux/ns3/linux-net-next-nuse-latest` (`make library ARCH=lib`). That tree also contains the ported `net/gmtp`. The previous out-of-tree module recipe remains in `linux/host/old/linux-5.4.21`.

From the gmtp/ directory, enter the host kernel:

    $ cd linux/host/linux-net-next-latest

Configure the kernel and leave `CONFIG_GMTP` enabled:

    $ make defconfig
    $ make menuconfig

Compile it:

    $ sudo make -j 4
    $ sudo make modules

## Install Kernel with GMTP code (guest)

The gmtp folder at host must be shared with guest.

In the guest, from the shared gmtp/ directory, enter the kernel source directory:

    $ cd linux/host/linux-net-next-latest

Install modules and the kernel:

    $ sudo make modules_install
    $ sudo make install
    
Shutdown the guest system:

    $ sudo shutdown now

## Building GMTP modules for clients and servers (guest) ##

GMTP for the current host kernel is built with the kernel itself (`CONFIG_GMTP` and `CONFIG_GMTP_INTER` in `linux/host/linux-net-next-latest`). There is no separate `insmod` step for that tree.

The previous loadable-module recipe is `linux/host/old/linux-5.4.21/net/gmtp` (`make` and `sudo make install` there, and `gmtp-inter/` on relays).

## Running gmtp python examples ##

Navigate to app folder:

    $ cd app/python

Run server and client apps:

    $ ./server.py -i eth1 -p 12345 
    
    $ ./client.py -i -a 10.0.1.101 -p 12345
    
Note that you can specify the network interface, ip address and port. Use -h for more info.

Monitoring information through the log file, for example:

    $ /var/log/kern.log


Contributing:
=============

* Implement Linux kernel:
  - http://blog.markloiseau.com/2012/04/hello-world-loadable-kernel-module-tutorial/
* Also in:
  - NS-3: https://www.nsnam.org/
  - OMNet++: http://www.omnetpp.org/
  - OpenWRT: https://openwrt.org/
