#!/bin/sh
set -u

here=$(cd -- "$(dirname -- "$0")" && pwd)
SRV=$here/server
fails=0
total=0
pid=
holder=
work=$(mktemp -d)
log=$work/server.log

ok() { total=$((total + 1)); printf 'ok   %s\n' "$1"; }
bad() { total=$((total + 1)); fails=$((fails + 1)); printf 'FAIL %s\n' "$1"; }

check() { # описание, ожидание, факт
	if [ "$2" = "$3" ]; then ok "$1 ($3)"; else bad "$1: ожидалось '$2', получено '$3'"; fi
}

cleanup() {
	[ -n "${holder:-}" ] && kill "$holder" 2>/dev/null
	[ -n "${pid:-}" ] && kill "$pid" 2>/dev/null
	rm -rf -- "$work"
}
trap cleanup EXIT HUP INT TERM

[ -x "$SRV" ] || { echo "сначала make: нет $SRV" >&2; exit 1; }

wait_log() { # подстрока
	i=0
	while [ $i -lt 100 ]; do
		grep -q -- "$1" "$log" 2>/dev/null && return 0
		sleep 0.05
		i=$((i + 1))
	done
	return 1
}

"$SRV" 0 >"$log" 2>&1 &
pid=$!

port=
i=0
while [ $i -lt 100 ]; do
	port=$(sed -n 's/^прослушивание: 0\.0\.0\.0:\([0-9]*\)$/\1/p' "$log" | head -1)
	[ -n "$port" ] && break
	sleep 0.05
	i=$((i + 1))
done
if [ -z "$port" ]; then
	bad "сервер не начал прослушивание"
	cat "$log"
	exit 1
fi
ok "сервер слушает порт $port"

python3 - "$port" "$pid" <<'PY'
import os, signal, socket, sys, time

port, pid = int(sys.argv[1]), int(sys.argv[2])

def connect():
    s = socket.create_connection(("127.0.0.1", port), timeout=5)
    s.settimeout(5)
    return s

a = connect()
a.sendall(b"hello world")          # 11 байт
time.sleep(0.3)

b = connect()                     # второе соединение: сервер должен закрыть его
try:
    data = b.recv(4096)
except socket.timeout:
    print("второе соединение не закрыто за 5 с", file=sys.stderr)
    sys.exit(1)
if data != b"":
    print("второе соединение не закрыто, получено: %r" % data, file=sys.stderr)
    sys.exit(1)
b.close()

os.kill(pid, signal.SIGHUP)        # сервер не должен завершиться
time.sleep(0.3)
os.kill(pid, 0)                   # процесс существует

a.sendall(b"12345")               # ещё 5 байт в оставленное соединение
time.sleep(0.3)
a.close()
time.sleep(0.3)
PY
check "клиентский сценарий выполнен" 0 $?

if wait_log "оставлено открытым"; then ok "первое подключение оставлено открытым"; else bad "нет уведомления об оставленном подключении"; fi
if wait_log "отклонено, уже открыт"; then ok "второе подключение закрыто сразу"; else bad "нет уведомления об отклонённом подключении"; fi
if wait_log "получен SIGHUP"; then ok "SIGHUP обработан с уведомлением"; else bad "SIGHUP не обработан"; fi
if kill -0 "$pid" 2>/dev/null; then ok "процесс жив после SIGHUP"; else bad "процесс завершился по SIGHUP"; fi
if wait_log "всего 16)"; then ok "подсчитаны все 16 полученных байт"; else bad "байты посчитаны неверно"; fi
if wait_log "закрыто клиентом"; then ok "закрытие соединения клиентом обнаружено"; else bad "сервер не заметил закрытие соединения"; fi

python3 - "$port" <<'PY' &
import socket, sys, time
s = socket.create_connection(("127.0.0.1", int(sys.argv[1])), timeout=5)
time.sleep(3)
s.close()
PY
holder=$!
sleep 0.3

connects=$(grep -c "новое подключение" "$log")
if [ "$connects" -ge 3 ]; then ok "сервер после SIGHUP принимает новые подключения ($connects)"; else bad "после SIGHUP принято только $connects подключений"; fi

kill -TERM "$pid"
wait "$pid"
rc=$?
pid=
check "сервер завершился по SIGTERM с кодом 0" 0 "$rc"
if wait_log "завершение: подключений принято"; then ok "напечатан итог и ресурсы освобождены"; else bad "нет сообщения о завершении"; fi
if kill -0 "$holder" 2>/dev/null; then
	kill "$holder" 2>/dev/null
fi
wait "$holder" 2>/dev/null
holder=

echo
printf 'итого: %d, провалов: %d\n' "$total" "$fails"
[ "$fails" -eq 0 ]
