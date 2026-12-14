#pragma once

#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <sys/stat.h>
#include <sys/types.h>

int xash_open(const char *path, int flags, ...);
DIR *xash_opendir(const char *path);
int xash_stat(const char *path, struct stat *info);
// Fills only st_mode. Answers from cached directory listings when it can.
int xash_stat_mode(const char *path, struct stat *info);
ssize_t xash_read(int fd, void *buffer, size_t size);
int xash_mkdir(const char *path, mode_t mode);
int xash_rename(const char *from, const char *to);
int xash_remove(const char *path);
// Frees the directory cache and read buffer. They return once PSRAM has room.
size_t xash_path_release_memory(void);

// ESP-IDF's VFS requires absolute paths and does not implement chdir.
#define open(...) xash_open(__VA_ARGS__)
#define opendir(...) xash_opendir(__VA_ARGS__)
#define stat(...) xash_stat(__VA_ARGS__)
#define read(...) xash_read(__VA_ARGS__)
#define mkdir(...) xash_mkdir(__VA_ARGS__)
#define rename(...) xash_rename(__VA_ARGS__)
#define remove(...) xash_remove(__VA_ARGS__)
