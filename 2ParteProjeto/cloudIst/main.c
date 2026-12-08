#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <signal.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <errno.h>

#include "parser.h"
#include "datacenter.h"
#include "../common/constants.h"
#include "../common/filesystem.h"
#include "datacenter_utils.h"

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

    int r1 = read_all(FIFO_file, req_pipe, MAX_PIPE_PATH_LENGTH);
    int r2 = (r1 == 1) ? read_all(FIFO_file, resp_pipe, MAX_PIPE_PATH_LENGTH) : r1;
    int r3 = (r2 == 1) ? read_all(FIFO_file, &client_id, sizeof(unsigned int)) : r2;
    if (r3 != 1) {
        if (r3 == 0) {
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

    handle_client(&dc, req_pipe, resp_pipe, client_id);    
    
    }
    close(FIFO_file);
    unlink(FIFO_regis);
    result = 0;

cleanup:
    // Stop the waiter and release Data Center resources on every exit path.
    datacenter_destroy(&dc);
    return result;
}