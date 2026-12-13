#ifndef QUEUE_H
#define QUEUE_H
#include "pcb.h"
#define MAX_CLIENTS 128
typedef struct queue_elem_st {
    pcb_t *pcb;
    struct queue_elem_st *next;
} queue_elem_t;
typedef struct {
    queue_elem_t *head;
    queue_elem_t *tail;
    size_t size;
} queue_t;

uint32_t now_ms(void);
void reset_time(void);
int enqueue_pcb(queue_t *q, pcb_t *task);
pcb_t *dequeue_pcb(queue_t *q);
queue_elem_t *remove_queue_elem(queue_t *q, queue_elem_t *elem);
#endif
