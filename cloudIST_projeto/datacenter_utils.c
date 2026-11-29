#include "datacenter_utils.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/wait.h>
#include <sys/resource.h>

VMType *VMType_exists(DataCenter *dc, const char* type_id){
	for(size_t i = 0; i < dc->num_vm_types; i++){
		if(strncmp(type_id, dc->vm_types[i].id, MAX_STRING_SIZE) == 0){
			return &dc->vm_types[i];
		}
	}
	return NULL;
}

/**
 * Checks if a reservation with the given id already exists in the Data Center.
 * 
 * @param dc Pointer to Data Center.
 * @param reservation_id Id of the reservation being checked.
 * 
 * @return 1 if the reservation exists.
 * @return 0 if the reservation does not exist.
 */	
static int reservation_exists(DataCenter *dc, const char* reservation_id){
	for(size_t i = 0; i < dc->num_reservations; i++){
		if(strncmp(reservation_id, dc->reservations[i].id, MAX_STRING_SIZE) == 0){
			return 1;
		}
	}
	return 0;
}

int reservation_validate(DataCenter *dc, Reservation *reservation) {
	if(reservation_exists(dc, reservation->id)){
		fprintf(stderr, "Reservation with id %s already exists.\n", reservation->id);
		return 1;
	}

	Resources available[dc->num_servers];
	size_t hosted_count[dc->num_servers];
	size_t vms_count = 0;

	/* Copy current server resources and hosted_vms so we can simulate the allocation. */
	for (size_t i = 0; i < dc->num_servers; i++) {
		available[i] = dc->servers[i].available;
		hosted_count[i] = dc->servers[i].num_hosted_vms;
	}

	for (size_t i = 0; i < reservation->items_count; i++) {
		ReservationItem *item = &reservation->items[i];

		if (item->amount == 0) {
			fprintf(stderr, "Reservation item must request at least one VM.\n");
			return 1;
		}

		VMType *vm_type = VMType_exists(dc, item->vm_type_id);

		if(vm_type == NULL){
			fprintf(stderr, "VM of type %s does not exist\n", item->vm_type_id);
			return 1;
		}

		if (item->server_id == 0 || item->server_id > dc->num_servers) {
			fprintf(stderr, "Invalid server in reservation.\n");
			return 1;
		}

		for (size_t j = 0; j < item->amount; j++) {
			if(vms_count >= MAX_RESERVATION_VMS){
				fprintf(stderr, "Reached max of VMS for a reservation.\n");
				return 1;
			}
			
			if (hosted_count[item->server_id - 1] >= MAX_HOSTED_VMS) {
        fprintf(stderr,
                "Server \"%zu\" reached the maximum number of hosted VMs.\n",
                item->server_id);
        return 1;
    	}

			if (!resources_can_fit(available[item->server_id-1], vm_type->required)) {
				fprintf(stderr, "Server \"%zu\" does not have enough resources.\n", item->server_id);
				return 1;
			}

			resources_sub(&available[item->server_id-1], vm_type->required);
			hosted_count[item->server_id-1]++;
			vms_count++; // One VM "reserved"
		}

		// Attach vm_type to item for later use.
		item->vm_type = vm_type;
	}

	return 0;
}

/**
 * Rolls back the changes made by a reservation operation.
 * 
 * @param reservation Pointer to the reservation being rolled back.
 * @param initial_vms Number of VMs that existed before the operation.
 */
static void reservation_rollback(Reservation *reservation, size_t initial_vms){
	while (reservation->num_vms > initial_vms) {
		VM *vm = reservation->vms[reservation->num_vms - 1];

		Server *server = vm->server;

		// Restore resources
		resources_add(&server->available, vm->type->required);

		// Remove VM from server hosted list
		server->num_hosted_vms--;

		server->hosted_vms[server->num_hosted_vms] = NULL;

		// Remove VM from reservation
		reservation->num_vms--;

		reservation->vms[reservation->num_vms] = NULL;

		free(vm);
	}
}

