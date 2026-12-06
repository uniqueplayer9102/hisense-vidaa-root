#!/emu/busybox sh

if [ "$1" = --poweroff ]; then
    /emu/busybox setsid -c /emu/console </dev/ttyAMA0 >/dev/ttyAMA0 2>&1
    exec /emu/busybox poweroff -f
fi

export HOME=/root TERM=vt100 PS1='vidaa:\w# '
export PATH=/openbox/bin:/bin:/sbin:/usr/bin:/usr/sbin:/usr/local/bin:/usr/local/scripts:/opt/bin:/emu
export LD_LIBRARY_PATH=/lib:/vendor/lib:/vendor/lib/utopia:/vendor/lib/utopia/mi_ipc_client:/basic/lib:/usr/local/lib:/opt/lib:/3rd/lib
cd /
echo 'VIDAA serial console (ARMv7). Use Ctrl+A, then X to quit QEMU.'
exec /openbox/bin/bash --noprofile --norc -i
