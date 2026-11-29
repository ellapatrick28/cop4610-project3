#ifndef FAT_H
#define FAT_H

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#define FAT_END UINT32_C(0x0fffffff)
#define ATTR_DIRECTORY 0x10
#define ENTRY_SIZE 32

typedef struct Undo Undo;
typedef struct {
    FILE *image;
    uint32_t sector, sectors_per_cluster, cluster_bytes, clusters, root;
    uint32_t fat_sectors, reserved, fats, active_fat, fsinfo, backup;
    uint64_t fat_bytes, data_offset, image_size, volume_size;
    bool mirrored, allocation_changed;
    Undo *undo;
    const char *error;
} Fat;

typedef struct {
    uint32_t *items;
    size_t count, capacity;
} Chain;

typedef struct {
    unsigned char raw[ENTRY_SIZE];
    uint64_t offset, long_offsets[20];
    size_t long_count;
} Entry;

typedef struct {
    Chain chain;
    size_t cluster;
    uint32_t within;
    Entry entry;
} Directory;

bool fail(Fat *fat, const char *message);
bool mount_image(Fat *fat, const char *path);
uint16_t le16(const unsigned char *bytes);
uint32_t le32(const unsigned char *bytes);
void put32(unsigned char *bytes, uint32_t value);
bool disk_read(Fat *fat, uint64_t offset, void *data, size_t size);
bool disk_write(Fat *fat, uint64_t offset, const void *data, size_t size);
bool finish_edit(Fat *fat, bool success);
bool valid_cluster(const Fat *fat, uint32_t cluster);
uint64_t cluster_offset(const Fat *fat, uint32_t cluster);
bool load_chain(Fat *fat, uint32_t first, Chain *chain);
void free_chain(Chain *chain);
bool extend_chain(Fat *fat, Chain *chain);
bool release_chain(Fat *fat, const Chain *chain);
bool open_directory(Fat *fat, uint32_t cluster, Directory *dir);
int next_entry(Fat *fat, Directory *dir);
bool find_entry(Fat *fat, uint32_t dir, const char *name, Entry *entry);
bool insert_entry(Fat *fat, uint32_t directory, const Entry *entry);
bool delete_entry(Fat *fat, const Entry *entry);
bool short_name(const char *name, unsigned char out[11]);
void entry_name(const Entry *entry, char name[13]);
void set_entry_name(Entry *entry, const unsigned char name[11]);
bool dot_entry(const Entry *entry);
uint32_t entry_cluster(const Entry *entry);
void set_entry_cluster(Entry *entry, uint32_t cluster);

#endif