int reservation_commit(DataCenter *dc, Reservation *reservation){
	// Keep track of how many vms existed before.
	size_t initial_vms = reservation->num_vms;

	for (size_t i = 0; i < reservation->items_count; i++) {
		ReservationItem *item = &reservation->items[i];
		Server *server = &dc->servers[item->server_id - 1];

		for (size_t j = 0; j < item->amount; j++) {
			VM *new_vm = calloc(1, sizeof(VM));
			if (new_vm == NULL) {
				fprintf(stderr, "Failed to allocate VM.\n");
				reservation_rollback(reservation, initial_vms);
				return 1;
			}

			snprintf(new_vm->id,
				MAX_VM_ID_STRING,
				"%s_%zu",
				reservation->id,
				reservation->num_vms + 1
			);

			new_vm->type = item->vm_type;
			new_vm->server = server;
			new_vm->state = VM_STATE_RESERVED;

			resources_sub(&server->available, item->vm_type->required);

			server->hosted_vms[server->num_hosted_vms++] = new_vm;
			reservation->vms[reservation->num_vms++] = new_vm;
		}
	}

	reservation->state = RES_STATE_PENDING;

	return 0;
}

Reservation *find_pending_reservation(DataCenter *dc, const char *reservation_id) {
	Reservation *res = NULL;

	for (size_t i = 0; i < dc->num_reservations; i++) {
		if (strcmp(dc->reservations[i].id, reservation_id) == 0) {
			res = &dc->reservations[i];
			break;
		}
	}

	if (!res) {
		fprintf(stderr, "Reservation ID %s not found.\n", reservation_id);
		return NULL;
	}

	if (res->state != RES_STATE_PENDING) {
		fprintf(stderr, "Reservation ID %s is not in a pending state.\n", reservation_id);
		return NULL;
	}

	return res;
}

void reservation_destroy(DataCenter *dc, Reservation *reservation) {
	// Free every VM belonging to the reservation.
	pthread_mutex_lock(&dc->reservations_lock); //
	for (size_t i = 0; i < reservation->num_vms; i++) {
		VM *vm = reservation->vms[i];
		Server *server = vm->server;

		pthread_mutex_lock(&server->lock);

		// Return the VM resources back to the hosting server.
		resources_add(&server->available, vm->type->required);

		// Remove the VM from the server's hosted VM list.
		for (size_t j = 0; j < server->num_hosted_vms; j++) {
			if (server->hosted_vms[j] == vm) {
				// Shift the remaining VMs one position to the left.
				memmove(&server->hosted_vms[j],
								&server->hosted_vms[j + 1],
								(server->num_hosted_vms - j - 1) * sizeof(VM *));

				server->num_hosted_vms--;
				break;
			}
		}

		pthread_mutex_unlock(&server->lock);

		free(vm);
		reservation->vms[i] = NULL;
	}

	reservation->num_vms = 0;

	// Find the reservation inside the Data Center reservation list.
	size_t idx;
	for (idx = 0; idx < dc->num_reservations; idx++) {
			if (&dc->reservations[idx] == reservation)
				break;
	}

	// Reservation not found (should never happen).
	if (idx == dc->num_reservations) {
		pthread_mutex_unlock(&dc->reservations_lock); // necessario para evitar deadlock improvavel
		return;
	}

	// Remove the reservation by shifting the remaining ones.
	memmove(&dc->reservations[idx],
					&dc->reservations[idx + 1],
					(dc->num_reservations - idx - 1) * sizeof(Reservation));

	dc->num_reservations--;
	pthread_mutex_unlock(&dc->reservations_lock);
}

void spawn_vm_child(VM *vm, const char *path_dir, int cpu_perc) {
	chdir(path_dir);
	struct rlimit lim;
	lim.rlim_cur = vm->type->required.ram << 30; 
	lim.rlim_max = vm->type->required.ram << 30; 
	setrlimit(RLIMIT_AS, &lim);
	lim.rlim_cur = vm->type->required.disk << 30;
	lim.rlim_max = vm->type->required.disk << 30; 
	setrlimit(RLIMIT_FSIZE, &lim);
	char cpu_str[16];
	snprintf(cpu_str, sizeof(cpu_str), "%d", cpu_perc);
	execlp("cpulimit", "cpulimit", "-q", "-f", "-l", cpu_str , "--", vm->type->exec_path, NULL);
    perror("execlp");
    exit(EXIT_FAILURE);
}

static int vm_folder_path(const Reservation *res, const VM *vm, char *buffer, size_t size_buffer){
	int n = snprintf(buffer, size_buffer, "/tmp/CloudIST/%s/%s", res->id, vm->id);

	if (n<0 || (size_t)n >= size_buffer){
		return 1;
 	}
	return 0;
}

