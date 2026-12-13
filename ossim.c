#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>
#include "scheduler.h"
#include "virtmem.h"

typedef struct {
    pthread_mutex_t lock;
    pthread_cond_t ready_available;
    pthread_cond_t state_changed;
    queue_t commands, ready, blocked;
    pcb_t *clients;
    pcb_t **cpu_tasks;
    frame_table_t *memory;
    swap_hash_t swap;
    int server_fd, cores, vpages, stopping, client_count;
    uint32_t last_boost_ms;
} simulator_t;
typedef struct { simulator_t *sim; int core; } core_arg_t;

static void check_pthread(int result) {
    if (result) { fprintf(stderr, "pthread: %s\n", strerror(result)); exit(EXIT_FAILURE); }
}
static struct timespec deadline_after(uint64_t ms) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    t.tv_sec += (time_t)(ms / 1000);
    t.tv_nsec += (long)(ms % 1000) * 1000000L;
    if (t.tv_nsec >= 1000000000L) { t.tv_sec++; t.tv_nsec -= 1000000000L; }
    return t;
}
static void sleep_tick(uint32_t ms) {
    struct timespec t = {.tv_nsec = (long)ms * 1000000L};
    while (nanosleep(&t, &t) != 0 && errno == EINTR) {}
}

static int send_message(pcb_t *task, process_request_t type, uint32_t now) {
    msg_t message = {.pid = task->pid, .request = type, .time_ms = now};
    size_t sent = 0;
    while (sent < sizeof(message)) {
        ssize_t n = send(task->sockfd, (char *)&message + sent,
                         sizeof(message) - sent, MSG_NOSIGNAL);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return 0;
        sent += (size_t)n;
    }
    return 1;
}

static void close_client(simulator_t *sim, pcb_t *task) {
    pcb_t **link = &sim->clients;
    while (*link && *link != task) link = &(*link)->next_client;
    if (*link) *link = task->next_client;
    free_pages(sim->memory, &sim->swap, task);
    printf("[CLIENT] closed pid=%d time=%u\n", task->pid, now_ms());
    close(task->sockfd);
    free(task->page_table.ptes);
    free(task);
    sim->client_count--;
}

// Uma mensagem parcial fica guardada no PCB ate chegarem os restantes bytes.
static int receive_command(pcb_t *task) {
    while (task->received < sizeof(msg_t)) {
        ssize_t n = recv(task->sockfd, (char *)&task->incoming + task->received,
                         sizeof(msg_t) - task->received, MSG_DONTWAIT);
        if (n > 0) { task->received += (size_t)n; continue; }
        if (n < 0 && errno == EINTR) continue;
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return 0;
        return -1;
    }
    return 1;
}

static int valid_command(simulator_t *sim, pcb_t *task, msg_t *msg) {
    if (msg->pid <= 0 || (msg->request != PROCESS_REQUEST_RUN && msg->request != PROCESS_REQUEST_BLOCK)) return 0;
    if (task->pid && task->pid != msg->pid) return 0;
    for (pcb_t *p = sim->clients; p; p = p->next_client) {
        if (p != task && p->pid == msg->pid) return 0;
    }
    if (msg->pages.count > MAX_PAGES) return 0;
    if (msg->request == PROCESS_REQUEST_RUN) {
        for (uint32_t i = 0; i < msg->pages.count; i++) {
            int64_t vpn = msg->pages.ids[i];
            if (vpn < 0) vpn = -vpn;
            if (vpn < 1 || vpn > sim->vpages) return 0;
        }
    }
    return 1;
}

