#define _XOPEN_SOURCE 700

#include "filesystem.h"
#include "constants.h"

#include <sys/stat.h>
#include <fcntl.h>
#include <limits.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <dirent.h>
#include <errno.h>
#include <stdio.h>


int path_exists(const char *path){
  struct stat st;

  if (stat(path, &st) != 0)
    return 0;

  return S_ISDIR(st.st_mode);
}

int file_exists(const char *path){
  struct stat st;

  if (stat(path, &st) != 0)
    return 0;

  return S_ISREG(st.st_mode);
}

int absolute_path(const char *path, char *buffer, size_t size){
  char *resolved = realpath(path, NULL);

  if (resolved == NULL)
    return 1;

  if (strlen(resolved) >= size) {
    free(resolved);
    return 1;
  }

  strcpy(buffer, resolved);

  free(resolved);
  return 0;
}
int termina_sufix(const char *buffer, const char *sufix){
  size_t suflen = strlen(sufix);
  size_t len = strlen(buffer);
  if (len == suflen) {
    return strcmp(buffer, sufix) == 0;
  } else if (len < suflen){
    return 0;
  }
  return strcmp(buffer + len - suflen, sufix) == 0;
}

static int compare_strings(const void *a, const void *b) {
    const char *str_a = *(const char **)a;
    const char *str_b = *(const char **)b;
    return strcmp(str_a, str_b);
}

typedef struct {
  char **items;
  size_t count;
  size_t capacity;  
} FilesConf;

char **list_files(const char *dir_path, size_t *out_count, const char *sufix){
  DIR *dir = opendir(dir_path);
  if (dir == NULL){
		fprintf(stderr, "Invalid epo.\n");
    return NULL;
    }

  FilesConf list = { .items = NULL, .count = 0, .capacity = 0 };
  struct dirent *entry;

  while((entry = readdir(dir)) != NULL){
    if (!termina_sufix(entry->d_name, sufix)){
      continue;
    }
    if (list.count >= list.capacity) {
      size_t new_cap = (list.capacity == 0) ? 16 : list.capacity * 2;
      char **new_items = realloc(list.items, new_cap * sizeof(*new_items));
      if (new_items == NULL){
        for (size_t i = 0; i < list.count; i++){
          free(list.items[i]);
        }
        free(list.items);
        closedir(dir);
        return NULL;
      }
      list.items = new_items;
      list.capacity = new_cap;
    }
 size_t path_len = strlen(dir_path) + 1 + strlen(entry->d_name) + 1;
 char *full_path = malloc(path_len);
 if (full_path != NULL) {
          strcpy(full_path, dir_path);
          strcat(full_path, "/");
          strcat(full_path, entry->d_name);
          list.items[list.count++] = full_path;
        }
      }
      closedir(dir);
      if (list.items != NULL && list.count > 1){
        qsort(list.items, list.count, sizeof(char*), compare_strings);
      }
      if (out_count != NULL){
        *out_count = list.count;
      }
      return list.items;
}
void free_files_list(char **items, size_t count) {
    if (items == NULL) {
        return;
    }
    for (size_t i = 0; i < count; i++) {
        free(items[i]);
    }
    free(items);
}

int create_dir(const char *path){
  if ((path[0] == '\0' || strlen(path) >= MAX_PATH_SIZE)){
    return 1;
  }
  char path_dir[MAX_PATH_SIZE];
  strcpy(path_dir, path);

  for (int i = 1; path_dir[i] != '\0'; i++) {
    if (path_dir[i] == '/') {
      path_dir[i] = '\0';

      if (mkdir(path_dir, 0755) != 0 && errno != EEXIST)
        return 1;

      path_dir[i] = '/';
    }
  }
  if (mkdir(path_dir, 0755) != 0 && errno != EEXIST){
    return 1;
  }
  return 0;
} 

int copy_file(const char *src_path, const char *dst_path){
  int fd_dst = open(dst_path,  O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd_dst < 0) {
    close(fd_dst);
    return 1;
  }
  int fd_src = open(src_path,  O_RDONLY, 0644);
    if (fd_src < 0) {
    close(fd_dst);
    close(fd_src);
    return 1;
  }
  char buffer[MAX_STRING_SIZE];
  ssize_t bytes_read;
  while ((bytes_read = read(fd_src, buffer,sizeof(buffer))) > 0){
    ssize_t bytes_written = 0;
    while (bytes_written < bytes_read) {
          ssize_t res = write(fd_dst, buffer + bytes_written, (size_t)(bytes_read - bytes_written));
      if (res <= 0) {
          close(fd_src);
          close(fd_dst);
          return 1;
      }
      bytes_written += res;
    }
  }
  close(fd_src);
  close(fd_dst);
  if (bytes_read < 0) {
      return 1;
  }
  return 0;
}

int copy_dir(const char *origem, const char *destino){
  if (create_dir(destino) != 0){
    return 1;
  }
  DIR *dir = opendir(origem);
  if (dir == NULL){
    return 1;
  }
  struct stat file_info;
  struct dirent *entry;
  while ((entry = readdir(dir)) != NULL){
    if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0){
      continue;
    }  
    char src_path[MAX_PATH_SIZE];
    char dst_path[MAX_PATH_SIZE];

    strcpy(src_path, origem);
    strcat(src_path, "/");
    strcat(src_path, entry->d_name);

    strcpy(dst_path, destino);
    strcat(dst_path, "/");
    strcat(dst_path, entry->d_name);
    if (stat(src_path, &file_info) != 0){
        perror("stat failed");
        return 1;
    } 
    if (S_ISREG(file_info.st_mode)){
        if (copy_file(src_path, dst_path) != 0) {
            closedir(dir);
            return 1;
        }
    } else if (S_ISDIR(file_info.st_mode)){
        // Chamada recursiva para copiar a subdiretoria e todo o seu conteúdo
        if (copy_dir(src_path, dst_path) != 0) {
            closedir(dir);
            return 1;
        }
    }       
    }
  closedir(dir);
  return 0;
}