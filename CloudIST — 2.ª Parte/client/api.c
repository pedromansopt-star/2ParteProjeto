#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <stdlib.h>
#include <unistd.h>
#include <stdint.h>
#include <time.h>
#include <errno.h>

#include "api.h"
#include "parser.h"
#include "filesystem.h"


static int req_fd = -1;
static int resp_fd = -1;
static char saved_req_pipe[MAX_PIPE_PATH_LENGTH];
static char saved_resp_pipe[MAX_PIPE_PATH_LENGTH];

// Copia uma string para um buffer de tamanho fixo garantindo padding com '\0'
static void copy_fixed_string(char *dst, const char *src, size_t size) {
    memset(dst, 0, size);
    if (src != NULL) {
        snprintf(dst, size, "%s", src);
    }
}

void pretty_print_cloud_specs(size_t num_servers, size_t ram, size_t disk, double cpus) {
    printf("╔══════════════════════════════════════════╗\n");
    printf("║         CloudIST - Connected!            ║\n");
    printf("╠══════════════════════════════════════════╣\n");
    printf("║                                          ║\n");
    printf("║  Servers       : %-24zu║\n", num_servers);
    printf("║  RAM / Server  : %-24zu║\n", ram);
    printf("║  Disk / Server : %-24zu║\n", disk);
    printf("║  CPUs / Server : %-24.2f║\n", cpus);
    printf("║                                          ║\n");
    printf("╚══════════════════════════════════════════╝\n");
    printf("\n");
}

char *convert_vm_state_to_string(VMState state) {
    switch (state) {
        case VM_STATE_RESERVED:   return "RESERVED";
        case VM_STATE_RUNNING:    return "RUNNING";
        case VM_STATE_TERMINATED: return "TERMINATED";
        default:                  return "UNKNOWN";
    }
}

void print_vm(char * vm_id, char * vm_type_id, size_t server_id, char vm_state) {
    printf("VM ID : %s | VM Type: %s | Server ID: %zu | State: %s\n",
                vm_id,
                vm_type_id,
                server_id,
                convert_vm_state_to_string((VMState) vm_state));
}

int cloudIst_connect (char const *req_pipe_path, char const
*resp_pipe_path, char const *server_pipe_path, unsigned int
client_id){

    if (req_pipe_path == NULL || resp_pipe_path == NULL || server_pipe_path == NULL) {
        return 1;
    }
    if (req_fd != -1 || resp_fd != -1) {
        return 1;
    }
    if (strlen(req_pipe_path) == 0 || strlen(resp_pipe_path) == 0 ||
        strlen(server_pipe_path) == 0 || strcmp(req_pipe_path, resp_pipe_path) == 0) {
        return 1;
    }
    if (strlen(req_pipe_path) >= MAX_PIPE_PATH_LENGTH || strlen(resp_pipe_path) >= MAX_PIPE_PATH_LENGTH) {
        return 1;
    }

    if (strlen(req_pipe_path) >= MAX_PIPE_PATH_LENGTH || strlen(resp_pipe_path) >= MAX_PIPE_PATH_LENGTH){
        return 1;
    }
    copy_fixed_string(saved_req_pipe, req_pipe_path, MAX_PIPE_PATH_LENGTH);
    copy_fixed_string(saved_resp_pipe, resp_pipe_path, MAX_PIPE_PATH_LENGTH);

    if (unlink(req_pipe_path) != 0 && errno != ENOENT){
        return 1;
    }
    if (mkfifo(req_pipe_path, 0666) != 0){
        return 1;
    }
    if (unlink(resp_pipe_path) != 0 && errno != ENOENT) {
        unlink(req_pipe_path);
        return 1;
    }
    if (mkfifo(resp_pipe_path, 0666) != 0){
        unlink(req_pipe_path);
        return 1;
    }
    
    pid_t client_pid = getpid();
    char connect_msg[sizeof(char) + MAX_PIPE_PATH_LENGTH + MAX_PIPE_PATH_LENGTH + sizeof(unsigned int) + sizeof(pid_t)];
    size_t offset = 0;

    connect_msg[offset++] = (char)CONNECT;
    memcpy(connect_msg + offset, saved_req_pipe, MAX_PIPE_PATH_LENGTH);
    offset += MAX_PIPE_PATH_LENGTH;
    memcpy(connect_msg + offset, saved_resp_pipe, MAX_PIPE_PATH_LENGTH);
    offset += MAX_PIPE_PATH_LENGTH;
    memcpy(connect_msg + offset, &client_id, sizeof(unsigned int));
    offset += sizeof(unsigned int);
    memcpy(connect_msg + offset, &client_pid, sizeof(pid_t));
    offset += sizeof(pid_t);

    int server_fd = open(server_pipe_path, O_WRONLY);
    if (server_fd == -1){
        unlink(req_pipe_path);
        unlink(resp_pipe_path);
        return 1;
    }

    int write_ok = write_all(server_fd, connect_msg, offset);
    close(server_fd);
    if (write_ok != 1){
        unlink(req_pipe_path);
        unlink(resp_pipe_path);
        return 1;
    }

    req_fd = open(req_pipe_path, O_WRONLY);
    if (req_fd == -1){
        unlink(req_pipe_path);
        unlink(resp_pipe_path);
        return 1;
    }

    resp_fd = open(resp_pipe_path, O_RDONLY);
    if (resp_fd == -1) {
        close(req_fd);
        req_fd = -1;
        unlink(req_pipe_path);
        unlink(resp_pipe_path);
        return 1;
    }

    char result = 1;
    size_t num_servers = 0, ram = 0, disk = 0;
    double cpus = 0.0;

    if (read_all(resp_fd, &result, sizeof(char)) != 1
    || read_all(resp_fd, &num_servers, sizeof(size_t)) != 1
    || read_all(resp_fd, &ram, sizeof(size_t)) != 1
    || read_all(resp_fd, &disk, sizeof(size_t)) != 1
    || read_all(resp_fd, &cpus, sizeof(double)) != 1
    || result != 0) {
        close(req_fd);
        close(resp_fd);
        req_fd = -1;
        resp_fd = -1;
        unlink(req_pipe_path);
        unlink(resp_pipe_path);
        return 1;
    }

    pretty_print_cloud_specs(num_servers, ram, disk, cpus);
    return 0;
}