// So a command_worker aceita ligacoes e recebe RUN/BLOCK.
static void check_new_commands(simulator_t *sim, uint32_t now) {
    for (;;) {
        int fd = accept(sim->server_fd, NULL, NULL);
        if (fd < 0) {
            if (errno == EINTR) continue;
            if (errno != EAGAIN && errno != EWOULDBLOCK) perror("accept");
            break;
        }
        if (sim->client_count >= MAX_CLIENTS) { close(fd); continue; }
        pcb_t *task = calloc(1, sizeof(*task));
        if (!task || create_page_table(&task->page_table, sim->vpages) < 0) {
            free(task); close(fd); continue;
        }
        task->sockfd = fd;
        task->status = TASK_COMMAND;
        task->next_client = sim->clients;
        sim->clients = task;
        sim->client_count++;
        enqueue_pcb(&sim->commands, task);
    }
    queue_elem_t *it = sim->commands.head;
    while (it) {
        queue_elem_t *next = it->next;
        pcb_t *task = it->pcb;
        int result = receive_command(task);
        if (result == 0) { it = next; continue; }
        remove_queue_elem(&sim->commands, it);
        free(it);
        if (result < 0) { close_client(sim, task); it = next; continue; }
        msg_t *msg = &task->incoming;
        if (!valid_command(sim, task, msg)) {
            fprintf(stderr, "ERROR invalid command/pages pid=%d\n", msg->pid);
            close_client(sim, task); it = next; continue;
        }
        task->pid = msg->pid;
        if (!send_message(task, PROCESS_REQUEST_ACK, now)) {
            close_client(sim, task); it = next; continue;
        }
        task->received = 0;
        if (msg->request == PROCESS_REQUEST_RUN) {
            task->time_ms = msg->time_ms;
            task->ellapsed_time_ms = 0;
            task->slice_elapsed_ms = 0;
            task->arrival_ms = now;
            task->pages_served = 0;
            task->requested_pages = msg->pages;
            task->status = TASK_READY;
            enqueue_pcb(&sim->ready, task);
            printf("[COMMAND] RUN pid=%d cpu=%u pages=%u time=%u\n", task->pid, task->time_ms, task->requested_pages.count, now);
            pthread_cond_signal(&sim->ready_available);
        } else {
            task->block_until_ms = (uint64_t)now + msg->time_ms;
            task->status = TASK_BLOCKED;
            enqueue_pcb(&sim->blocked, task);
            printf("[BLOCK] begin pid=%d duration=%u time=%u\n", task->pid, msg->time_ms, now);
            pthread_cond_broadcast(&sim->state_changed);
        }
        it = next;
    }
}

static void check_blocked_queue(simulator_t *sim, uint32_t now) {
    queue_elem_t *it = sim->blocked.head;
    while (it) {
        queue_elem_t *next = it->next;
        pcb_t *task = it->pcb;
        if ((uint64_t)now >= task->block_until_ms) {
            remove_queue_elem(&sim->blocked, it);
            free(it);
            send_message(task, PROCESS_REQUEST_DONE, now);
            task->status = TASK_COMMAND;
            enqueue_pcb(&sim->commands, task);
            printf("[BLOCK] end pid=%d time=%u\n", task->pid, now);
            pthread_cond_broadcast(&sim->state_changed);
        }
        it = next;
    }
}

static void *command_worker(void *arg) {
    simulator_t *sim = arg;
    pthread_mutex_lock(&sim->lock);
    printf("[THREAD] command_worker tid=%lu\n", (unsigned long)pthread_self());
    while (!sim->stopping) {
        uint32_t now = now_ms();
        check_new_commands(sim, now);
        if (strcmp(get_sched_algo_str(), "MLFQ") == 0 && now - sim->last_boost_ms >= MLFQ_BOOST_MS) {
            boost_priorities(sim->clients);
            sim->last_boost_ms = now;
            printf("[MLFQ] BOOST time=%u\n", now);
        }
        struct timespec deadline = deadline_after(TICKS_MS);
        pthread_cond_timedwait(&sim->state_changed, &sim->lock, &deadline);
    }
    printf("[THREAD] command_worker stopped\n");
    pthread_mutex_unlock(&sim->lock);
    return NULL;
}

