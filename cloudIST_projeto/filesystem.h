#ifndef FILESYSTEM__H
#define FILESYSTEM__H

#include <stddef.h>
#include "constants.h"
/**
 * Checks whether a path exists and is a directory.
 *
 * @param path Directory path.
 *
 * @return 1 if it exists and is a directory, 0 otherwise.
 */
int path_exists(const char *path);

/**
 * Checks whether a path exists and is a regular file.
 *
 * @param path File path.
 *
 * @return 1 if it exists and is a regular file, 0 otherwise.
 */
int file_exists(const char *path);

/**
 * Converts the given path into an absolute path, resolving symbolic links,
 * relative components ('.' and '..'), and redundant separators. The resolved
 * path is copied into the provided buffer.
 *
 * @param path Path to resolve.
 * @param buffer Destination buffer where the absolute path will be stored.
 * @param size Size of the destination buffer, in bytes.
 *
 * @return 0 if the path was successfully resolved and copied to the buffer
 * @return 1 if the path could not be resolved or the buffer is too small.
 */
int absolute_path(const char *path, char *buffer, size_t size);

/**
 * Scans the given directory path for files ending with a extension given,
 * allocates a sorted array containing their full paths, and stores the count.
 *
 * @param dir_path Path to the input directory to scan.
 * @param out_count Pointer to a size_t variable where the number of found files will be stored.
 * @param sufix The inding of the files wanted
 *
 * @return Dynamically allocated array of strings (full paths) sorted alphabetically,
 *         or NULL on error or if no matching files were found.
 */
char **list_files(const char *dir_path, size_t *out_count, const char *sufix);

/**
 * Frees the memory allocated for the configuration files list and its contents.
 *
 * @param items Array of dynamically allocated path strings.
 * @param count Number of elements in the items array.
 */
void free_files_list(char **items, size_t count);
/**
 * Creates a directory and all missing parent directories (like mkdir -p).
 * Directories that already exist are not an error.
 *
 * @param path Directory path to create.
 *
 * @return 0 on success.
 * @return 1 on error.
 */
int create_dir(const char *path);

/**
 * Copies a single regular file from src_path to dst_path using POSIX read/write.
 *
 * @param src_path Source file path.
 * @param dst_path Destination file path.
 *
 * @return 0 on success, 1 on error.
 */
int copy_file(const char *src_path, const char *dst_path);

/**
 * Recursively copies the contents of directory src into directory dst.
 * dst (and its parents) is created if it does not exist.
 * Subdirectories and regular files are preserved.
 *
 * @param src Source directory.
 * @param dst Destination directory.
 *
 * @return 0 on success.
 * @return 1 on error.
 */
int copy_dir(const char *src, const char *dst);

#endif // FILESYSTEM__H