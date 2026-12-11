#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <signal.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <errno.h>
#include <pthread.h>

#include "parser.h"
#include "datacenter.h"
#include "../common/constants.h"
#include "../common/filesystem.h"
#include "datacenter_utils.h"

typedef struct {
    char req_pipe[MAX_PIPE_PATH_LENGTH];
    char resp_pipe[MAX_PIPE_PATH_LENGTH];
    unsigned int client_id;
    pid_t client_pid;
} SessionRequest;

typedef struct {
    SessionRequest *buffer;
    size_t capacity;
    size_t head;
    size_t tail;
    size_t count;
    int shutdown;
    pthread_mutex_t lock;
    pthread_cond_t not_full;
    pthread_cond_t not_empty;
} SessionQueue;

typedef struct {
    DataCenter *dc;
    SessionQueue *queue;
} WorkerArgs;

static int session_queue_init(SessionQueue *q, size_t capacity) {
    q->buffer = calloc(capacity, sizeof(SessionRequest));
    if (q->buffer == NULL){
        return 1;
    }

    q->capacity = capacity;
    q->head = 0;
    q->tail = 0;
    q->count = 0;
    q->shutdown = 0;

    if (pthread_mutex_init(&q->lock, NULL) != 0) {
        free(q->buffer);
        return 1;
    }
    if (pthread_cond_init(&q->not_full, NULL) != 0) {
        pthread_mutex_destroy(&q->lock);
        free(q->buffer);
        return 1;
    }
    if (pthread_cond_init8(&q->not_empty, NULL) != 0) {
        pthread_cond_destroy(&q->not_full);
        pthread_mutex_destroy(&q->lock);
        free(q->buffer);
        return 1;
    }
    return 0;
}

static void session_queue_shutdown(SessionQueue *q) {
    pthread_mutex_lock(&q->lock);
    q->shutdown = 1;
    pthread_cond_broadcast(&q->not_empty);
    pthread_cond_broadcast(&q->not_full);
    pthread_mutex_unlock(&q->lock);
}

static void session_queue_destroy(SessionQueue *q) {
    pthread_cond_destroy(&q->not_empty);
    pthread_cond_destroy(&q->not_full);
    pthread_mutex_destroy(&q->lock);
    free(q->buffer);
}

static int session_queue_push(SessionQueue *q, const SessionRequest *req) {
    pthread_mutex_lock(&q->lock);

    while(q->count == q->capacity && !q->shutdown) {
        pthread_cond_wait(&q->not_full, &q->lock);
    }

    if (q->shutdown) {
        pthread_mutex_unlock(&q->lock);
        return 1;
    }

    q->buffer[q->tail] = *req;
    q->tail = (q->tail + 1) % q->capacity;
    q->count++;

    pthread_cond_signal(&q->not_empty);
    pthread_mutex_unlock(&q->lock);
    return 0;

}

static int session_queue_pop(SessionQueue * q, SessionRequest *out) {
    pthread_mutex_lock(&q->lock);

    while (q->count == 0 && !q->shutdown) {
        pthread_cond_wait(&q->not_empty,&q->lock);
    }

    if (q->count == 0 && q->shutdown){
        pthread_mutex_unlock(&q->lock);
        return 1;
    }

    *out = q->buffer[q->head];
    q->head = (q->head + 1) % q->capacity;
    q->count--;

    pthread_cond_signal(&q->not_full);
    pthread_mutex_unlock(&q->lock);
    return 0;
}

static void *worker_theread(void * arg) {
    WorkerArgs *args = (WorkerArgs *)arg;

    while (1) {
        SessionRequest req;
        if (session_queue_pop(args->queue, &req) != 0) {
            break;
        }
        handle_client(args->dc, req.req_pipe, req.resp_pipe, req.client_id, req.client_pid);
    }

    return NULL;
}