static void *block_worker(void *arg) {
    simulator_t *sim = arg;
    pthread_mutex_lock(&sim->lock);
    printf("[THREAD] block_worker tid=%lu\n", (unsigned long)pthread_self());
    while (!sim->stopping) {
        uint32_t now = now_ms();
        check_blocked_queue(sim, now);
        if (sim->stopping) break;
        if (!sim->blocked.head) {
            pthread_cond_wait(&sim->state_changed, &sim->lock);
        } else {
            uint64_t delay = UINT64_MAX;
            for (queue_elem_t *it = sim->blocked.head; it; it = it->next) {
                uint64_t remaining = it->pcb->block_until_ms > now ? it->pcb->block_until_ms - now : 0;
                if (remaining < delay) delay = remaining;
            }
            struct timespec deadline = deadline_after(delay);
            pthread_cond_timedwait(&sim->state_changed, &sim->lock, &deadline);
        }
    }
    printf("[THREAD] block_worker stopped\n");
    pthread_mutex_unlock(&sim->lock);
    return NULL;
}

static int handle_pages(simulator_t *sim, pcb_t *task, int core) {
    for (uint32_t i = 0; i < task->requested_pages.count; i++) {
        int value = task->requested_pages.ids[i];
        int vpn = value < 0 ? -value : value;
        printf("[CORE %d] PAGE pid=%d vpn=%d op=%s\n", core, task->pid, vpn, value < 0 ? "WRITE" : "READ");
        pte_t *pte = page_request(task, sim->memory, &sim->swap, vpn);
        if (!pte) return 0;
        pte->present = 1;
        pte->referenced = 1;
        if (value < 0) pte->dirty = 1;
        printf("[RAM]");
        for (int f = 0; f < sim->memory->num_pframes; f++) {
            frame_desc_t *frame = &sim->memory->frames[f];
            if (frame->pte) printf(" f%d=pid%d/p%u(R=%u,D=%u)", f, frame->pid,
                                   frame->vpn, frame->pte->referenced, frame->pte->dirty);
            else printf(" f%d=livre", f);
        }
        putchar('\n');
    }
    task->pages_served = 1;
    return 1;
}

static int higher_priority_ready(simulator_t *sim, pcb_t *task) {
    if (strcmp(get_sched_algo_str(), "MLFQ") != 0) return 0;
    for (queue_elem_t *it = sim->ready.head; it; it = it->next) {
        if (it->pcb->priority < task->priority) return 1;
    }
    return 0;
}

// O mutex e libertado durante a simulacao do CPU de cada core.
static void *core_worker(void *arg) {
    core_arg_t *worker = arg;
    simulator_t *sim = worker->sim;
    int core = worker->core;
    pthread_mutex_lock(&sim->lock);
    printf("[THREAD] core_worker core=%d tid=%lu\n", core, (unsigned long)pthread_self());
    while (!sim->stopping) {
        while (!sim->stopping && !sim->ready.head) {
            printf("[CORE %d] WAIT time=%u\n", core, now_ms());
            pthread_cond_wait(&sim->ready_available, &sim->lock);
        }
        if (sim->stopping) break;
        pcb_t *task = scheduler(&sim->ready);
        sim->cpu_tasks[core] = task;
        task->status = TASK_RUNNING;
        printf("[CORE %d] START pid=%d priority=%d remaining=%u time=%u\n", core, task->pid,
               task->priority, task->time_ms - task->ellapsed_time_ms, now_ms());
        if (!task->pages_served && !handle_pages(sim, task, core)) {
            fprintf(stderr, "ERROR page request failed pid=%d\n", task->pid);
            sim->cpu_tasks[core] = NULL;
            close_client(sim, task);
            continue;
        }
        while (!sim->stopping) {
            uint32_t remaining = task->time_ms - task->ellapsed_time_ms;
            if (remaining == 0) {
                printf("[CORE %d] DONE pid=%d consumed=%u time=%u\n", core, task->pid, task->ellapsed_time_ms, now_ms());
                send_message(task, PROCESS_REQUEST_DONE, now_ms());
                task->status = TASK_COMMAND;
                enqueue_pcb(&sim->commands, task);
                sim->cpu_tasks[core] = NULL;
                pthread_cond_broadcast(&sim->state_changed);
                break;
            }
            uint32_t step = remaining < TICKS_MS ? remaining : TICKS_MS;
            pthread_mutex_unlock(&sim->lock);
            sleep_tick(step);
            pthread_mutex_lock(&sim->lock);
            if (sim->stopping) break;
            task->ellapsed_time_ms += step;
            task->slice_elapsed_ms += step;
            if (task->ellapsed_time_ms < task->time_ms &&
                (slice_expired(task) || higher_priority_ready(sim, task))) {
                int expired = slice_expired(task);
                if (expired) { demote_task(task); task->slice_elapsed_ms = 0; }
                printf("[CORE %d] PREEMPT pid=%d reason=%s priority=%d remaining=%u time=%u\n",
                       core, task->pid, expired ? "QUANTUM" : "PRIORITY", task->priority,
                       task->time_ms - task->ellapsed_time_ms, now_ms());
                task->status = TASK_READY;
                enqueue_pcb(&sim->ready, task);
                sim->cpu_tasks[core] = NULL;
                pthread_cond_signal(&sim->ready_available);
                break;
            }
        }
    }
    printf("[THREAD] core_worker core=%d stopped\n", core);
    pthread_mutex_unlock(&sim->lock);
    return NULL;
}