int cloudIst_disconnect(void){

    if (req_fd == -1 || resp_fd == -1) {
        return 1;
    }
    int ret = 0;
    char disconnect = (char)DISCONNECT;
    if (write_all(req_fd, &disconnect, sizeof(char)) != 1){
        ret = 1;
    }
    
    // Fecha e limpa sempre os recursos locais mesmo se envio falhar
    if (close(req_fd) != 0){
        ret = 1;
    }
    if (close(resp_fd) != 0){
        ret = 1;
    }

    req_fd = -1;
    resp_fd = -1;
    
    if (unlink(saved_req_pipe) != 0 && errno != ENOENT){
        ret = 1;
    }
    if (unlink(saved_resp_pipe) != 0 && errno != ENOENT){
        ret = 1;
    }


    
    return ret;
}

int cloudIst_define(VMType vm_type) {
    char define = (char)DEFINE;
    char id_buf[MAX_STRING_SIZE];
    char input_buf[MAX_PATH_SIZE];
    char exec_buf[MAX_PATH_SIZE];
    
    copy_fixed_string(id_buf, vm_type.id, MAX_STRING_SIZE);
    copy_fixed_string(input_buf, vm_type.input_folder, MAX_PATH_SIZE);
    copy_fixed_string(exec_buf, vm_type.exec_path, MAX_PATH_SIZE);

    if (write_all(req_fd, &define, sizeof(char)) != 1 ||
    write_all(req_fd, id_buf, MAX_STRING_SIZE) != 1 ||
    write_all(req_fd, input_buf, MAX_PATH_SIZE) != 1 ||
    write_all(req_fd, exec_buf, MAX_PATH_SIZE) != 1 ||
    write_all(req_fd, &vm_type.required.ram, sizeof(size_t)) != 1 ||
    write_all(req_fd, &vm_type.required.disk, sizeof(size_t)) != 1 ||
    write_all(req_fd, &vm_type.required.cpu, sizeof(double)) != 1 ) {
        return 1;
    }

    char result = 1;
    if (read_all(resp_fd, &result, sizeof(char)) != 1){
        return 1;
    }
    return (result == 0) ? 0 : 1;
}

