#!/bin/sh
set -eu

cd "$(dirname "$0")"
MOD=tsulab_work
PROC=/proc/tsulab

if [ "$(id -u)" -ne 0 ]; then
	echo "== нужен root, перезапуск через sudo"
	exec sudo "$0" "$@"
fi

KDIR=${KDIR:-/lib/modules/$(uname -r)/build}
export KDIR
make

cleanup() {
	if lsmod | grep -q "^$MOD "; then
		rmmod "$MOD" || true
	fi
}
trap cleanup EXIT INT TERM

echo "== insmod $MOD.ko (работы уже в очереди, загрузка не ждёт их)"
if ! insmod "./$MOD.ko"; then
	echo "insmod не удался: это ядро не поддерживает загрузку модулей" >&2
	exit 1
fi

echo "== cat $PROC (берсерк: статус работ)"
cat "$PROC"

echo "== echo 'start 2' > $PROC (бешеный берсерк)"
echo "start 2" > "$PROC"
sleep 1
cat "$PROC"

echo "== echo 'cancel' > $PROC (ждём завершения/отмены работ)"
echo "cancel" > "$PROC"
cat "$PROC"

echo "== echo 'list' > $PROC (состояние в журнал ядра)"
echo "list" > "$PROC"

echo "== dmesg | tail"
dmesg | tail -n 15

echo "== rmmod $MOD"
rmmod "$MOD"
trap - EXIT INT TERM

echo "== dmesg | tail (выгрузка)"
dmesg | tail -n 5