static int parse_number(const char *text, int min, int max, int *out) {
    char *end;
    errno = 0;
    long value = strtol(text, &end, 10);
    if (errno || end == text || *end || value < min || value > max) return 0;
    *out = (int)value;
    return 1;
}
static int parse_args(int argc, char **argv, simulator_t *sim, int *frames, int *threshold) {
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--help") == 0) {
            puts("ossim --cores 1..64 --sched FIFO|RR|MLFQ --vm FIFO|RANDOM|LRU|NRU|CLOCK --vpages 1..60 --pframes N --threshold N");
            return 1;
        }
        if (i + 1 >= argc) return -1;
        const char *option = argv[i++];
        const char *value = argv[i];
        if (strcmp(option, "--cores") == 0) { if (!parse_number(value, 1, 64, &sim->cores)) return -1; }
        else if (strcmp(option, "--vpages") == 0) { if (!parse_number(value, 1, MAX_PAGES, &sim->vpages)) return -1; }
        else if (strcmp(option, "--pframes") == 0) { if (!parse_number(value, 1, INT_MAX, frames)) return -1; }
        else if (strcmp(option, "--threshold") == 0) { if (!parse_number(value, 1, INT_MAX, threshold)) return -1; }
        else if (strcmp(option, "--sched") == 0) { if (set_sched_algo(value) < 0) return -1; }
        else if (strcmp(option, "--vm") == 0) { if (set_eviction_algo(value) < 0) return -1; }
        else return -1;
    }
    return *threshold <= *frames ? 0 : -1;
}

static int setup_server_socket(void) {
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    struct sockaddr_un address = {.sun_family = AF_UNIX};
    snprintf(address.sun_path, sizeof(address.sun_path), "%s", SOCKET_PATH);
    struct stat status;
    if (lstat(SOCKET_PATH, &status) == 0) {
        if (!S_ISSOCK(status.st_mode) || connect(fd, (struct sockaddr *)&address, sizeof(address)) == 0 || errno != ECONNREFUSED) {
            fprintf(stderr, "Socket ocupado: termine o simulador anterior\n"); close(fd); return -1;
        }
        if (unlink(SOCKET_PATH) != 0) { close(fd); return -1; }
    }
    if (bind(fd, (struct sockaddr *)&address, sizeof(address)) < 0 || listen(fd, MAX_CLIENTS) < 0 ||
        fcntl(fd, F_SETFL, O_NONBLOCK) < 0) { perror("server socket"); close(fd); return -1; }
    return fd;
}

