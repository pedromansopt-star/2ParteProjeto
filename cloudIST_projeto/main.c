#define _GNU_SOURCE
#define _DARWIN_C_SOURCE //necessário para compilação no mac

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>
#include <pthread.h>

#include "parser.h"
#include "datacenter.h"
#include "constants.h"
#include "datacenter_utils.h"

typedef struct {
	DataCenter *dc;
	char **files;
	size_t total_files;
	size_t next_index;
	pthread_mutex_t lock;
} ThreadArgs;

void entradas(DataCenter *dc, int fd) {
	while (1) {
		datacenter_clean_check(dc);
		switch (get_next_command(fd)) {
			case CMD_DEFINE: {
				VMType vmtype;

				if (parse_define(fd, &vmtype) != 0) {
					fprintf(stderr, "Invalid define command. See H (help) for usage.\n");
					continue;
				}

				if (datacenter_define_VM(dc, &vmtype) != 0) {
					fprintf(stderr, "Failed to define VM.\n");
					continue;
				}

				printf("VM successfully defined!\n");

				break;
			}

			case CMD_RESERVE: {
				Reservation reservation = {0};

				size_t num_items = parse_reserve(fd, &reservation, MAX_RESERVATIONS_ITEMS);

				if (num_items == 0) {
					fprintf(stderr, "Invalid reserve command. See H (help) for usage.\n");
					continue;
				}

				if (datacenter_reserve(dc, &reservation) != 0) {
					fprintf(stderr, "Failed to reserve VMs.\n");
					continue;
				}

				printf("Reservation made successfully!\n");

				break;
			}

			case CMD_EXECUTE: {
				char id[MAX_STRING_SIZE];

				if (parse_execute(fd, id) != 0) {
					fprintf(stderr, "Invalid execute command. See H (help) for usage.\n");
					continue;
				}

				if (datacenter_execute(dc, id) != 0) {
					fprintf(stderr, "Failed to execute reservation.\n");
					continue;
				}

				printf("Finished reservation execution!\n");

				break;
			}

			case CMD_LIST:
				if (datacenter_list(dc) != 0) {
					fprintf(stderr, "Failed to list VMs.\n");
					continue;
				}

				break;

			case CMD_WAIT: {
				unsigned int delay;

				if (parse_wait(fd, &delay) != 0) {
					fprintf(stderr, "Invalid wait command. See H (help) for usage.\n");
					continue;
				}

				datacenter_wait(delay);
				datacenter_clean_check(dc);
				break;
			}

			case CMD_INVALID:
				fprintf(stderr, "Invalid Command. See H (help) for usage.\n");
				break;

			case CMD_HELP:
				printf(
					"Spaces between arguments are allowed, but not after command end.\n"
					"Available commands:\n"
					" D <VM_TYPE_ID> <INPUT_FOLDER> <EXECUTABLE_PATH> <RAM_NEEDED> <DISK_NEEDED> <VCPU_NEEDED_COUNT>\n"
					" R <RESERVATION_ID> [<VM_TYPE_ID> <COUNT> <SERVER_ID>]+\n"
					" A <RESERVATION_ID>\n"
					" L\n"
					" E <DELAY_MS>\n"
					" H\n"
				);
				break;

			case CMD_EMPTY:
				break;

			case EOC:
				return;
		}
	}
}

void *worker_func(void *arg) {
	ThreadArgs *args = (ThreadArgs *)arg;

	while (1) {
		char *file_path = NULL;

		pthread_mutex_lock(&args->lock);
		if (args->next_index >= args->total_files) {
			pthread_mutex_unlock(&args->lock);
			break;
		}

		file_path = args->files[args->next_index];
		args->next_index++;
		pthread_mutex_unlock(&args->lock);

		int fd = open(file_path, O_RDONLY);
		if (fd < 0) {
			perror(file_path);
			continue;
		}

		entradas(args->dc, fd);
		close(fd);
	}

	return NULL;
}

int main(int argc, char **argv) {
	DataCenter dc;
	datacenter_init(&dc);

	if (argc != 7) {
		fprintf(stderr, "Usage: %s <servers> <ram> <disk> <cpus> <input_dir> <max_threads>\n", argv[0]);
		return 1;
	}

	size_t servers;
	size_t ram;
	size_t disk;
	size_t max_threads;
	double cpu;

	if (parse_size_t_arg(argv[1], &servers) != 0 ||
			parse_size_t_arg(argv[2], &ram) != 0 ||
			parse_size_t_arg(argv[3], &disk) != 0 ||
			parse_double_arg(argv[4], &cpu) != 0 ||
			path_exists(argv[5]) == 0 ||
			parse_size_t_arg(argv[6], &max_threads) != 0 || max_threads == 0) {
		fprintf(stderr, "Invalid command line arguments.\n");
		return 1;
	}

	Resources resources = {
		.ram = ram,
		.disk = disk,
		.cpu = cpu
	};

	long numCPU = sysconf(_SC_NPROCESSORS_ONLN);
	if (numCPU <= 0) {
		numCPU = 1;
	}

	if (datacenter_configure(&dc, servers, &resources, (size_t)numCPU) != 0) {
		fprintf(stderr, "Failed to configure Data Center.\n");
		return 1;
	}

	char *input_dir = argv[5];
	size_t count = 0; 
	char **list = list_files(input_dir, &count, ".conf");
	if (list == NULL) {
		perror("Invalid input directory.\n");
		datacenter_destroy(&dc);
		return 1;
	}

	ThreadArgs args;
	args.dc = &dc;
	args.files = list;
	args.total_files = count;
	args.next_index = 0;

	if (pthread_mutex_init(&args.lock, NULL) != 0) {
		fprintf(stderr, "Failed to initialize mutex.\n");
		free_files_list(list, count);
		datacenter_destroy(&dc);
		return 1;
	}
	//lançamento e gestão das worker threads 
	size_t num_threads = (count < max_threads) ? count: max_threads;
		if (num_threads > 0) {
			pthread_t threads[num_threads];
		
			for (size_t i = 0; i < count; i++) {
				if (pthread_create(&threads[i], NULL, worker_func, &args) != 0) {	//caso erro
					perror("pthread_create failed");
					for (size_t j =0 ; j < i; j++) {	//necessário implementar para acabar processos anteriores
						pthread_join(threads[j], NULL);
					} 
					pthread_mutex_destroy(&args.lock);	
					free_files_list(list, count);
					datacenter_destroy(&dc);
					return 1;
				}
			}
			for (size_t i = 0; i < count; i++) {
				pthread_join(threads[i], NULL); //vai parar o thread atual para anteriores acabarem o processo
			}
	}
	pthread_mutex_destroy(&args.lock);
	
	free_files_list(list, count);
	datacenter_destroy(&dc);
	return 0;
}