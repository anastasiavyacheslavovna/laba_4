#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "$0")" && pwd)"
cd "$ROOT_DIR"

CONFIG="config"
DATA_DIR="data"
LOG_DIR="logs"
CLIENT_LOG_DIR="$LOG_DIR/clients"
RUN_ID="laba4_$$_$(date +%s)"
FAST_LOG_DIR="/tmp/$RUN_ID"
FAST_CLIENT_LOG_DIR="$FAST_LOG_DIR/clients"
SERVER_LOG="$FAST_LOG_DIR/server.log"
SERVER_LOG_COPY="$LOG_DIR/server_summary.log"
RESULT="result.txt"
NUMBERS_FILE="$DATA_DIR/numbers.txt"

SERVER_PID=""

cleanup() {
    if [[ -n "${SERVER_PID}" ]] && kill -0 "$SERVER_PID" 2>/dev/null; then
        kill "$SERVER_PID" 2>/dev/null || true
        wait "$SERVER_PID" 2>/dev/null || true
    fi
}
trap cleanup EXIT

now() {
    date +%s.%N
}

make_numbers() {
    mkdir -p "$DATA_DIR"
    : > "$NUMBERS_FILE"
    for i in $(seq 1 500); do
        printf '1\n-1\n' >> "$NUMBERS_FILE"
    done
}

wait_for_socket() {
    local socket_path
    socket_path="$(head -n 1 "$CONFIG")"
    for _ in $(seq 1 50); do
        if [[ -S "$socket_path" ]]; then
            return 0
        fi
        sleep 0.1
    done
    echo "Сокет сервера не был создан: $socket_path" >&2
    return 1
}

query_zero() {
    printf '0\n' | ./bin/client -c "$CONFIG" | tail -n 1
}