static int vm_prepare_folder(const Reservation *res, const VM *vm) {
	char dst[MAX_PATH_SIZE];

	if (vm_folder_path(res, vm, dst, sizeof(dst)) != 0){
		return 1;
	}

	return copy_dir(vm->type->input_folder, dst);
}

int spawn_all_vms(Reservation *res, DataCenter *dc) {
	for (size_t i = 0; i < res->num_vms; i++) {
		VM *vm = res->vms[i];

	char folder[MAX_PATH_SIZE];
	if (vm_folder_path(res, vm, folder, sizeof(folder)) != 0) {
		fprintf(stderr, "Path too long for VM %s.\n", vm->id);
		return 1;
	}

	if (vm_prepare_folder(res, vm) != 0) {
		fprintf(stderr, "Failed to prepare folder for VM %s.\n", vm->id);
		return 1;
	}
	int perc = cpu_perc(dc, vm);
	pid_t childPid; 
    switch (childPid = fork()) {
    case -1: /* error */
        perror("fork");
        exit(EXIT_FAILURE);
    case 0: /* child */
		spawn_vm_child(vm, folder, perc);
		exit(EXIT_FAILURE);
    default: /* parent */
		vm->pid = childPid;
		vm->state = VM_STATE_RUNNING;
        break;
    } 
    }
	return 0;
}

void wait_for_all_vms(Reservation *res) {
	for (size_t i = 0; i < res->num_vms; i++) {
		// TODO: IMPLEMENT WAITING FOR VM

		res->vms[i]->state = VM_STATE_TERMINATED;
	}
}

const char *vm_state_to_string(VMState state) {
    switch (state) {
        case VM_STATE_RESERVED:   return "RESERVED";
        case VM_STATE_RUNNING:    return "RUNNING";
        case VM_STATE_TERMINATED: return "TERMINATED";
        default:                  return "UNKNOWN";
    }
}

const char *res_state_to_string(ReservationState state) {
    switch (state) {
			case RES_STATE_PENDING:  return "PENDING";
			case RES_STATE_RUNNING:  return "RUNNING";
			case RES_STATE_FINISHED: return "FINISHED";
			default:                 return "UNKNOWN";
    }
}

void datacenter_clean_check(DataCenter *dc){
	pthread_mutex_lock(&dc->reservations_lock);
	for (size_t i = 0; i < dc->num_reservations;){
		Reservation *res = &dc->reservations[i];
		if (res->state != RES_STATE_RUNNING){
			i++;
			continue;
		}
		for (size_t k = 0; k < res->num_vms; ){
			VM *vm = res->vms[k];
			if (vm->state == VM_STATE_RUNNING){
				int status;
				pid_t ret = waitpid(vm->pid, &status, WNOHANG);
				if(ret>0){
					Server *server = vm->server;
					// Trancar servidor para poder repor recursos
					pthread_mutex_lock(&server->lock);
					resources_add(&server->available, vm->type->required);
					for (size_t j = 0; j < server->num_hosted_vms;j++){
						if(server->hosted_vms[j] == vm){
							memmove(&server->hosted_vms[j], &server->hosted_vms[j + 1], (server->num_hosted_vms - j - 1) * sizeof(VM *));
							server->num_hosted_vms--;
							break;
						}
					}
					pthread_mutex_unlock(&server->lock);
					free(vm);
					memmove(&res->vms[k], &res->vms[k + 1], (res -> num_vms - k - 1) * sizeof(VM *));
					res->num_vms--;
					continue;
				}
			}
			k++;
		}
		        // Se todas as VMs desta reserva já terminaram, apaga o registo da reserva
        if (res->num_vms == 0) {
            memmove(&dc->reservations[i],
                    &dc->reservations[i + 1],
                    (dc->num_reservations - i - 1) * sizeof(Reservation));
            dc->num_reservations--;

            // Não incrementamos i porque a reserva seguinte deslizou para esta posição
            continue;
        }
		i++;
	}
	pthread_mutex_unlock(&dc->reservations_lock);
}

int cpu_perc(DataCenter *dc, VM *vm){
	double vcpus = vm->type->required.cpu;
	double cpus = vm->server->total.cpu;
	double n_server = (double)dc->num_servers;
	double local_cores = (double)dc->local_cores;
	if (n_server >= 1){
		double cpu_limit = (100*vcpus*local_cores/(cpus*n_server))+ 0.5;
		if (cpu_limit > 100*local_cores){
			return -1;
		}
		return (int)cpu_limit;
	}
	return -1;
}
