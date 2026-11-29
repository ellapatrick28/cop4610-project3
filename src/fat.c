#include "fat.h"

#include <limits.h>
#include <stdlib.h>
#include <string.h>

struct Undo {
    Undo *next;
    uint64_t offset;
    size_t size;
    unsigned char data[];
};

bool fail(Fat *fat, const char *message)
{
    fat->error = message;
    return false;
}

uint16_t le16(const unsigned char *bytes)
{
    return (uint16_t)(bytes[0] | ((uint16_t)bytes[1] << 8));
}

uint32_t le32(const unsigned char *bytes)
{
    return le16(bytes) | ((uint32_t)le16(bytes + 2) << 16);
}

void put32(unsigned char *bytes, uint32_t value)
{
    for (int i = 0; i < 4; ++i)
        bytes[i] = (unsigned char)(value >> (8 * i));
}

static bool seek_image(Fat *fat, uint64_t offset, size_t size)
{
    return offset <= fat->image_size && size <= fat->image_size - offset &&
           offset <= LONG_MAX && fseek(fat->image, (long)offset, SEEK_SET) == 0;
}

bool disk_read(Fat *fat, uint64_t offset, void *data, size_t size)
{
    return (seek_image(fat, offset, size) && fread(data, 1, size, fat->image) == size) ||
           fail(fat, "cannot read image");
}

bool disk_write(Fat *fat, uint64_t offset, const void *data, size_t size)
{
    if (!size)
        return true;
    Undo *undo = malloc(sizeof(*undo) + size);
    if (!undo)
        return fail(fat, "out of memory");
    if (!disk_read(fat, offset, undo->data, size)) {
        free(undo);
        return false;
    }
    undo->offset = offset;
    undo->size = size;
    undo->next = fat->undo;
    fat->undo = undo;
    return (seek_image(fat, offset, size) && fwrite(data, 1, size, fat->image) == size) ||
           fail(fat, "cannot write image");
}

bool mount_image(Fat *fat, const char *path)
{
    unsigned char boot[512];
    fat->image = fopen(path, "rb+");
    if (!fat->image)
        return fail(fat, "cannot open image for reading and writing");
    if (setvbuf(fat->image, NULL, _IONBF, 0) != 0 ||
        fseek(fat->image, 0, SEEK_END) != 0)
        return fail(fat, "cannot access image");
    long size = ftell(fat->image);
    if (size < (long)sizeof boot)
        return fail(fat, "image is too small for a FAT32 boot sector");
    fat->image_size = (uint64_t)size;
    if (!disk_read(fat, 0, boot, sizeof boot))
        return false;

    fat->sector = le16(boot + 11);
    fat->sectors_per_cluster = boot[13];
    fat->reserved = le16(boot + 14);
    fat->fats = boot[16];
    fat->fat_sectors = le32(boot + 36);
    fat->root = le32(boot + 44);
    fat->fsinfo = le16(boot + 48);
    fat->backup = le16(boot + 50);
    fat->mirrored = !(le16(boot + 40) & 0x80);
    fat->active_fat = fat->mirrored ? 0 : le16(boot + 40) & 15;
    uint32_t total = le32(boot + 32);
    uint64_t first_data = fat->reserved + (uint64_t)fat->fats * fat->fat_sectors;
    if (boot[510] != 0x55 || boot[511] != 0xaa || le16(boot + 17) ||
        le16(boot + 19) || le16(boot + 22) || le16(boot + 42) ||
        fat->sector < 512 || fat->sector > 4096 || (fat->sector & (fat->sector - 1)) ||
        !fat->sectors_per_cluster || fat->sectors_per_cluster > 128 ||
        (fat->sectors_per_cluster & (fat->sectors_per_cluster - 1)) ||
        !fat->reserved || !fat->fat_sectors || fat->active_fat >= fat->fats ||
        first_data >= total)
        return fail(fat, "invalid FAT32 boot sector");
    fat->cluster_bytes = fat->sector * fat->sectors_per_cluster;
    fat->clusters = (uint32_t)((total - first_data) / fat->sectors_per_cluster);
    fat->data_offset = first_data * fat->sector;
    fat->fat_bytes = (uint64_t)fat->fat_sectors * fat->sector;
    fat->volume_size = (uint64_t)total * fat->sector;
    if (fat->volume_size > fat->image_size || fat->clusters > UINT32_C(0x0fffffee) ||
        (uint64_t)fat->clusters + 2 > fat->fat_bytes / 4 ||
        !valid_cluster(fat, fat->root))
        return fail(fat, "invalid FAT32 volume layout");
    return true;
}

bool valid_cluster(const Fat *fat, uint32_t cluster)
{
    return cluster >= 2 && cluster - 2 < fat->clusters;
}

uint64_t cluster_offset(const Fat *fat, uint32_t cluster)
{
    return fat->data_offset + (uint64_t)(cluster - 2) * fat->cluster_bytes;
}

static uint64_t fat_offset(const Fat *fat, uint32_t copy, uint32_t cluster)
{
    return (uint64_t)fat->reserved * fat->sector + copy * fat->fat_bytes + 4ULL * cluster;
}

