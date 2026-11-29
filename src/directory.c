#include "fat.h"

#include <string.h>

static unsigned char upper(unsigned char c)
{
    return c >= 'a' && c <= 'z' ? (unsigned char)(c - 'a' + 'A') : c;
}

bool short_name(const char *name, unsigned char out[11])
{
    memset(out, ' ', 11);
    if (!strcmp(name, ".") || !strcmp(name, "..")) {
        memcpy(out, name, strlen(name));
        return true;
    }
    const char *dot = strchr(name, '.');
    size_t base = dot ? (size_t)(dot - name) : strlen(name);
    size_t ext = dot ? strlen(dot + 1) : 0;
    if (!base || base > 8 || (dot && (!ext || ext > 3)))
        return false;
    for (size_t i = 0; name[i]; ++i) {
        if (i == base && dot)
            continue;
        unsigned char c = (unsigned char)name[i];
        if (c <= ' ' || c >= 127 || strchr("\"*+,./:;<=>?[\\]|", c))
            return false;
        out[i < base ? i : 8 + i - base - 1] = upper(c);
    }
    return true;
}

void entry_name(const Entry *entry, char name[13])
{
    size_t length = 0, base = 8, extension = 11;
    while (base && entry->raw[base - 1] == ' ')
        --base;
    while (extension > 8 && entry->raw[extension - 1] == ' ')
        --extension;
    for (size_t i = 0; i < base; ++i) {
        unsigned char c = entry->raw[i];
        if (!i && c == 0x05)
            c = 0xe5;
        name[length++] = (char)c;
    }
    if (extension > 8) {
        name[length++] = '.';
        for (size_t i = 8; i < extension; ++i)
            name[length++] = (char)entry->raw[i];
    }
    name[length] = '\0';
}

void set_entry_name(Entry *entry, const unsigned char name[11])
{
    memcpy(entry->raw, name, 11);
    entry->raw[12] &= (unsigned char)~0x18; /* Clear old NT lowercase flags. */
}

bool dot_entry(const Entry *entry)
{
    return entry->raw[0] == '.' &&
           (entry->raw[1] == ' ' || (entry->raw[1] == '.' && entry->raw[2] == ' '));
}

uint32_t entry_cluster(const Entry *entry)
{
    return ((uint32_t)(le16(entry->raw + 20) & 0x0fff) << 16) | le16(entry->raw + 26);
}

void set_entry_cluster(Entry *entry, uint32_t cluster)
{
    entry->raw[20] = (unsigned char)(cluster >> 16);
    entry->raw[21] = (unsigned char)(cluster >> 24);
    entry->raw[26] = (unsigned char)cluster;
    entry->raw[27] = (unsigned char)(cluster >> 8);
}

bool open_directory(Fat *fat, uint32_t cluster, Directory *dir)
{
    *dir = (Directory){0};
    if (!valid_cluster(fat, cluster))
        return fail(fat, "invalid directory cluster");
    return load_chain(fat, cluster, &dir->chain);
}

static bool next_slot(Fat *fat, Directory *dir)
{
    dir->entry.offset = cluster_offset(fat, dir->chain.items[dir->cluster]) + dir->within;
    dir->within += ENTRY_SIZE;
    if (dir->within == fat->cluster_bytes) {
        dir->within = 0;
        ++dir->cluster;
    }
    return disk_read(fat, dir->entry.offset, dir->entry.raw, ENTRY_SIZE);
}

/* Return 1 for a visible short entry, 0 at the end, and -1 for I/O errors. */
int next_entry(Fat *fat, Directory *dir)
{
    dir->entry.long_count = 0;
    while (dir->cluster < dir->chain.count) {
        if (!next_slot(fat, dir))
            return -1;
        unsigned char first = dir->entry.raw[0], attr = dir->entry.raw[11];
        if (!first)
            return 0;
        if (first == 0xe5) {
            dir->entry.long_count = 0;
        } else if (attr == 0x0f) {
            if (first & 0x40)
                dir->entry.long_count = 0;
            if (dir->entry.long_count < 20)
                dir->entry.long_offsets[dir->entry.long_count++] = dir->entry.offset;
        } else if (!(attr & 0x08)) {
            return 1;
        } else {
            dir->entry.long_count = 0;
        }
    }
    return 0;
}

/* An absent name is reported with offset zero. */
bool find_entry(Fat *fat, uint32_t cluster, const char *name, Entry *entry)
{
    *entry = (Entry){0};
    unsigned char key[11];
    if (!short_name(name, key))
        return fail(fat, "invalid FAT short name");
    Directory dir;
    if (!open_directory(fat, cluster, &dir))
        return false;
    int status;
    while ((status = next_entry(fat, &dir)) > 0) {
        size_t i = 0;
        while (i < sizeof key && upper(dir.entry.raw[i]) == key[i])
            ++i;
        if (i == sizeof key) {
            *entry = dir.entry;
            break;
        }
    }
    free_chain(&dir.chain);
    return status >= 0;
}

bool insert_entry(Fat *fat, uint32_t cluster, const Entry *entry)
{
    Directory dir;
    if (!open_directory(fat, cluster, &dir))
        return false;
    bool ok = true;
    uint64_t offset = 0;
    while (dir.cluster < dir.chain.count) {
        if (!(ok = next_slot(fat, &dir)))
            break;
        unsigned char first = dir.entry.raw[0];
        if (first == 0xe5 || !first) {
            offset = dir.entry.offset;
            /* Preserve an end marker when reusing the current one. */
            if (!first && dir.cluster < dir.chain.count) {
                unsigned char end = 0;
                uint64_t next = cluster_offset(fat, dir.chain.items[dir.cluster]) + dir.within;
                ok = disk_write(fat, next, &end, 1);
            }
            break;
        }
    }
    if (ok && !offset) {
        ok = extend_chain(fat, &dir.chain);
        if (ok)
            offset = cluster_offset(fat, dir.chain.items[dir.chain.count - 1]);
    }
    if (ok)
        ok = disk_write(fat, offset, entry->raw, ENTRY_SIZE);
    free_chain(&dir.chain);
    return ok;
}

bool delete_entry(Fat *fat, const Entry *entry)
{
    unsigned char deleted = 0xe5;
    for (size_t i = 0; i < entry->long_count; ++i)
        if (!disk_write(fat, entry->long_offsets[i], &deleted, 1))
            return false;
    return disk_write(fat, entry->offset, &deleted, 1);
}
