#ifndef PCB_H
#define PCB_H
#include <stddef.h>
#include <stdint.h>
#include "msg.h"
#include "virtmem_types.h"

typedef enum { TASK_COMMAND, TASK_READY, TASK_RUNNING, TASK_BLOCKED } task_status_en;
typedef struct pcb_st {
    int32_t pid;
    int sockfd;
    task_status_en status;
    uint32_t time_ms;
    uint32_t ellapsed_time_ms;
    uint32_t slice_elapsed_ms;
    uint32_t arrival_ms;
    uint64_t block_until_ms;
    int priority;
    int pages_served;
    page_info_t requested_pages;
    page_table_t page_table;
    msg_t incoming;
    size_t received;
    struct pcb_st *next_client;
} pcb_t;
#endif
