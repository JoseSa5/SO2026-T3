#ifndef SCHEDULER_H
#define SCHEDULER_H
#include "queue.h"
#define TIME_SLICE_MS 500
#define MLFQ_LEVELS 3
#define MLFQ_BOOST_MS 5000
typedef enum { CPU_FIFO, CPU_RR, CPU_MLFQ } sched_algo_en;
int set_sched_algo(const char *name);
const char *get_sched_algo_str(void);
pcb_t *scheduler(queue_t *ready);
int slice_expired(pcb_t *task);
void demote_task(pcb_t *task);
void boost_priorities(pcb_t *clients);
#endif
