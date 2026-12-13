#include "scheduler.h"
#include <stdlib.h>
#include <strings.h>
static const char *names[] = {"FIFO", "RR", "MLFQ"};
static sched_algo_en algorithm = CPU_FIFO;
int set_sched_algo(const char *name) {
    for (int i = 0; i < 3; i++) {
        if (strcasecmp(name, names[i]) == 0) { algorithm = i; return i; }
    }
    return -1;
}
const char *get_sched_algo_str(void) { return names[algorithm]; }

// FIFO e RR usam a cabeca; MLFQ escolhe a prioridade mais alta.
pcb_t *scheduler(queue_t *ready) {
    if (algorithm != CPU_MLFQ) return dequeue_pcb(ready);
    queue_elem_t *best = ready->head;
    if (!best) return NULL;
    for (queue_elem_t *it = best->next; it; it = it->next) {
        if (it->pcb->priority < best->pcb->priority) best = it;
    }
    pcb_t *task = best->pcb;
    remove_queue_elem(ready, best);
    free(best);
    return task;
}
int slice_expired(pcb_t *task) {
    return algorithm != CPU_FIFO && task->slice_elapsed_ms >= TIME_SLICE_MS;
}
void demote_task(pcb_t *task) {
    if (algorithm == CPU_MLFQ && task->priority < MLFQ_LEVELS - 1) task->priority++;
}
void boost_priorities(pcb_t *clients) {
    if (algorithm != CPU_MLFQ) return;
    for (pcb_t *p = clients; p; p = p->next_client) {
        p->priority = 0;
        p->slice_elapsed_ms = 0;
    }
}
