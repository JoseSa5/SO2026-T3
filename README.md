# Trabalho 3 — Simulador concorrente

José Sá — a22504133  
Orlando Púcuta — a22605298  
Sistemas Operativos 2026/2027

## Executar no Linux / Dolos

Na pasta do projeto:

```bash
bash demo.sh
```

O menu permite escolher escalonamento, memória, número de cores e cenário. O programa compila antes de executar. As aplicações do cenário são lançadas em simultâneo.

Para executar diretamente as três aplicações do cenário misto:

```bash
bash run.sh --cores 2 --sched RR --vm CLOCK
```

Para escolher os CSV:

```bash
bash run.sh --cores 2 --sched MLFQ --vm LRU --scen cenarios/cpu/A.csv --scen cenarios/cpu/B.csv --scen cenarios/cpu/C.csv
```

Para comparar FIFO e LRU na memória, com três frames:

```bash
bash run.sh --cores 1 --sched FIFO --vm FIFO --scen cenarios/memoria.csv
bash run.sh --cores 1 --sched FIFO --vm LRU --scen cenarios/memoria.csv
```

O FIFO faz 5 page faults; o LRU faz 4. São seis acessos. Para mostrar swap-out e swap-in com uma única frame:

```bash
bash run.sh --cores 1 --vm FIFO --pframes 1 --scen cenarios/escritas.csv
```

Neste caso há 5 page faults, 2 swap-outs e 2 swap-ins. O sinal negativo indica escrita na página.

## Parâmetros

| Parâmetro | Valores | Valor do `run.sh` se omitido |
|---|---|---|
| `--cores` | 1 a 64 | 2 |
| `--sched` | FIFO, RR, MLFQ | RR |
| `--vm` | FIFO, RANDOM, LRU, NRU, CLOCK | CLOCK |
| `--vpages` | 1 a 60, por aplicação | 16 |
| `--pframes` | Frames físicas partilhadas | 3 |
| `--threshold` | Frames livres a obter antes de carregar uma página | 1 |
| `--scen` | Caminho de um CSV; pode ser repetido | As três aplicações de `cenarios/misto` |

O threshold é aplicado quando ocorre um page fault: primeiro são obtidas pelo menos tantas frames livres e depois é ocupada uma delas. Deve estar entre 1 e `pframes`. O número de páginas indicado em `vpages` deve incluir a página de maior número usada nos CSV.

O binário `ossim` sem script usa um core, FIFO/FIFO, 16 páginas, 10 frames e threshold 1.

## Cenários

| Ficheiros | O que demonstram |
|---|---|
| `cenarios/memoria.csv` | Sequência 1,2,3,1,4,1; comparação das vítimas e page faults |
| `cenarios/escritas.csv` | Páginas sujas e cópias no swap |
| `cenarios/cpu/*.csv` | Bursts de 1200, 800 e 600 ms; vários cores e preempções |
| `cenarios/misto/*.csv` | Três aplicações com CPU, bloqueios, leituras e escritas |
| `cenarios/boost/*.csv` | Processo longo e processo interativo; boost aos 5000 ms |
| `cenarios/basico.csv` | Doze páginas virtuais, leituras e escritas |

Todos os cenários aceitam qualquer combinação de escalonamento e memória. No cenário de memória existe só uma aplicação, pelo que aumentar os cores não permite executar dois bursts dessa aplicação em simultâneo.

## Ler os resultados

- `[THREAD]`: lançamento e fim das threads. Com N cores há N threads de core, uma de comandos e uma de bloqueios, além da thread principal.
- `[COMMAND] RUN`: pedido recebido.
- `[CORE n] START`, `PREEMPT` e `DONE`: início, interrupção e fim do burst nesse core. `remaining` é o tempo de CPU em falta.
- `[BLOCK] begin/end`: entrada e saída do bloqueio.
- `[VM] ... HIT/FAULT`: página presente/ausente na RAM.
- `[VM] evict`: página retirada da RAM e respetivos bits R/D.
- `[RAM] f0=pid123/p2(R=1,D=0)`: a frame 0 contém a página 2 do processo 123.
- `[SWAP] swap_out/swap_in`: cópia guardada/recuperada.
- `stats`: contadores acumulados de toda a simulação, não apenas do processo que terminou.
- `[SHUTDOWN] all threads joined`: todas as threads terminaram antes de libertar as estruturas.

A ordem entre aplicações concorrentes pode variar. A página 1 de uma aplicação é diferente da página 1 de outra. O tempo apresentado em `time` vem de um relógio monotónico comum; não se somam os ticks de todos os cores para construir esse relógio.

O RR usa um quantum de 500 ms. O MLFQ tem três prioridades, com quantum de 500 ms em todos os níveis, e boost a cada 5000 ms. O NRU reutiliza a variante do trabalho 2: considera o bit R e limpa-o antes dos acessos globais 1, 5, 9, 13, etc.; em empate usa a ordem de carregamento. O bit D decide se é necessário swap-out. O swap é simulado em memória, sem escrever páginas reais num disco.

## Compilar e executar separadamente

```bash
cmake -S . -B build
cmake --build build
./build/ossim --cores 2 --sched RR --vm CLOCK --vpages 16 --pframes 3 --threshold 1
```

Noutro terminal, na mesma pasta:

```bash
./build/application cenarios/misto/A.csv &
./build/application cenarios/misto/B.csv &
./build/application cenarios/misto/C.csv &
wait
```

Terminar o `ossim` com Ctrl+C. O script `run.sh` termina apenas o servidor que iniciou e guarda os resultados em `resultados/`. Um socket antigo sem servidor é recuperado automaticamente; um servidor ainda ativo não é substituído.

## Testes

```bash
cmake -S . -B build -DCMAKE_C_FLAGS=-Werror
cmake --build build
python3 tests/testar.py
```

Passaram 83 testes automáticos. Foram verificadas as 15 combinações de algoritmos com 1, 2 e 4 cores, as escolhas das páginas, as interrupções, o boost e o encerramento. Os resultados estão na pasta `resultados/`.

Para criar o ZIP:

```bash
cmake --build build --target archive
```

O ficheiro fica em `build/entrega.zip` e inclui código, cenários, relatório e resultados.
