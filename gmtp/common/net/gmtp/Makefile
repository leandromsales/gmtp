# In-tree GMTP. Objects are linked into the kernel image or into liblinux.so.
# Shared portable core and the Linux HAL adapter (#71) are compiled here.
ccflags-y += -std=gnu11 -DGMTP_HAL_ENV_LINUX_KERNEL
# PREEMPT_RT + PROVE_LOCKING + DEBUG_SPINLOCK maps spinlock_t to an
# rt_mutex plus lockdep maps, so gmtp_linux_lock no longer fits in the
# default 128-byte gmtp_hal_lock_t (ADR-0001 allows a -D override).
ccflags-y += -DGMTP_HAL_LOCK_STORAGE_WORDS=32
ccflags-y += -I$(src)/core/include -I$(src)/hal -I$(src)/os-linux

obj-$(CONFIG_GMTP) += gmtp.o gmtp_ipv4.o

gmtp-y += os-linux/gmtp_hal_linux.o os-linux/gmtp_hal_pkt.o
gmtp-y += os-linux/gmtp_nf_hook.o os-linux/gmtp_core_compat.o
gmtp-y += core/core.o core/wire/wire.o core/util/hash.o core/util/addr.o
gmtp-y += core/fsm/fsm.o core/cc/mcc/mcc.o core/cc/mcc/mcc_equation.o
gmtp-y += core/cc/ucc/ucc.o core/relay/relay.o
gmtp-y += core/cc/cc.o core/cc/cc_math.o core/cc/cc_wire.o
gmtp-y += core/cc/ccid0/ccid0.o
gmtp-y += core/cc/ccid1/ccid1.o
gmtp-y += core/cc/ccid2/ccid2.o
gmtp-y += core/cc/ccid3/ccid3.o
gmtp-y += core/cc/ccid4/ccid4.o

gmtp-y += hash/hash.o hash/hash_client.o hash/hash_server.o hash/client.o
gmtp-y += input.o minisocks.o output.o sockopt.o sysctl.o proto.o timer.o gmtp_hashtables.o
# mcc_equation.o is the shared core copy (see os-linux/gmtp_core_compat.c).
gmtp-y += mcc/mcc_proto.o mcc/mcc_input.o mcc/packet_history.o mcc/loss_interval.o
gmtp_ipv4-y := ipv4.o

obj-$(CONFIG_GMTP_INTER) += gmtp_inter.o
gmtp_inter-y += gmtp-inter/ucc.o gmtp-inter/mcc-inter.o gmtp-inter/relay.o
gmtp_inter-y += gmtp-inter/hash-inter.o gmtp-inter/build.o
gmtp_inter-y += gmtp-inter/output-inter.o gmtp-inter/input-inter.o gmtp-inter/gmtp-inter.o