static bool fat_get(Fat *fat, uint32_t cluster, uint32_t *value)
{
    unsigned char bytes[4];
    if (!disk_read(fat, fat_offset(fat, fat->active_fat, cluster), bytes, sizeof bytes))
        return false;
    *value = le32(bytes) & FAT_END;
    return true;
}

static bool fat_set(Fat *fat, uint32_t cluster, uint32_t value)
{
    for (uint32_t copy = 0; copy < fat->fats; ++copy) {
        if (!fat->mirrored && copy != fat->active_fat)
            continue;
        unsigned char bytes[4];
        uint64_t offset = fat_offset(fat, copy, cluster);
        if (!disk_read(fat, offset, bytes, sizeof bytes))
            return false;
        put32(bytes, (le32(bytes) & ~FAT_END) | value);
        if (!disk_write(fat, offset, bytes, sizeof bytes))
            return false;
    }
    return true;
}

static bool append_cluster(Fat *fat, Chain *chain, uint32_t cluster)
{
    if (chain->count == chain->capacity) {
        size_t capacity = chain->capacity ? 2 * chain->capacity : 8;
        if (capacity > SIZE_MAX / sizeof(*chain->items))
            return fail(fat, "cluster chain is too large");
        uint32_t *items = realloc(chain->items, capacity * sizeof(*items));
        if (!items)
            return fail(fat, "out of memory");
        chain->items = items;
        chain->capacity = capacity;
    }
    chain->items[chain->count++] = cluster;
    return true;
}

void free_chain(Chain *chain)
{
    free(chain->items);
    *chain = (Chain){0};
}

bool load_chain(Fat *fat, uint32_t first, Chain *chain)
{
    *chain = (Chain){0};
    if (!first)
        return true;
    uint32_t cluster = first;
    /* Bound traversal by the volume size, including for cycles. */
    while (valid_cluster(fat, cluster) && chain->count < fat->clusters) {
        if (!append_cluster(fat, chain, cluster) || !fat_get(fat, cluster, &cluster)) {
            free_chain(chain);
            return false;
        }
        if (cluster >= UINT32_C(0x0ffffff8))
            return true;
    }
    free_chain(chain);
    return fail(fat, "invalid or cyclic cluster chain");
}

bool extend_chain(Fat *fat, Chain *chain)
{
    uint32_t cluster;
    for (cluster = 2; valid_cluster(fat, cluster); ++cluster) {
        uint32_t value;
        if (!fat_get(fat, cluster, &value))
            return false;
        if (!value)
            break;
    }
    if (!valid_cluster(fat, cluster))
        return fail(fat, "no free clusters");
    unsigned char *zero = calloc(1, fat->cluster_bytes);
    if (!zero)
        return fail(fat, "out of memory");
    bool ok = disk_write(fat, cluster_offset(fat, cluster), zero, fat->cluster_bytes);
    free(zero);
    if (!ok || !fat_set(fat, cluster, FAT_END))
        return false;
    if (chain->count && !fat_set(fat, chain->items[chain->count - 1], cluster))
        return false;
    fat->allocation_changed = true;
    return append_cluster(fat, chain, cluster);
}

bool release_chain(Fat *fat, const Chain *chain)
{
    for (size_t i = 0; i < chain->count; ++i) {
        if (!fat_set(fat, chain->items[i], 0))
            return false;
    }
    fat->allocation_changed |= chain->count != 0;
    return true;
}

static bool invalidate_fsinfo(Fat *fat, uint32_t sector)
{
    if (!sector || sector >= fat->reserved)
        return true;
    uint64_t offset = (uint64_t)sector * fat->sector;
    unsigned char bytes[512];
    if (!disk_read(fat, offset, bytes, sizeof bytes))
        return false;
    if (le32(bytes) != 0x41615252 || le32(bytes + 484) != 0x61417272 ||
        le32(bytes + 508) != 0xaa550000)
        return true;
    /* Unknown counts and next-free hints are valid FAT32 FSInfo values. */
    memset(bytes + 488, 0xff, 8);
    return disk_write(fat, offset + 488, bytes + 488, 8);
}

bool finish_edit(Fat *fat, bool success)
{
    if (success && fat->allocation_changed && fat->fsinfo && fat->fsinfo != 0xffff) {
        success = invalidate_fsinfo(fat, fat->fsinfo);
        if (success && fat->backup)
            success = invalidate_fsinfo(fat, fat->backup + fat->fsinfo);
    }
    if (success && fflush(fat->image) != 0)
        success = fail(fat, "cannot flush image");
    bool restored = true;
    while (fat->undo) {
        Undo *undo = fat->undo;
        fat->undo = undo->next;
        if (!success) {
            clearerr(fat->image);
            if (!seek_image(fat, undo->offset, undo->size) ||
                fwrite(undo->data, 1, undo->size, fat->image) != undo->size)
                restored = false;
        }
        free(undo);
    }
    fat->allocation_changed = false;
    if (!restored)
        fail(fat, "image write failed and original bytes could not be restored");
    return success;
}
