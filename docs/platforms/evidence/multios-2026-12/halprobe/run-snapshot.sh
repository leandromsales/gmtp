#!/bin/bash
# run.sh NAME FRAGMENTS...
set -u
T=/workspace/gmtp-cto/multios-work/gmtp/linux/host/linux-net-next-latest
P=/workspace/gmtp-cto/multios-work/halprobe
n=$1; shift
O=$P/o-$n; mkdir -p $O
cp /workspace/gmtp-cto/multios-work/kobj-100/.config $O/.config
KCONFIG_CONFIG=$O/.config $T/scripts/kconfig/merge_config.sh -m -O $O $O/.config "$@" >/dev/null
make -s -C $T O=$O olddefconfig && make -s -C $T O=$O -j3 modules_prepare >/dev/null 2>&1 || { echo "$n prepare failed"; exit 1; }
rm -rf $P/m-$n; mkdir -p $P/m-$n; cp $P/probe.c $P/Kbuild $P/m-$n/
make -s -C $O M=$P/m-$n modules >$P/m-$n/log 2>&1
grep -E '^CONFIG_(PREEMPT_RT|PREEMPT_DYNAMIC|PROVE_LOCKING|DEBUG_SPINLOCK|LOCK_STAT|DEBUG_OBJECTS_TIMERS)=' $O/.config | tr '\n' ' '; echo
python3 - $P/m-$n/probe.o $n <<'PY'
import sys,subprocess,struct
o=sys.argv[1]
subprocess.check_call(['objcopy','-O','binary','--only-section=.rodata',o,o+'.bin'])
d=open(o+'.bin','rb').read()
i=d.find(struct.pack('<Q',0x47485053))
v=struct.unpack('<12Q',d[i+8:i+8+96])
names='timer_list spinlock_t rwlock_t work_struct delayed_work mutex hrtimer raw_spinlock_t socket_lock_t align_timer align_spin align_work'.split()
print(sys.argv[2]+': '+' '.join('%s=%d'%x for x in zip(names,v)))
PY
