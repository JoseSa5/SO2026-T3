#!/usr/bin/env bash
set -euo pipefail
cd -- "$(dirname -- "$0")"
read -rp 'Escalonamento (FIFO/RR/MLFQ) [RR]: ' sched
read -rp 'Memoria (FIFO/RANDOM/LRU/NRU/CLOCK) [CLOCK]: ' vm
read -rp 'Numero de cores [2]: ' cores
echo '1 - CPU (quantum e varios cores)'
echo '2 - Misto (CPU, bloqueios e escritas)'
echo '3 - Memoria (1,2,3,1,4,1)'
echo '4 - Boost do MLFQ (cerca de 7 segundos)'
read -rp 'Cenario [2]: ' scenario
inputs=()
case "${scenario:-2}" in
    1) inputs=(--scen cenarios/cpu/A.csv --scen cenarios/cpu/B.csv --scen cenarios/cpu/C.csv) ;;
    2) inputs=(--scen cenarios/misto/A.csv --scen cenarios/misto/B.csv --scen cenarios/misto/C.csv) ;;
    3) inputs=(--scen cenarios/memoria.csv) ;;
    4) inputs=(--scen cenarios/boost/longo.csv --scen cenarios/boost/interativo.csv) ;;
    *) echo 'Escolhe de 1 a 4.'; exit 1 ;;
esac
bash run.sh --cores "${cores:-2}" --sched "${sched:-RR}" --vm "${vm:-CLOCK}" "${inputs[@]}"
