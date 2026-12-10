#!/bin/sh
set -u

here=$(cd -- "$(dirname -- "$0")" && pwd)
MON=$here/monitor
fails=0
total=0

ok() { total=$((total + 1)); printf 'ok   %s\n' "$1"; }
bad() { total=$((total + 1)); fails=$((fails + 1)); printf 'FAIL %s\n' "$1"; }

check() {
	if [ "$2" = "$3" ]; then ok "$1 ($3)"; else bad "$1: ожидалось '$2', получено '$3'"; fi
}

[ -x "$MON" ] || { echo "сначала make: нет $MON" >&2; exit 1; }

out=$("$MON")
check "код возврата" 0 $?

sent=$(printf '%s\n' "$out" | grep -c '^поставщик:.*отправлено')
done_=$(printf '%s\n' "$out" | grep -c '^потребитель:.*обработано')
check "отправлено событий" 5 "$sent"
check "обработано событий" 5 "$done_"

seq=$(printf '%s\n' "$out" | grep -E '^(поставщик|потребитель):')
check "всего строк чередования" 10 "$(printf '%s\n' "$seq" | wc -l)"

if printf '%s\n' "$seq" | awk '
	BEGIN { want = 1 }
	{
		role = ($1 == "поставщик:") ? 1 : 0
		if (role != want) exit 1
		want = 1 - want
	}
	END { if (want != 1) exit 1 }
'; then
	ok "сообщения строго чередуются: поставщик -> потребитель"
else
	bad "нарушена очерёдность сообщений"
fi

nums_sent=$(printf '%s\n' "$out" | sed -n 's/^поставщик:.*событие \([0-9]*\) отправлено$/\1/p' | tr '\n' ' ')
nums_done=$(printf '%s\n' "$out" | sed -n 's/^потребитель:.*событие \([0-9]*\) обработано.*$/\1/p' | tr '\n' ' ')
check "номера у поставщика" "1 2 3 4 5 " "$nums_sent"
check "номера у потребителя" "1 2 3 4 5 " "$nums_done"

cpu=$(printf '%s\n' "$out" | sed -n 's/.*CPU процесса.*: \([0-9.]*\) с$/\1/p')
if [ -n "$cpu" ] && awk -v c="$cpu" 'BEGIN { exit !(c < 0.5) }'; then
	ok "ожидание почти не тратит CPU ($cpu с за 5 с)"
else
	bad "CPU в ожидании слишком велико: '$cpu'"
fi

printf '\nитого: %s, провалов: %s\n' "$total" "$fails"
[ "$fails" -eq 0 ]
