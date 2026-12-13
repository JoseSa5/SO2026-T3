# Sistemas Operativos 2026/2027 — Trabalho Prático 3
## Simulador concorrente

**Autores:** José Sá — a22504133; Orlando Púcuta — a22605298  
**Repositório GitHub:** https://github.com/JoseSa5/SO2026-T3

## 1. Funcionamento geral

Neste trabalho adaptámos o simulador para executar várias aplicações ao mesmo tempo, usando vários cores. Mantivemos o programa `application`, que lê os ficheiros CSV e envia pedidos ao simulador `ossim`.

Cada aplicação tem um PCB, onde ficam os seus dados, e uma tabela de páginas. Quando está pronta para usar CPU, fica na ready queue. Um core retira uma aplicação dessa fila para executar o seu burst. Como ela deixa de estar na fila, outro core não a pode escolher ao mesmo tempo.

As aplicações partilham as frames da RAM. Cada página é identificada pelo PID da aplicação e pelo seu número. Assim, a página 1 de uma aplicação é diferente da página 1 de outra.

## 2. Criação das threads

As threads são criadas com `pthread_create`, no `main()` de `ossim.c`. O número de cores é escolhido com o argumento `--cores`.

| Thread | Quantidade | O que faz |
|---|---|---|
| `command_worker` | 1 | Recebe pedidos das aplicações através de `check_new_commands` e coloca-os na fila adequada. Também faz o boost do MLFQ. |
| `block_worker` | 1 | Usa `check_blocked_queue` para verificar quando acaba um bloqueio e avisar a aplicação. |
| `core_worker` | Uma por core | Escolhe uma aplicação pronta e simula o seu tempo de CPU. |

Por exemplo, com dois cores são criadas quatro threads de trabalho: duas para os cores, uma para os comandos e uma para os bloqueios. Além destas, existe a thread principal.

Cada core simula o CPU em passos de até 10 ms, usando `nanosleep`. Durante essa espera, liberta o mutex para permitir que as outras threads avancem. Desta forma, dois cores podem estar a executar bursts de aplicações diferentes ao mesmo tempo.

As páginas indicadas no CSV são acedidas na primeira vez que o burst é escolhido. Se o burst for interrompido pelo escalonador, os acessos não são repetidos quando ele continuar. Os tempos dos bloqueios são medidos com um relógio comum a todos os cores.

## 3. Proteção dos dados partilhados

Como existem várias threads a usar os mesmos dados, usámos um mutex, chamado `sim.lock`. Um mutex permite que apenas uma thread de cada vez entre na parte do código que protege esses dados.

Este mutex protege as filas, os dados dos processos, as tabelas de páginas, as frames, o swap e os contadores. Por exemplo, escolher um processo e retirá-lo da ready queue acontece com o mutex adquirido. Isso impede que dois cores escolham o mesmo processo.

Escolhemos um único mutex porque algumas operações alteram várias estruturas ao mesmo tempo. É mais simples proteger essas alterações em conjunto. A desvantagem é que as threads têm de esperar pela sua vez para alterar os dados. Durante a espera que simula o tempo de CPU, o mutex fica livre.

Também usámos duas variáveis de condição. Estas permitem que uma thread espere até haver alguma alteração, em vez de estar sempre a repetir uma verificação.

| Condição | Para que serve |
|---|---|
| `ready_available` | Um core espera quando a ready queue está vazia. Quando entra um processo pronto, é avisado um core. |
| `state_changed` | Avisa as threads de comandos e bloqueios quando há uma alteração ou quando é preciso terminar o programa. |

O core verifica a fila dentro de um `while`. Isto é necessário porque, quando acorda, outro core pode já ter retirado o processo. A função `pthread_cond_wait` liberta o mutex enquanto a thread espera e volta a adquiri-lo quando ela acorda.

A thread de bloqueios espera até acabar o bloqueio mais próximo. Se não houver processos bloqueados, espera por um aviso. A thread de comandos verifica a chegada de pedidos em intervalos de até 10 ms, porque a chegada de dados à ligação não avisa diretamente uma variável de condição.

Uma alternativa seria usar vários mutexes, um para cada estrutura. Isso poderia permitir mais operações ao mesmo tempo, mas tornaria mais difícil coordenar alterações em várias filas. Outra opção seria um rwlock, que permite várias leituras ao mesmo tempo. Aqui, mesmo uma leitura de página altera o bit R e a informação do último acesso, pelo que optámos pelo mutex.