int main(int argc, char **argv) {
    setvbuf(stdout, NULL, _IOLBF, 0);
    simulator_t sim = {.cores = 1, .vpages = 16};
    int frames = 10, threshold = 1;
    int parsed = parse_args(argc, argv, &sim, &frames, &threshold);
    if (parsed > 0) return EXIT_SUCCESS;
    if (parsed < 0) { fprintf(stderr, "Invalid arguments. Try --help\n"); return EXIT_FAILURE; }
    sigset_t signals;
    sigemptyset(&signals); sigaddset(&signals, SIGINT); sigaddset(&signals, SIGTERM);
    check_pthread(pthread_sigmask(SIG_BLOCK, &signals, NULL));
    signal(SIGPIPE, SIG_IGN);
    sim.server_fd = setup_server_socket();
    if (sim.server_fd < 0) return EXIT_FAILURE;
    check_pthread(pthread_mutex_init(&sim.lock, NULL));
    pthread_condattr_t attr;
    check_pthread(pthread_condattr_init(&attr));
    check_pthread(pthread_condattr_setclock(&attr, CLOCK_MONOTONIC));
    check_pthread(pthread_cond_init(&sim.ready_available, &attr));
    check_pthread(pthread_cond_init(&sim.state_changed, &attr));
    check_pthread(pthread_condattr_destroy(&attr));
    sim.memory = create_frame_table(frames);
    sim.cpu_tasks = calloc((size_t)sim.cores, sizeof(*sim.cpu_tasks));
    pthread_t *cores = calloc((size_t)sim.cores, sizeof(*cores));
    core_arg_t *args = calloc((size_t)sim.cores, sizeof(*args));
    if (!sim.memory || !sim.cpu_tasks || !cores || !args) {
        fprintf(stderr, "Allocation failed\n");
        destroy_frame_table(sim.memory);
        free(sim.cpu_tasks); free(cores); free(args);
        close(sim.server_fd); unlink(SOCKET_PATH);
        pthread_cond_destroy(&sim.ready_available);
        pthread_cond_destroy(&sim.state_changed);
        pthread_mutex_destroy(&sim.lock);
        return EXIT_FAILURE;
    }
    sim.memory->min_free_frames = threshold;
    reset_time();
    printf("OSSIM cores=%d sched=%s vm=%s vpages=%d pframes=%d threshold=%d\n", sim.cores,
           get_sched_algo_str(), get_eviction_algo_str(), sim.vpages, frames, threshold);
    pthread_t command, block;
    check_pthread(pthread_create(&command, NULL, command_worker, &sim));
    check_pthread(pthread_create(&block, NULL, block_worker, &sim));
    for (int i = 0; i < sim.cores; i++) {
        args[i] = (core_arg_t){.sim = &sim, .core = i};
        check_pthread(pthread_create(&cores[i], NULL, core_worker, &args[i]));
    }
    puts("[READY] simulator listening on " SOCKET_PATH);
    int caught;
    check_pthread(sigwait(&signals, &caught));
    pthread_mutex_lock(&sim.lock);
    sim.stopping = 1;
    pthread_cond_broadcast(&sim.ready_available);
    pthread_cond_broadcast(&sim.state_changed);
    pthread_mutex_unlock(&sim.lock);
    check_pthread(pthread_join(command, NULL));
    check_pthread(pthread_join(block, NULL));
    for (int i = 0; i < sim.cores; i++) check_pthread(pthread_join(cores[i], NULL));
    while (sim.commands.head) dequeue_pcb(&sim.commands);
    while (sim.ready.head) dequeue_pcb(&sim.ready);
    while (sim.blocked.head) dequeue_pcb(&sim.blocked);
    while (sim.clients) close_client(&sim, sim.clients);
    close(sim.server_fd);
    unlink(SOCKET_PATH);
    destroy_swap(&sim.swap);
    destroy_frame_table(sim.memory);
    free(sim.cpu_tasks); free(cores); free(args);
    check_pthread(pthread_cond_destroy(&sim.ready_available));
    check_pthread(pthread_cond_destroy(&sim.state_changed));
    check_pthread(pthread_mutex_destroy(&sim.lock));
    printf("[SHUTDOWN] all threads joined signal=%d\n", caught);
    return EXIT_SUCCESS;
}
