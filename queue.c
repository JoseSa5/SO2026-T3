#include "queue.h"
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

static uint64_t start_time_ms;
static uint64_t monotonic_ms(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) {
        perror("clock_gettime");
        exit(EXIT_FAILURE);
    }
    return (uint64_t)ts.tv_sec * 1000 + (uint64_t)ts.tv_nsec / 1000000;
}
void reset_time(void) { start_time_ms = monotonic_ms(); }
uint32_t now_ms(void) { return (uint32_t)(monotonic_ms() - start_time_ms); }

// Estas operacoes sao chamadas com o mutex do simulador adquirido.
int enqueue_pcb(queue_t *q, pcb_t *task) {
    queue_elem_t *node = malloc(sizeof(*node));
    if (!node) { perror("malloc queue"); exit(EXIT_FAILURE); }
    node->pcb = task;
    node->next = NULL;
    if (q->tail) q->tail->next = node;
    else q->head = node;
    q->tail = node;
    q->size++;
    return 1;
}
pcb_t *dequeue_pcb(queue_t *q) {
    if (!q || !q->head) return NULL;
    queue_elem_t *node = q->head;
    pcb_t *task = node->pcb;
    q->head = node->next;
    if (!q->head) q->tail = NULL;
    q->size--;
    free(node);
    return task;
}
queue_elem_t *remove_queue_elem(queue_t *q, queue_elem_t *elem) {
    queue_elem_t *previous = NULL;
    for (queue_elem_t *it = q->head; it; it = it->next) {
        if (it == elem) {
            if (previous) previous->next = it->next;
            else q->head = it->next;
            if (q->tail == it) q->tail = previous;
            q->size--;
            return it;
        }
        previous = it;
    }
    return NULL;
}