run_clients() {
    local clients="$1"
    local delay="$2"
    local label="$3"
    local dir="$FAST_CLIENT_LOG_DIR/$label"
    mkdir -p "$dir"
    rm -f "$dir"/*.log

    local pids=()
    for i in $(seq 1 "$clients"); do
        ./bin/test_client \
            -c "$CONFIG" \
            -i "$NUMBERS_FILE" \
            -o "$dir/client_${i}.log" \
            -d "$delay" \
            -s "$((100000 + i + clients * 17))" &
        pids+=("$!")
    done

    local failed=0
    for pid in "${pids[@]}"; do
        if ! wait "$pid"; then
            failed=1
        fi
    done
    return "$failed"
}

max_client_delay() {
    local dir="$1"
    awk '
        {
            for (i = 1; i <= NF; i++) {
                if ($i ~ /^total_delay=/) {
                    split($i, a, "=")
                    if (a[2] + 0 > max) max = a[2] + 0
                }
            }
        }
        END { printf "%.6f", max }
    ' "$dir"/*.log
}

server_window() {
    local log_file="$1"
    local begin="$2"
    local end="$3"
    awk -v begin="$begin" -v end="$end" '
        function field_value(prefix,    i, value) {
            for (i = 1; i <= NF; i++) {
                if (index($i, prefix) == 1) {
                    value = substr($i, length(prefix) + 1)
                    return value + 0
                }
            }
            return -1
        }
        /REQ / {
            t = field_value("t=")
            if (t >= begin && t <= end && (first < 0 || t < first)) first = t
        }
        /RSP / {
            t = field_value("t=")
            if (t >= begin && t <= end && t > last) last = t
        }
        BEGIN { first = -1; last = -1 }
        END { printf "%.6f %.6f\n", first, last }
    ' "$log_file"
}

effective_time() {
    local first="$1"
    local last="$2"
    local max_delay="$3"
    awk -v first="$first" -v last="$last" -v max_delay="$max_delay" '
        BEGIN {
            if (first < 0 || last < 0) {
                print "н/д"
            } else {
                value = (last - first) - max_delay
                if (value < 0) value = 0
                printf "%.6f", value
            }
        }
    '
}

append_connect_bounds() {
    local first last
    first="$(grep '^CONNECT ' "$SERVER_LOG" | head -n 1 || true)"
    last="$(grep '^CONNECT ' "$SERVER_LOG" | tail -n 1 || true)"
    {
        echo
        echo "Дополнительная проверка fd и sbrk:"
        echo "Ожидаемый результат: номера файловых дескрипторов переиспользуются, а граница кучи существенно не растет."
        echo "Первая запись CONNECT:    ${first:-не найдена}"
        echo "Последняя запись CONNECT: ${last:-не найдена}"
    } >> "$RESULT"
}

mkdir -p "$LOG_DIR" "$CLIENT_LOG_DIR"
mkdir -p "$FAST_LOG_DIR" "$FAST_CLIENT_LOG_DIR"
rm -f "$SERVER_LOG" "$SERVER_LOG_COPY" "$RESULT"

{
    echo "Лабораторная работа 4: UNIX-сокеты и асинхронный ввод-вывод"
    echo
    echo "Краткое описание проверки:"
    echo "1. Я собираю программы командой make."
    echo "2. Запускаю один однопоточный сервер, который использует poll и не перезапускается между основными проверками."
    echo "3. Внешний скрипт запускает параллельно тестовых клиентов. Каждый клиент читает общий файл из 1000 чисел побайтово и добавляет случайные задержки."
    echo "   Ожидаемый результат: сумма чисел в файле равна нулю, поэтому после завершения клиентов запрос 0 должен вернуть 0."
    echo "4. Повторяю проверку со 100 клиентами несколько раз без перезапуска сервера."
    echo "5. Измеряю эффективное время работы сервера при разном числе клиентов и разных задержках."
    echo
} > "$RESULT"

echo "== Сборка через make ==" >> "$RESULT"
make clean >> "$RESULT" 2>&1
make >> "$RESULT" 2>&1

make_numbers
sum="$(awk '{ s += $1 } END { print s }' "$NUMBERS_FILE")"
count="$(wc -l < "$NUMBERS_FILE" | tr -d ' ')"
{
    echo
    echo "Сгенерирован входной файл: $NUMBERS_FILE"
    echo "Ожидалось: строк=1000, сумма=0"
    echo "Фактически: строк=$count, сумма=$sum"
} >> "$RESULT"

./bin/server -c "$CONFIG" -l "$SERVER_LOG" &
SERVER_PID="$!"
wait_for_socket

{
    echo
    echo "Функциональная проверка без перезапуска сервера:"
    echo "Ожидаемый результат после каждого запуска: ответ на запрос 0 равен 0."
} >> "$RESULT"

for round in 1 2 3; do
    label="functional_round_${round}"
    start="$(now)"
    run_clients 100 0.02 "$label"
    finish="$(now)"
    response="$(query_zero)"
    elapsed="$(awk -v a="$start" -v b="$finish" 'BEGIN { printf "%.3f", b-a }')"
    echo "Запуск $round: клиентов=100 задержка=0.02с время=${elapsed}с ответ_на_0=$response" >> "$RESULT"
done

{
    echo
    echo "Эксперименты производительности:"
    echo "Критерий: эффективное_время = (последний ответ сервера - первый запрос клиента) - максимальная сумма задержек клиента."
    echo "При корректной асинхронной реализации эффективное время должно быть небольшим."
    printf '%-10s %-10s %-18s %-18s %-18s %-14s\n' "клиенты" "задержка" "окно_сервера" "макс_задержка" "эффективно" "ответ_на_0"
} >> "$RESULT"

for clients in 1 25 50 75 100; do
    for delay in 0 0.2 0.4 0.6 0.8 1.0; do
        label="perf_c${clients}_d${delay//./_}"
        slice_log="$LOG_DIR/${label}_server_slice.log"
        byte_start="$(wc -c < "$SERVER_LOG" | tr -d ' ')"
        start="$(now)"
        run_clients "$clients" "$delay" "$label"
        finish="$(now)"

        tail -c +"$((byte_start + 1))" "$SERVER_LOG" > "$slice_log"
        read -r first_req last_rsp < <(server_window "$slice_log" "$start" "$finish")
        max_delay="$(max_client_delay "$FAST_CLIENT_LOG_DIR/$label")"
        window_time="$(awk -v first="$first_req" -v last="$last_rsp" 'BEGIN { if (first < 0 || last < 0) print "н/д"; else printf "%.6f", last-first }')"
        effective="$(effective_time "$first_req" "$last_rsp" "$max_delay")"
        response="$(query_zero)"
        printf '%-10s %-10s %-18s %-18s %-18s %-14s\n' "$clients" "$delay" "$window_time" "$max_delay" "$effective" "$response" >> "$RESULT"
    done
done

append_connect_bounds

{
    echo "== Первые строки лога сервера =="
    head -n 20 "$SERVER_LOG" || true
    echo
    echo "== Последние строки лога сервера =="
    tail -n 40 "$SERVER_LOG" || true
} > "$SERVER_LOG_COPY"

{
    echo
    echo "Итоговая проверка состояния сервера:"
    echo "Ожидаемый ответ на 0: 0"
    echo "Фактический ответ на 0: $(query_zero)"
    echo
    echo "Полный лог сервера во время запуска: $SERVER_LOG"
    echo "Краткая копия лога сервера: $SERVER_LOG_COPY"
    echo "Логи задержек клиентов во время запуска: $FAST_CLIENT_LOG_DIR"
} >> "$RESULT"

echo "Готово. Отчет сохранен в $RESULT"
