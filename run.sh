#!/usr/bin/env bash
set -euo pipefail
cd -- "$(dirname -- "$0")"
options=(--cores 2 --sched RR --vm CLOCK --vpages 16 --pframes 3 --threshold 1)
scenarios=()
while (($#)); do
    case "$1" in
        --scen) [[ $# -ge 2 ]] || { echo 'Falta o CSV'; exit 1; }; scenarios+=("$2"); shift 2 ;;
        --cores|--sched|--vm|--vpages|--pframes|--threshold)
            [[ $# -ge 2 ]] || { echo 'Falta um valor'; exit 1; }
            options+=("$1" "$2"); shift 2 ;;
        *) echo "Opcao desconhecida: $1"; exit 1 ;;
    esac
done
if ((${#scenarios[@]} == 0)); then
    scenarios=(cenarios/misto/A.csv cenarios/misto/B.csv cenarios/misto/C.csv)
fi
for csv in "${scenarios[@]}"; do
    [[ -s "$csv" ]] || { echo "CSV inexistente ou vazio: $csv"; exit 1; }
done
cmake -S . -B build >/dev/null
cmake --build build -j >/dev/null
mkdir -p resultados
tag="$(date +%Y%m%d-%H%M%S)-$$"
server_log="resultados/ossim-$tag.log"
server=''
apps=()
cleanup() {
    for pid in "${apps[@]}"; do kill "$pid" 2>/dev/null || true; done
    if [[ -n "$server" ]]; then
        kill -TERM "$server" 2>/dev/null || true
        wait "$server" 2>/dev/null || true
    fi
}
trap cleanup EXIT
trap 'exit 130' INT TERM
./build/ossim "${options[@]}" >"$server_log" 2>&1 &
server=$!
ready=0
for ((i=0; i<200; i++)); do
    if grep -q '^\[READY\]' "$server_log"; then ready=1; break; fi
    kill -0 "$server" 2>/dev/null || break
    sleep 0.02
done
if ((ready == 0)); then cat "$server_log"; echo 'O simulador nao arrancou.'; exit 1; fi
app_logs=()
for i in "${!scenarios[@]}"; do
    log="resultados/application-$tag-$i.log"
    app_logs+=("$log")
    ./build/application "${scenarios[$i]}" >"$log" 2>&1 &
    apps+=("$!")
done
status=0
for pid in "${apps[@]}"; do wait "$pid" || status=1; done
apps=()
kill -TERM "$server" 2>/dev/null || true
wait "$server" || status=1
server=''
cat "$server_log"
for i in "${!app_logs[@]}"; do
    log="${app_logs[$i]}"
    grep '^Application .* finished' "$log" || status=1
    expected=$(awk -F, '!/^#/ {cpu+=$1; block+=$2} END {printf "CPU: %.3f seconds, BLOCKED: %.3f seconds",cpu/1000,block/1000}' "${scenarios[$i]}")
    if ! grep -Fq "$expected" "$log"; then echo "Execucao incompleta: $log"; cat "$log"; status=1; fi
done
if grep -Eq 'ERROR|WARNING|pthread:' "$server_log"; then status=1; fi
echo "Log do simulador: $server_log"
exit "$status"
