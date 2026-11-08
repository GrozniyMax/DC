#!/usr/bin/env bash
# Автотесты ЛР2: строгая сборка + функциональные прогоны на разных -p.
# libruntime.so — x86-64, поэтому всё запускается внутри Docker (linux/amd64).
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
PLATFORM=linux/amd64
IMAGE=pa2
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT

fail() { echo "FAIL: $1" >&2; exit 1; }

echo "== 1. Сборка со строгими флагами (ноль ворнингов) =="
build_log="$TMP/build.log"
docker build --platform "$PLATFORM" -t "$IMAGE" "$ROOT" 2>"$build_log" || fail "docker build"
if grep -qi 'warning:' "$build_log"; then
    grep -i 'warning:' "$build_log"
    fail "в сборке есть предупреждения"
fi
echo "OK: собралось без ворнингов"
echo

# run_case <n> <b1>..<bN>: прогон на n детей, проверка инвариантов.
run_case() {
    local n=$1; shift
    local balances=("$@")
    local expected=0
    for b in "${balances[@]}"; do expected=$((expected + b)); done

    local out="$TMP/out_$n.log" err="$TMP/err_$n.log"
    if ! docker run --rm --platform "$PLATFORM" -v "$TMP:/out" \
        --entrypoint sh "$IMAGE" \
        -c "cd /out && /app/pa2 -p $n ${balances[*]}" \
        >"$out" 2>"$err"; then
        fail "-p $n: ненулевой код возврата"
    fi
    [ -s "$err" ] && fail "-p $n: есть вывод в stderr: $(cat "$err")"

    # STARTED/DONE должно быть ровно по одному на процесс
    [ "$(grep -c 'has STARTED' "$out")" = "$n" ] || fail "-p $n: число STARTED != $n"
    [ "$(grep -c 'has DONE' "$out")" = "$n" ] || fail "-p $n: число DONE != $n"

    grep -q 'Full balance history' "$out" || fail "-p $n: нет таблицы print_history"
    grep -qiE 's_time|out of range|invalid' "$out" && fail "-p $n: ошибка валидации s_time"

    # строка Total: все времена равны исходной сумме (деньги сохраняются)
    local total
    total=$(grep 'Total' "$out" | grep -oE '[0-9]+')
    [ -n "$total" ] || fail "-p $n: нет строки Total"
    for v in $total; do
        [ "$v" = "$expected" ] || fail "-p $n: Total не сходится ($v != $expected)"
    done

    # сумма финальных балансов (DONE) тоже равна исходной сумме
    local done_sum
    done_sum=$(grep 'has DONE with balance' "$out" | awk -F'$' '{s+=$2} END{print s}')
    [ "$done_sum" = "$expected" ] || fail "-p $n: сумма DONE-балансов != $expected ($done_sum)"

    # события пишутся в events.log, топология — в pipes.log
    grep -q 'has STARTED' "$TMP/events.log" || fail "-p $n: events.log без STARTED"
    grep -q 'has DONE' "$TMP/events.log" || fail "-p $n: events.log без DONE"
    grep -q 'received all DONE' "$TMP/events.log" || fail "-p $n: протокол не завершился"
    [ -s "$TMP/pipes.log" ] || fail "-p $n: pipes.log пуст"

    echo "OK: -p $n (исходная сумма $expected)"
}

echo "== 2. Функциональные прогоны =="
run_case 1 100
run_case 2 30 40
run_case 3 10 20 30
run_case 4 1000 2000 3000 4000
run_case 10 1 2 3 4 5 6 7 8 9 10
echo

echo "== 3. Негативные случаи (невалидные аргументы) =="
bad() {
    local desc=$1; shift
    if docker run --rm --platform "$PLATFORM" --entrypoint sh "$IMAGE" \
        -c "/app/pa2 $*" >/dev/null 2>&1; then
        fail "$desc: должен вернуть ненулевой код, а вернул 0"
    fi
    echo "OK: $desc"
}
bad "-p 0" -p 0
bad "-p 16 (больше MAX_CHILDREN)" -p 16 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16
bad "-p 3 с нехваткой балансов" -p 3 10 20
bad "без аргументов" 
echo

echo "Все тесты прошли."