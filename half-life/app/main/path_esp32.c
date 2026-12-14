#include "xash_esp32.h"

#include "esp_heap_caps.h"
#include "waveshare_p4_sd.h"
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/lock.h>
#include <sys/stat.h>
#include <unistd.h>

enum { PATH_CAPACITY = 512 };

static const char *resolve(const char *path, char buffer[PATH_CAPACITY], bool writable)
{
    if (!path || !*path) {
        errno = ENOENT;
        return NULL;
    }
    if (strpbrk(path, "\\:")) {
        errno = EACCES;
        return NULL;
    }
    for (const char *part = path; *part;) {
        const char *slash = strchr(part, '/');
        size_t size = slash ? (size_t)(slash - part) : strlen(part);
        if (size == 2 && part[0] == '.' && part[1] == '.') {
            errno = EACCES;
            return NULL;
        }
        if (!slash) break;
        part = slash + 1;
    }
    if (path[0] == '/') {
        const char *root = writable ? xash_save_root : XASH_ASSET_ROOT;
        size_t size = strlen(root);
        if (strncmp(path, root, size) == 0 && (path[size] == '/' || path[size] == '\0'))
            return path;
        errno = writable ? EROFS : ENOENT;
        return NULL;
    }
    while (strncmp(path, "./", 2) == 0) path += 2;
    int length = snprintf(buffer, PATH_CAPACITY, "%s/%s", xash_save_root, path);
    if (length < 0 || length >= PATH_CAPACITY) {
        errno = ENAMETOOLONG;
        return NULL;
    }
    return buffer;
}

/*
 * Directory listing cache.
 *
 * Xash probes every file through four search paths (three of them in the save
 * root) and stats each hit two or three times before opening it. FatFs keeps
 * no directory cache, so each probe rescans every directory on the path one
 * 512-byte sector at a time, and HL's sound folders hold hundreds of entries.
 * Each directory is listed once here. Misses and type checks then need no card
 * access. Full stat results are kept only outside the save roots, which the
 * engine never writes. Every write path below invalidates what it touches.
 */
enum {
    CACHE_ARENA_BYTES = 128 * 1024,
    CACHE_BUCKETS = 128,
    ENTRY_DIR = 1,
};

typedef struct {
    mode_t mode;
    off_t size;
    time_t mtime;
} cache_stat_t;

typedef struct {
    uint32_t name;
    uint32_t flags;
    cache_stat_t *stat;
} cache_entry_t;

typedef struct cache_dir_s {
    struct cache_dir_s *next;
    uint32_t hash;
    uint32_t length;
    uint32_t count;
    bool exists;
    cache_entry_t *entries;
    const char *names;
    char path[];
} cache_dir_t;

static _lock_t cache_lock;
static uint8_t *cache_arena;
static size_t cache_used;
static uint32_t cache_generation;
static bool cache_disabled;
static cache_dir_t *cache_buckets[CACHE_BUCKETS];
static const char *cache_sort_names;

static void cache_clear(void)
{
    memset(cache_buckets, 0, sizeof(cache_buckets));
    cache_used = 0;
    ++cache_generation;
}

// One fixed arena keeps long-lived listings from fragmenting the PSRAM heap.
// When it fills, everything is dropped and rebuilt on demand.
// The arena and read buffer only return while PSRAM has room to spare. Tight maps
// such as Surface Tension run within a few hundred KiB of the limit.
enum { BUFFER_HEADROOM = 1024 * 1024 };

static bool psram_headroom(void)
{
    return heap_caps_get_free_size(MALLOC_CAP_SPIRAM) > BUFFER_HEADROOM;
}