int main(int argc, char **argv){
    DataCenter dc;
    if(datacenter_init(&dc)) {
       return 1;
    }

    int result = 1;
    if (argc != 8 ) {
        fprintf(stderr, "Usage: %s <servers> <ram> <disk> <cpus> <num_cores> <max_clients> <nome_do_FIFO_de_registo>\n", argv[0]);
        goto cleanup;
     }

    size_t servers;
    size_t ram;
    size_t disk;
    double cpu;
    size_t num_cores;
    size_t max_clients;
    char * FIFO_regis;

    if (parse_size_t_arg(argv[1], &servers) != 0 ||
            parse_size_t_arg(argv[2], &ram) != 0 ||
            parse_size_t_arg(argv[3], &disk) != 0 ||
            parse_double_arg(argv[4], &cpu) != 0 ||
            parse_size_t_arg(argv[5], &num_cores) != 0 ||
            parse_size_t_arg(argv[6], &max_clients) != 0 ||
            num_cores == 0 || max_clients == 0) {
        fprintf(stderr, "Invalid command line arguments.\n");
        goto cleanup;
    }

    if (strlen(argv[7]) == 0 || strlen(argv[7]) >= MAX_PIPE_PATH_LENGTH) {
        fprintf(stderr, "Invalid FIFO_regis name.\n");
        goto cleanup;
    }
    FIFO_regis = argv[7];

    Resources resources = {
    .ram = ram,
    .disk = disk,
    .cpu = cpu
    };

    if(datacenter_run(&dc, servers, &resources, num_cores) != 0){
        fprintf(stderr, "Failed to configure Data Center.\n");
        goto cleanup;
    }

    if (signal(SIGPIPE, SIG_IGN) == SIG_ERR){
        fprintf(stderr, "Failed to signal sigpipe.\n");
        goto cleanup;
    }
    if (unlink(FIFO_regis) != 0 && errno != ENOENT){
        fprintf(stderr, "Failed to remove old fifo.\n");
        goto cleanup;
    }
    if(mkfifo(FIFO_regis, 0666) != 0){
        fprintf(stderr, "Failed to make FIFO.\n");
        goto cleanup;
    }


    int FIFO_file = open(FIFO_regis, O_RDONLY);
    if (FIFO_file == -1){
        fprintf(stderr, "Failed to make FIFO.\n");
        unlink(FIFO_regis);
        goto cleanup;
    }

    SessionQueue queue;
    if (session_queue_init(&queue, max_clients) != 0) {
        fprintf(stderr, "Faild to initialize session queue.\n");
        close(FIFO_file);
        unlink(FIFO_regis);
        goto cleanup;
    }

    pthread_t *workers = calloc(max_clients, sizeof(pthread_t));
    if (workers == NULL){
        fprintf(stderr, "Faild to allocate worker theads.\n");
        session_queue_destroy(&queue);
        close(FIFO_file);
        unlink(FIFO_regis);
        goto cleanup;
    }

    WorkerArgs w_args = { .dc = &dc, .queue = &queue };
    size_t created_workers = 0;
    int spawn_err = 0;

    for (; created_workers < max_clients; created_workers++) {
        if (pthread_create(&workers[created_workers], NULL, worker_theread, &w_args) != 0) {
            fprintf(stderr, "Failed to create worker thread.\n");
            spawn_err = 1;
            break;
        }
    }
    
    if (spawn_err) {
        session_queue_shutdown(&queue);
        for (size_t i = 0; i < created_workers; i++) {
            pthread_join(workers[i], NULL);
        }
        free(workers);
        session_queue_destroy(&queue);
        close(FIFO_file);
        unlink(FIFO_regis);
        goto cleanup;
    }

    while (1){
        char buffer;
        int read_res = read_all(FIFO_file, &buffer, sizeof(char));

        if (read_res == 0){
            close(FIFO_file);
            FIFO_file = open(FIFO_regis, O_RDONLY);
            if (FIFO_file == -1){
                fprintf(stderr, "Failed to reopen FIFO.\n");
                break;
            }
            continue;
        }
        if (read_res < 0) {
            fprintf(stderr, "Error reading opcode from register pipe.\n");
            break;
        }
        if (buffer != (char)CONNECT) {
            fprintf(stderr, "Unexpected buffer %d on register pipe.\n", buffer);
            continue;
        }
    char req_pipe[MAX_PIPE_PATH_LENGTH];
    char resp_pipe[MAX_PIPE_PATH_LENGTH];
    unsigned int client_id;
    pid_t client_pid;

    int r1 = read_all(FIFO_file, req_pipe, MAX_PIPE_PATH_LENGTH);
    int r2 = (r1 == 1) ? read_all(FIFO_file, resp_pipe, MAX_PIPE_PATH_LENGTH) : r1;
    int r3 = (r2 == 1) ? read_all(FIFO_file, &client_id, sizeof(unsigned int)) : r2;
    int r4 = (r3 == 1) ? read_all(FIFO_file, &client_pid, sizeof(pid_t)) : r3;

    if (r4 != 1) {
        if (r4 == 0) {
            // Cliente fechou a meio da mensagem; reabrir FIFO para o próximo
            close(FIFO_file);
            FIFO_file = open(FIFO_regis, O_RDONLY);
            if (FIFO_file == -1) {
                perror("Failed to reopen register pipe");
                break;
            }
            continue;
        }
        fprintf(stderr, "Error reading CONNECT payload.\n");
        break;
    }

    // Garantia defensiva de terminação de string
    req_pipe[MAX_PIPE_PATH_LENGTH - 1] = '\0';
    resp_pipe[MAX_PIPE_PATH_LENGTH - 1] = '\0';

    SessionRequest req = {0};
    memcpy(req.req_pipe, req_pipe, MAX_PIPE_PATH_LENGTH);
    memcpy(req.resp_pipe, resp_pipe, MAX_PIPE_PATH_LENGTH);
    req.client_id = client_id;
    req.client_pid = client_pid;

    if (session_queue_push(&queue, &req) != 0){
        break;
    }
    
    }
    session_queue_shutdown(&queue);
    for (size_t i = 0; i < max_clients; i++){
        pthread_join(workers[i], NULL);
    }
    free(workers);
    session_queue_destroy(&queue);
    close(FIFO_file);
    unlink(FIFO_regis);
    result = 0;

cleanup:
    // Stop the waiter and release Data Center resources on every exit path.
    datacenter_destroy(&dc);
    return result;
}