int cloudIst_reserve(Reservation reservation) {
    char reserve = (char)RESERVE;
    char res_id_buf[MAX_STRING_SIZE];
    copy_fixed_string(res_id_buf, reservation.id, MAX_STRING_SIZE);

    if (write_all(req_fd, &reserve, sizeof(char)) != 1 ||
    write_all(req_fd, res_id_buf, MAX_STRING_SIZE) != 1 ||
    write_all(req_fd, &reservation.timeout, sizeof(unsigned int)) != 1 ||
    write_all(req_fd, &reservation.items_count, sizeof(size_t)) != 1){
        return 1;
    }

    for (size_t i = 0; i < reservation.items_count; i++){
        char vm_type_buf[MAX_STRING_SIZE];
        copy_fixed_string(vm_type_buf, reservation.items[i].vm_type_id,MAX_STRING_SIZE);

        if (write_all(req_fd, vm_type_buf, MAX_STRING_SIZE) != 1 ||
        write_all(req_fd, &reservation.items[i].amount, sizeof(size_t)) != 1 ||
        write_all(req_fd, &reservation.items[i].server_id, sizeof(size_t)) != 1) {
            return 1;
        }
    }

    char result = 1;
    if (read_all(resp_fd, &result, sizeof(char)) != 1){
        return 1;
    }

    return (result == 0) ? 0 : 1;

}

int cloudIst_run(char *reservation_id) {
    char exe = (char)EXE;
    char res_id_buf[MAX_STRING_SIZE];
    copy_fixed_string(res_id_buf, reservation_id, MAX_STRING_SIZE);

    if (write_all(req_fd, &exe, sizeof(char)) != 1 ||
    write_all(req_fd, res_id_buf, MAX_STRING_SIZE) != 1) {
        return 1;
    }

    char result = 1;
    if (read_all(resp_fd, &result, sizeof(char)) != 1){
        return 1;
    }

    return (result == 0) ? 0 : 1;
}

int cloudIst_list_vms() {
    char list = (char)LIST;
    if (write_all(req_fd, &list, sizeof(char)) !=1){
        return 1;
    }

    char result = 1;
    size_t num_vms = 0;
    if (read_all(resp_fd, &result, sizeof(char)) != 1 ||
    read_all(resp_fd, &num_vms, sizeof(size_t)) != 1 ||
    result != 0) {
        return 1;
    }

    for (size_t i = 0; i <num_vms; i++) {
        char vm_id[MAX_VM_ID_STRING];
        char vm_type_id[MAX_STRING_SIZE];
        int vm_client_id = 0;
        size_t server_id = 0;
        char vm_state = 0;

        if (read_all(resp_fd, vm_id, MAX_VM_ID_STRING) != 1 ||
        read_all(resp_fd, vm_type_id, MAX_STRING_SIZE) != 1 ||
        read_all(resp_fd, &vm_client_id, sizeof(int)) != 1 ||
        read_all(resp_fd, &server_id, sizeof(size_t)) != 1 ||
        read_all(resp_fd, &vm_state, sizeof(char)) != 1) {
            return 1;
        }

        vm_id[MAX_VM_ID_STRING - 1] = '\0';
        vm_type_id[MAX_STRING_SIZE - 1] = '\0';
        print_vm(vm_id, vm_type_id, server_id, vm_state);
    }
    return 0;
}


int send_command(ParsedCommand *cmd) {

    switch (cmd->type) {
        case CMD_DEFINE:
            if (cloudIst_define(cmd->data.vmtype)) {
                fprintf(stderr, "Error defining VM type %s\n", cmd->data.vmtype.id);
            } else {
                fprintf(stdout, "Defined VM %s\n", cmd->data.vmtype.id);
            }
            break;

        case CMD_RESERVE:
            if (cloudIst_reserve(cmd->data.reservation)) {
                fprintf(stderr, "Error making reservation %s\n", cmd->data.reservation.id);
            } else {
                fprintf(stdout, "Reserved %s\n", cmd->data.reservation.id);
            }
            break;

        case CMD_EXECUTE:
            if (cloudIst_run(cmd->data.id)) {
                fprintf(stderr, "Failed to execute reservation %s.\n", cmd->data.id);
            } else {
                printf("Running reservation %s\n", cmd->data.id);
            }
            break;

        case CMD_LIST:
            if (cloudIst_list_vms()) {
                fprintf(stderr, "Failed to list VMs.\n");
            } else {
                printf("show list");
            }
            break;

        case CMD_WAIT:
            if (cmd->data.delay > 0) {
                printf("Waiting...\n");
                struct timespec delay = {
                    .tv_sec = (time_t)(cmd->data.delay / 1000U),
                    .tv_nsec = (long)(cmd->data.delay % 1000U) * 1000000L
                };
                nanosleep(&delay, NULL);
            }
            break;
            
        case CMD_EMPTY:
            break;

        case CMD_HELP: 
            break;

        case CMD_INVALID:
            return 1;

        case EOC:
            return 1;

    }

    return 0;
}