#include "datacenter.h"
#include "datacenter_utils.h"

#include <stdio.h>
#include <time.h>
#include <stdlib.h>
#include <string.h>

void datacenter_init(DataCenter *dc) {
  dc->servers = NULL;
  dc->num_servers = 0;

  dc->num_vm_types = 0;

  dc->num_reservations = 0;

  dc->configured = 0;
}

void datacenter_destroy(DataCenter *dc) {
  for (size_t i = 0; i < dc->num_servers; i++) {
    pthread_mutex_destroy(&dc->servers[i].lock);
    for(size_t j = 0; j < dc->servers[i].num_hosted_vms; j++){
      free(dc->servers[i].hosted_vms[j]);
    }
  }
  free(dc->servers);

  pthread_mutex_destroy(&dc->vm_types_lock);
  pthread_mutex_destroy(&dc->reservations_lock);
}

int datacenter_configure(DataCenter *dc, size_t num_servers, Resources *resources, size_t local_cores){
  if(dc->configured){
    fprintf(stderr, "Data Center is already configured!\n");
    return 1;
  }

  if (num_servers == 0 || resources->ram == 0 || resources->disk == 0 || resources->cpu <= 0.0) {
    fprintf(stderr, "Invalid configuration values.\n");
    return 1;
  }

  dc->servers = (Server*)malloc(num_servers*sizeof(Server));

  if(dc->servers == NULL){
    fprintf(stderr, "Failed to allocate memory for servers.\n");
    return 1;
  }

  pthread_mutex_init(&dc->vm_types_lock, NULL);
  pthread_mutex_init(&dc->reservations_lock, NULL);

  for (size_t i = 0; i < num_servers; i++) {
    pthread_mutex_init(&dc->servers[i].lock, NULL);
    dc->servers[i].id = i+1;
    dc->servers[i].total = *resources;
    dc->servers[i].available = *resources;
    dc->servers[i].num_hosted_vms = 0;
  }
  dc->local_cores = local_cores;
  dc->num_servers = num_servers;
  dc->configured = 1;

  return 0;
}

int datacenter_define_VM(DataCenter *dc, VMType *type){
  if (!dc->configured) {
    fprintf(stderr, "Data Center needs to be configured!\n");
    return 1;
  }
  
  if (!file_exists(type->exec_path)) {
    fprintf(stderr, "Invalid executable path.\n");
    return 1;
  }

  if (!path_exists(type->input_folder)) {
    fprintf(stderr, "Invalid input folder.\n");
    return 1;
  }

  char abs_exec[MAX_PATH_SIZE];
  if (absolute_path(type->exec_path, abs_exec, sizeof(abs_exec)) != 0) {
    fprintf(stderr, "Could not resolve executable path.\n");
    return 1;
  }
  strcpy(type->exec_path, abs_exec);              

  pthread_mutex_lock(&dc->vm_types_lock);           //apenas trancar condições que afetam Vm diretamente

  if(dc->num_vm_types >= MAX_VM_TYPES){
    fprintf(stderr, "Maximum of VM types reached.\n");
    pthread_mutex_unlock(&dc->vm_types_lock);
    return 1;
  }
  
  if(VMType_exists(dc, type->id) != NULL){
    fprintf(stderr, "VM type with id %s already exists.\n", type->id);
    pthread_mutex_unlock(&dc->vm_types_lock);
    return 1;
  }
  
  dc->vm_types[dc->num_vm_types++] = *type;
  pthread_mutex_unlock(&dc->vm_types_lock);
  return 0;
}

int datacenter_reserve(DataCenter *dc, Reservation *reservation) {
  if (!dc->configured) {
    fprintf(stderr, "Data Center needs to be configured!\n");
    return 1;
  }

  // Recolha de ids unicos de servidor
  size_t server_ids[MAX_RESERVATIONS_ITEMS];
  size_t num_unique_servers = 0;

  for (size_t i = 0; i < reservation->items_count; i++) {
    size_t s_id = reservation->items[i].server_id;
    int presente = 0;
    for (size_t j = 0; j < num_unique_servers; j++) {
      if (server_ids[j] == s_id) {
        presente = 1;
        break;
      }
    }
    if (!presente) {
      server_ids[num_unique_servers++] = s_id;
    }
  }

  // Ordenação dos ids por ordem crescente para evitar deadlock
  for (size_t i = 0; i < num_unique_servers; i++) {
    for (size_t j = i + 1; j < num_unique_servers; j++) {
      if (server_ids[i] > server_ids[j]) {
        size_t temp = server_ids[i];
        server_ids[i] = server_ids[j];
        server_ids[j] = temp;
      }
    }
  }

  // Trancar os servidores envolvidos
  for (size_t i = 0; i < num_unique_servers; i++) {
    size_t sid = server_ids[i];
    if (sid > 0 && sid <= dc->num_servers) {
      pthread_mutex_lock(&dc->servers[sid - 1].lock);
    }
  }

  int ret = 1; 

  if (reservation_validate(dc, reservation) == 0) {
    pthread_mutex_lock(&dc->reservations_lock);

    if (dc->num_reservations >= MAX_RESERVATIONS) {
      fprintf(stderr, "Max number of reservations reached\n");
    } else if (reservation_commit(dc, reservation) != 0) {
      fprintf(stderr, "Failed to commit reservation\n");
    } else {
      // Inserção no catálogo de reservas só após o commit ter sucesso
      dc->reservations[dc->num_reservations] = *reservation;
      dc->num_reservations++;
      ret = 0;
    }

    pthread_mutex_unlock(&dc->reservations_lock);
  }

  // Destrancar todos os servidores antes de sair
  for (size_t i = 0; i < num_unique_servers; i++) {
    size_t sid = server_ids[i];
    if (sid > 0 && sid <= dc->num_servers) {
      pthread_mutex_unlock(&dc->servers[sid - 1].lock);
    }
  }

  return ret;
}