Ao terminar o programa com Ctrl+C, a thread principal avisa as restantes para terminarem e acorda as que estão à espera. Depois usa `pthread_join` para esperar pelo fim de todas. Só então liberta a memória e fecha a ligação do simulador.

## 4. Algoritmos usados

No escalonamento, o FIFO escolhe o primeiro processo da ready queue e deixa-o terminar o burst. O RR usa um time slice de 500 ms. Se o processo ainda não tiver terminado ao fim desse tempo, volta para o fim da fila.

O MLFQ tem três prioridades: 0, 1 e 2, sendo 0 a mais alta. Todos os processos começam na prioridade 0. Se gastarem os 500 ms sem terminar o burst, descem de prioridade, até ao nível 2. O time slice é igual nos três níveis e a prioridade mantém-se entre bursts. Uma tarefa de prioridade mais alta pode interromper outra de prioridade mais baixa. Nesse caso, a tarefa interrompida mantém o tempo que já gastou do seu time slice. A cada 5000 ms, o boost coloca os processos novamente na prioridade 0 e reinicia os seus time slices.

Na substituição de páginas usamos os cinco algoritmos:

| Algoritmo | Página que escolhe para sair |
|---|---|
| FIFO | A que entrou há mais tempo na RAM. |
| RANDOM | Uma página da RAM escolhida ao acaso. |
| LRU | A que está há mais tempo sem ser acedida. |
| NRU | Uma página com R=0; em empate, a que entrou há mais tempo. Se todas tiverem R=1, escolhe a mais antiga. |
| CLOCK | Percorre as páginas em círculo. Ao encontrar R=1, coloca-o a 0 e continua. Retira a primeira que encontrar com R=0. |

O NRU usado neste projeto limpa os bits R antes dos acessos 1, 5, 9, 13, etc., contando os acessos de todas as aplicações. Uma leitura coloca R=1. Uma escrita coloca R=1 e D=1. O bit D indica que a página foi modificada.

Quando sai uma página modificada, é feita uma cópia para o swap. Se for pedida novamente, há um page fault e essa cópia é trazida para a RAM. Uma página limpa que nunca foi guardada no swap pode sair sem swap-out. Neste simulador, o swap é representado por estruturas em memória, sem escrever páginas reais no disco.

O argumento `--vpages` define o número de páginas virtuais por aplicação e `--pframes` define as frames físicas partilhadas. Num page fault, `--threshold` indica quantas frames livres devem existir antes de carregar a página. Os algoritmos são escolhidos com `--sched` e `--vm`.

## 5. Cenários e resultados

O script `run.sh` inicia o simulador e lança as aplicações dos CSV ao mesmo tempo. No fim, espera pelas aplicações e termina o simulador que iniciou. O `demo.sh` tem um menu para escolher os algoritmos, os cores e os cenários.

O cenário `memoria.csv` usa a sequência 1,2,3,1,4,1. Com três frames, o FIFO faz 5 page faults e o LRU faz 4. A diferença é que o FIFO retira a página 1 quando entra a 4. O LRU retira a 2 e mantém a 1, permitindo um hit no último acesso.

O cenário `cpu` tem três aplicações com bursts de 1200, 800 e 600 ms. Permite observar vários cores a trabalhar, as interrupções do RR e as descidas de prioridade do MLFQ. O cenário `misto` junta CPU, bloqueios, leituras e escritas. O cenário `boost` tem uma aplicação longa para mostrar a reposição das prioridades ao fim de 5000 ms.

Os outputs mostram o core, o PID, o início e o fim dos bursts e os motivos das interrupções. Também mostram os hits, os page faults, as páginas retiradas, os bits R/D e as operações de swap. Os valores apresentados em `stats` são os totais de toda a simulação.

Passaram 83 testes automáticos. Foram verificadas as 15 combinações de escalonamento e memória com 1, 2 e 4 cores, além das interrupções, dos bloqueios, do boost e do encerramento do programa. Também verificámos que dois cores podem executar aplicações ao mesmo tempo e que a mesma aplicação não é executada em dois cores ao mesmo tempo.

A ordem das aplicações pode mudar entre execuções, porque as threads trabalham ao mesmo tempo. Os tempos reais também podem variar com a carga do computador. Por isso, para analisar os resultados, observamos as decisões registadas nos outputs e os tempos de CPU pedidos nos CSV.