static void *cache_alloc(size_t size)
{
    if (!cache_arena && !cache_disabled && psram_headroom()) {
        cache_arena = heap_caps_malloc(CACHE_ARENA_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        cache_disabled = cache_arena == NULL;
    }
    size = (size + 7) & ~(size_t)7;
    if (!cache_arena || size > CACHE_ARENA_BYTES) return NULL;
    if (cache_used + size > CACHE_ARENA_BYTES) cache_clear();
    void *block = cache_arena + cache_used;
    cache_used += size;
    return block;
}

static uint32_t cache_hash(const char *path, size_t length)
{
    uint32_t hash = 2166136261u;
    for (size_t i = 0; i < length; ++i) {
        hash ^= (uint8_t)tolower((unsigned char)path[i]);
        hash *= 16777619u;
    }
    return hash;
}

// Accept only plain absolute paths below the mount, spelled so that FatFs
// matches them exactly like an ASCII case-insensitive compare.
static bool cache_normalize(const char *path, char out[PATH_CAPACITY], size_t *length)
{
    const size_t root = strlen(XASH_ASSET_ROOT);
    if (strncmp(path, XASH_ASSET_ROOT, root) != 0 || path[root] != '/') return false;
    size_t used = 0;
    for (const char *p = path; *p;) {
        if (*p == '/') {
            while (*p == '/') ++p;
            if (used && (out[used - 1] == '.' || out[used - 1] == ' ')) return false;
            if (!*p) break;
            if (p[0] == '.' && (p[1] == '/' || p[1] == '\0')) return false;
            if (used + 1 >= PATH_CAPACITY) return false;
            out[used++] = '/';
            continue;
        }
        const unsigned char c = (unsigned char)*p;
        if (c >= 0x80 || c == '*' || c == '?') return false;
        if (used + 1 >= PATH_CAPACITY) return false;
        out[used++] = *p++;
    }
    if (used <= root || out[used - 1] == '.' || out[used - 1] == ' ') return false;
    out[used] = '\0';
    *length = used;
    return true;
}

static bool cache_writable(const char *path)
{
    // Covers both the player save root and the automation save root.
    return strncasecmp(path, XASH_SAVE_ROOT, strlen(XASH_SAVE_ROOT)) == 0;
}

static int cache_compare_name(const char *entry, const char *name, size_t length)
{
    const int diff = strncasecmp(entry, name, length);
    if (diff) return diff;
    return entry[length] ? 1 : 0;
}

static int cache_sort(const void *a, const void *b)
{
    const cache_entry_t *left = a, *right = b;
    return strcasecmp(cache_sort_names + left->name, cache_sort_names + right->name);
}

static cache_entry_t *cache_find(const cache_dir_t *dir, const char *name, size_t length)
{
    size_t low = 0, high = dir->count;
    while (low < high) {
        const size_t middle = (low + high) / 2;
        const int diff = cache_compare_name(dir->names + dir->entries[middle].name, name, length);
        if (!diff) return &dir->entries[middle];
        if (diff < 0) low = middle + 1;
        else high = middle;
    }
    return NULL;
}

// False means the listing could not be built and the caller must use the card.
static bool cache_list(cache_dir_t *dir)
{
    DIR *handle = opendir(dir->path);
    if (!handle) {
        dir->exists = false;
        return errno == ENOENT || errno == ENOTDIR;
    }
    size_t count = 0, capacity = 0, name_bytes = 0, name_capacity = 0;
    cache_entry_t *entries = NULL;
    char *names = NULL;
    bool ok = true;
    struct dirent *entry;
    while ((entry = readdir(handle)) != NULL) {
        const size_t size = strlen(entry->d_name) + 1;
        if (count == capacity) {
            capacity = capacity ? capacity * 2 : 64;
            void *grown = heap_caps_realloc(entries, capacity * sizeof(*entries), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
            if (!grown) {
                ok = false;
                break;
            }
            entries = grown;
        }
        if (name_bytes + size > name_capacity) {
            name_capacity = name_capacity ? name_capacity * 2 : 1024;
            while (name_bytes + size > name_capacity) name_capacity *= 2;
            void *grown = heap_caps_realloc(names, name_capacity, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
            if (!grown) {
                ok = false;
                break;
            }
            names = grown;
        }
        memcpy(names + name_bytes, entry->d_name, size);
        entries[count].name = (uint32_t)name_bytes;
        entries[count].flags = entry->d_type == DT_DIR ? ENTRY_DIR : 0;
        entries[count].stat = NULL;
        name_bytes += size;
        ++count;
    }
    closedir(handle);
    if (ok) {
        const uint32_t generation = cache_generation;
        cache_entry_t *stored_entries = cache_alloc(count * sizeof(*entries) + 1);
        char *stored_names = cache_alloc(name_bytes + 1);
        ok = stored_entries && stored_names && generation == cache_generation;
        if (ok) {
            if (count) {
                memcpy(stored_entries, entries, count * sizeof(*entries));
                memcpy(stored_names, names, name_bytes);
                cache_sort_names = stored_names;
                qsort(stored_entries, count, sizeof(*stored_entries), cache_sort);
            }
            dir->entries = stored_entries;
            dir->names = stored_names;
            dir->count = (uint32_t)count;
            dir->exists = true;
        }
    }
    free(entries);
    free(names);
    return ok;
}

static cache_dir_t *cache_dir(const char *path, size_t length)
{
    const uint32_t hash = cache_hash(path, length);
    for (cache_dir_t *dir = cache_buckets[hash % CACHE_BUCKETS]; dir; dir = dir->next) {
        if (dir->hash == hash && dir->length == length && strncasecmp(dir->path, path, length) == 0)
            return dir;
    }
    bool exists = true;
    if (length > strlen(XASH_ASSET_ROOT)) {
        size_t cut = length;
        while (path[cut - 1] != '/') --cut;
        const cache_dir_t *parent = cache_dir(path, cut - 1);
        if (!parent) return NULL;
        const cache_entry_t *entry = parent->exists ? cache_find(parent, path + cut, length - cut) : NULL;
        exists = entry && (entry->flags & ENTRY_DIR);
    }
    // Allocation may reset the arena, so the parent is not used past this point.
    cache_dir_t *dir = cache_alloc(sizeof(*dir) + length + 1);
    if (!dir) return NULL;
    const uint32_t generation = cache_generation;
    memset(dir, 0, sizeof(*dir));
    memcpy(dir->path, path, length);
    dir->path[length] = '\0';
    dir->hash = hash;
    dir->length = (uint32_t)length;
    if (exists && !cache_list(dir)) return NULL;
    if (generation != cache_generation) return NULL;
    dir->next = cache_buckets[hash % CACHE_BUCKETS];
    cache_buckets[hash % CACHE_BUCKETS] = dir;
    return dir;
}

// 1 found, 0 known missing, -1 unknown. Call with the lock held.
static int cache_lookup(const char *path, size_t length, cache_entry_t **entry)
{
    size_t cut = length;
    while (path[cut - 1] != '/') --cut;
    const cache_dir_t *dir = cache_dir(path, cut - 1);
    if (!dir) return -1;
    *entry = dir->exists ? cache_find(dir, path + cut, length - cut) : NULL;
    return *entry ? 1 : 0;
}

// 1 directory, 0 file, -1 missing, -2 unknown.
static int cache_kind(const char *path)
{
    char normal[PATH_CAPACITY];
    size_t length;
    if (!cache_normalize(path, normal, &length)) return -2;
    _lock_acquire_recursive(&cache_lock);
    cache_entry_t *entry = NULL;
    const int found = cache_lookup(normal, length, &entry);
    const int kind = found < 0 ? -2 : found == 0 ? -1 : (entry->flags & ENTRY_DIR) ? 1 : 0;
    _lock_release_recursive(&cache_lock);
    return kind;
}

// Drop the listing that holds path and every listing at or below path.
static void cache_changed(const char *path)
{
    char normal[PATH_CAPACITY];
    size_t length;
    _lock_acquire_recursive(&cache_lock);
    if (!cache_normalize(path, normal, &length)) {
        if (strncmp(path, XASH_ASSET_ROOT, strlen(XASH_ASSET_ROOT)) == 0) cache_clear();
        _lock_release_recursive(&cache_lock);
        return;
    }
    size_t parent = length;
    while (normal[parent - 1] != '/') --parent;
    --parent;
    for (size_t bucket = 0; bucket < CACHE_BUCKETS; ++bucket) {
        for (cache_dir_t **link = &cache_buckets[bucket]; *link;) {
            cache_dir_t *dir = *link;
            const bool holds = dir->length == parent && strncasecmp(dir->path, normal, parent) == 0;
            const bool below = dir->length >= length && strncasecmp(dir->path, normal, length) == 0 &&
                               (dir->length == length || dir->path[length] == '/');
            if (holds || below) *link = dir->next;
            else link = &dir->next;
        }
    }
    _lock_release_recursive(&cache_lock);
}

static int cache_stat(const char *path, struct stat *info, bool mode_only)
{
    char normal[PATH_CAPACITY];
    size_t length;
    if (!cache_normalize(path, normal, &length)) return stat(path, info);
    _lock_acquire_recursive(&cache_lock);
    cache_entry_t *entry = NULL;
    const int found = cache_lookup(normal, length, &entry);
    if (found == 0) {
        _lock_release_recursive(&cache_lock);
        errno = ENOENT;
        return -1;
    }
    if (found > 0 && (mode_only || entry->stat)) {
        memset(info, 0, sizeof(*info));
        if (entry->stat) {
            info->st_mode = entry->stat->mode;
            info->st_size = entry->stat->size;
            info->st_mtime = info->st_atime = info->st_ctime = entry->stat->mtime;
        } else {
            info->st_mode = (entry->flags & ENTRY_DIR) ? (S_IFDIR | 0777) : (S_IFREG | 0777);
        }
        _lock_release_recursive(&cache_lock);
        return 0;
    }
    const int result = stat(path, info);
    if (found > 0 && result != 0) {
        // The card disagrees with the listing. Rebuild it on the next lookup.
        cache_changed(path);
    } else if (found > 0 && !cache_writable(normal)) {
        const uint32_t generation = cache_generation;
        cache_stat_t *saved = cache_alloc(sizeof(*saved));
        if (saved && generation == cache_generation) {
            saved->mode = info->st_mode;
            saved->size = info->st_size;
            saved->mtime = info->st_mtime;
            entry->stat = saved;
        }
    }
    _lock_release_recursive(&cache_lock);
    return result;
}

int xash_open(const char *path, int flags, ...)
{
    char buffer[PATH_CAPACITY];
    const bool writable = (flags & (O_ACCMODE | O_CREAT | O_TRUNC)) != O_RDONLY;
    path = resolve(path, buffer, writable);
    if (!path) return -1;
    if (!writable) {
        if (cache_kind(path) == -1) {
            errno = ENOENT;
            return -1;
        }
        return open(path, flags);
    }
    int fd;
    if (flags & O_CREAT) {
        va_list args;
        va_start(args, flags);
        int mode = va_arg(args, int);
        va_end(args);
        fd = open(path, flags, mode);
    } else {
        fd = open(path, flags);
    }
    cache_changed(path);
    return fd;
}

DIR *xash_opendir(const char *path)
{
    char buffer[PATH_CAPACITY];
    path = resolve(path, buffer, false);
    if (!path) return NULL;
    const int kind = cache_kind(path);
    if (kind == -1 || kind == 0) {
        errno = kind == -1 ? ENOENT : ENOTDIR;
        return NULL;
    }
    return opendir(path);
}

int xash_stat(const char *path, struct stat *info)
{
    char buffer[PATH_CAPACITY];
    path = resolve(path, buffer, false);
    return path ? cache_stat(path, info, false) : -1;
}

int xash_stat_mode(const char *path, struct stat *info)
{
    char buffer[PATH_CAPACITY];
    path = resolve(path, buffer, false);
    return path ? cache_stat(path, info, true) : -1;
}

/*
 * The SDMMC driver needs cache-line aligned destinations for DMA. Xash's heap
 * buffers are not aligned, so the driver falls back to one command per
 * 512-byte sector through a bounce buffer. Stage larger reads through one
 * aligned buffer so FatFs can request whole runs of sectors per command.
 */
enum { READ_ALIGN = 128, READ_CHUNK = 32 * 1024, READ_SECTOR = 512, READ_STAGE_MIN = 1024 };

static _lock_t read_lock;
static uint8_t *read_stage;
static bool read_stage_failed;

static ssize_t staged_read(int fd, uint8_t *out, size_t size)
{
    size_t done = 0;
    ssize_t result = 0;
    // Reach a sector boundary first so every staged read starts on one.
    const off_t position = lseek(fd, 0, SEEK_CUR);
    size_t head = position >= 0 ? (READ_SECTOR - (size_t)(position % READ_SECTOR)) % READ_SECTOR : 0;
    if (head > size) head = size;
    if (head) {
        result = read(fd, out, head);
        if (result > 0) done = (size_t)result;
        if (result != (ssize_t)head) return done ? (ssize_t)done : result;
    }
    while (done < size) {
        size_t want = size - done;
        if (want > READ_CHUNK) want = READ_CHUNK;
        // A partial sector goes through FatFs's own sector buffer either way.
        uint8_t *target = want < READ_SECTOR ? out + done : read_stage;
        result = read(fd, target, want);
        if (result <= 0) break;
        if (target == read_stage) memcpy(out + done, read_stage, (size_t)result);
        done += (size_t)result;
        if ((size_t)result < want) break;
    }
    return done ? (ssize_t)done : result;
}

ssize_t xash_read(int fd, void *buffer, size_t size)
{
    if (size < READ_STAGE_MIN || ((uintptr_t)buffer % READ_ALIGN) == 0) return read(fd, buffer, size);
    if (_lock_try_acquire(&read_lock) != 0) return read(fd, buffer, size);
    if (!read_stage && !read_stage_failed && psram_headroom()) {
        read_stage = heap_caps_aligned_alloc(READ_ALIGN, READ_CHUNK, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        read_stage_failed = read_stage == NULL;
    }
    const ssize_t result = read_stage ? staged_read(fd, buffer, size) : read(fd, buffer, size);
    _lock_release(&read_lock);
    return result;
}

size_t xash_path_release_memory(void)
{
    size_t released = 0;
    _lock_acquire_recursive(&cache_lock);
    if (cache_arena) {
        cache_clear();
        heap_caps_free(cache_arena);
        cache_arena = NULL;
        released += CACHE_ARENA_BYTES;
    }
    _lock_release_recursive(&cache_lock);
    _lock_acquire(&read_lock);
    if (read_stage) {
        heap_caps_free(read_stage);
        read_stage = NULL;
        released += READ_CHUNK;
    }
    _lock_release(&read_lock);
    // The microSD sector cache follows the same rule and comes back with headroom.
    released += waveshare_p4_sd_cache_release();
    return released;
}

int xash_mkdir(const char *path, mode_t mode)
{
    char buffer[PATH_CAPACITY];
    path = resolve(path, buffer, true);
    if (!path) return -1;
    const int result = mkdir(path, mode);
    cache_changed(path);
    return result;
}

int xash_rename(const char *from, const char *to)
{
    char old_path[PATH_CAPACITY], new_path[PATH_CAPACITY];
    from = resolve(from, old_path, true);
    if (!from) return -1;
    to = resolve(to, new_path, true);
    if (!to) return -1;
    const int result = rename(from, to);
    cache_changed(from);
    cache_changed(to);
    return result;
}

int xash_remove(const char *path)
{
    char buffer[PATH_CAPACITY];
    path = resolve(path, buffer, true);
    if (!path) return -1;
    const int result = remove(path);
    cache_changed(path);
    return result;
}