int datacenter_execute(DataCenter *dc, const char *reservation_id) {
  if(!dc->configured){
    fprintf(stderr, "Data Center needs to be configured!\n");
    return 1;
  }

  pthread_mutex_lock(&dc->reservations_lock);

  Reservation *res = find_pending_reservation(dc, reservation_id);
  if (!res) {
    pthread_mutex_unlock(&dc->reservations_lock);
    return 1;
  }
  res->state = RES_STATE_RUNNING;
  pthread_mutex_unlock(&dc->reservations_lock);

  if (spawn_all_vms(res, dc) != 0) return 1;
  return 0;
}

int datacenter_list(DataCenter *dc) {
  if (!dc->configured) {
    fprintf(stderr, "Data Center needs to be configured!\n");
    return 1;
  }

  printf("=================================== DATA CENTER STATUS ===================================\n");
  printf("\n[ PHYSICAL SERVERS ] (%zu total)\n", dc->num_servers);
  printf("------------------------------------------------------------------------------------------\n");

  // Trinco por cada servidor individual, trancar e destrancar após o seu ciclo
  for (size_t i = 0; i < dc->num_servers; i++) {
    pthread_mutex_lock(&dc->servers[i].lock);

    Server *server = &dc->servers[i];
    Resources used = server->total;
    resources_sub(&used, server->available);

    printf(" Server #%zu\n", server->id);
    printf("   ├─ Resources Total     : %6.2f vCPUs | %3zu GB RAM | %3zu GB Disk\n",
            server->total.cpu, server->total.ram, server->total.disk);
    printf("   ├─ Resources Used      : %6.2f vCPUs | %3zu GB RAM | %3zu GB Disk\n",
            used.cpu, used.ram, used.disk);
    printf("   ├─ Resources Available : %6.2f vCPUs | %3zu GB RAM | %3zu GB Disk\n",
            server->available.cpu, server->available.ram, server->available.disk);
    printf("   └─ Hosted VMs (%zu):\n", server->num_hosted_vms);

    if (server->num_hosted_vms == 0) {
      printf("        (None)\n");
    } else {
      for (size_t j = 0; j < server->num_hosted_vms; j++) {
        VM *vm = server->hosted_vms[j];
        const char *prefix = (j == server->num_hosted_vms - 1) ? "└──" : "├──";

        printf("        %s VM ID : %-16s | Type: %-10s | State: %-10s",
                prefix,
                vm->id,
                vm->type ? vm->type->id : "Unknown",
                vm_state_to_string(vm->state));

        if (vm->state == VM_STATE_RUNNING) {
          printf(" | PID: %d", (int)vm->pid);
        }
        printf("\n");
      }
    }
    printf("\n");

    pthread_mutex_unlock(&dc->servers[i].lock); 
  }

  // Protegido por vm_types_lock
  pthread_mutex_lock(&dc->vm_types_lock);

  printf("[ DEFINED VM TYPES ] (%zu registered)\n", dc->num_vm_types);
  printf("------------------------------------------------------------------------------------------\n");
  if (dc->num_vm_types == 0) {
    printf(" (None)\n\n");
  } else {
    for (size_t i = 0; i < dc->num_vm_types; i++) {
      VMType vt = dc->vm_types[i];
      printf("  * Type ID: %-12s | Requirements: %.2f vCPU, %zu GB RAM, %zu GB Disk\n",
              vt.id, vt.required.cpu, vt.required.ram, vt.required.disk);
      printf("    ├─ Executable : %s\n", vt.exec_path);
      printf("    └─ Input Dir  : %s\n\n", vt.input_folder);
    }
    printf("\n");
  }

  pthread_mutex_unlock(&dc->vm_types_lock);

  // Protegido por reservations_lock
  pthread_mutex_lock(&dc->reservations_lock);

  printf("[ RESERVATIONS ] (%zu total)\n", dc->num_reservations);
  printf("------------------------------------------------------------------------------------------\n");
  if (dc->num_reservations == 0) {
    printf(" (None)\n\n");
  } else {
    for (size_t i = 0; i < dc->num_reservations; i++) {
      Reservation res = dc->reservations[i];
      printf("  * Reservation ID: %-12s | State: %-8s | Total VMs: %zu\n",
              res.id, res_state_to_string(res.state), res.num_vms);

      printf("    ├─ Requested Pairs:\n");
      for (size_t k = 0; k < res.items_count; k++) {
        printf("    │    • %-12s : %zu unit(s)\n", res.items[k].vm_type_id, res.items[k].amount);
      }

      printf("    └─ Allocated VMs:\n");
      if (res.num_vms == 0) {
        printf("         (None)\n");
      } else {
        for (size_t k = 0; k < res.num_vms; k++) {
          VM *vm = res.vms[k];
          const char *prefix = (k == res.num_vms - 1) ? "└──" : "├──";
          printf("         %s ID: %-15s | Host Server: #%zu\n",
                  prefix,
                  vm->id,
                  vm->server->id);
        }
      }
      printf("\n");
    }
  }

  pthread_mutex_unlock(&dc->reservations_lock); 

  printf("================================================================--------------------------\n\n");
  return 0;
}

void datacenter_wait(unsigned int delay_ms){
  struct timespec delay = (struct timespec){delay_ms / 1000, (delay_ms % 1000) * 1000000};
  nanosleep(&delay, NULL);
}