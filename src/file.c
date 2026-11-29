#include "shell.h"

#include <inttypes.h>
#include <stdlib.h>
#include <string.h>

OpenFile *opened_file(Shell *shell, const Entry *entry)
{
    for (size_t i = 0; i < OPEN_LIMIT; ++i)
        if (shell->files[i].position == entry->offset)
            return &shell->files[i];
    return NULL;
}

static bool find_file(Shell *shell, const char *name, Entry *entry)
{
    return lookup(shell, name, entry) &&
           (!(entry->raw[11] & ATTR_DIRECTORY) || fail(&shell->fat, "entry is a directory"));
}

bool cmd_open(Shell *shell, char **args)
{
    Entry entry;
    if (!find_file(shell, args[0], &entry))
        return false;
    if (opened_file(shell, &entry))
        return fail(&shell->fat, "file is already open");
    const char *mode = args[1];
    if (strcmp(mode, "-r") && strcmp(mode, "-w") && strcmp(mode, "-rw") && strcmp(mode, "-wr"))
        return fail(&shell->fat, "mode must be -r, -w, -rw, or -wr");
    for (size_t i = 0; i < OPEN_LIMIT; ++i) {
        OpenFile *file = &shell->files[i];
        if (file->position)
            continue;
        entry_name(&entry, file->name);
        file->path = join_path(&shell->fat, shell->path, file->name);
        if (!file->path)
            return false;
        strcpy(file->mode, mode);
        file->position = entry.offset;
        return true;
    }
    return fail(&shell->fat, "open file limit reached");
}

bool cmd_close(Shell *shell, char **args)
{
    Entry entry;
    if (!find_file(shell, args[0], &entry))
        return false;
    OpenFile *file = opened_file(shell, &entry);
    if (!file)
        return fail(&shell->fat, "file is not open");
    free(file->path);
    *file = (OpenFile){0};
    return true;
}

bool cmd_lsof(Shell *shell, char **args)
{
    (void)args;
    bool any = false;
    for (size_t i = 0; i < OPEN_LIMIT; ++i) {
        OpenFile *file = &shell->files[i];
        if (!file->position)
            continue;
        if (!any)
            puts("Index  Name          Mode Offset      Path");
        printf("%-6zu %-13s %-4s %-11" PRIu32 " %s\n",
               i, file->name, file->mode, file->offset, file->path);
        any = true;
    }
    if (!any)
        puts("No files are open.");
    return true;
}

static OpenFile *require_open(Shell *shell, const char *name, Entry *entry, char access)
{
    if (!find_file(shell, name, entry))
        return NULL;
    OpenFile *file = opened_file(shell, entry);
    if (!file || (access && !strchr(file->mode, access))) {
        fail(&shell->fat, access == 'r' ? "file is not open for reading" :
                          access == 'w' ? "file is not open for writing" : "file is not open");
        return NULL;
    }
    return file;
}

static bool parse_number(const char *text, uint64_t *value)
{
    *value = 0;
    if (!*text)
        return false;
    for (; *text; ++text) {
        if (*text < '0' || *text > '9')
            return false;
        unsigned digit = (unsigned)(*text - '0');
        if (*value > (UINT64_MAX - digit) / 10)
            return false;
        *value = *value * 10 + digit;
    }
    return true;
}

bool cmd_lseek(Shell *shell, char **args)
{
    Entry entry;
    OpenFile *file = require_open(shell, args[0], &entry, 0);
    if (!file)
        return false;
    uint64_t offset;
    if (!parse_number(args[1], &offset) || offset > le32(entry.raw + 28))
        return fail(&shell->fat, "offset must be between zero and the file size");
    file->offset = (uint32_t)offset;
    return true;
}

static bool file_chain(Fat *fat, const Entry *entry, Chain *chain)
{
    if (!load_chain(fat, entry_cluster(entry), chain))
        return false;
    if ((uint64_t)chain->count * fat->cluster_bytes < le32(entry->raw + 28)) {
        free_chain(chain);
        return fail(fat, "file size exceeds its cluster chain");
    }
    return true;
}

static uint64_t data_position(Fat *fat, const Chain *chain, uint32_t offset)
{
    return cluster_offset(fat, chain->items[offset / fat->cluster_bytes]) +
           offset % fat->cluster_bytes;
}

bool cmd_read(Shell *shell, char **args)
{
    Entry entry;
    OpenFile *file = require_open(shell, args[0], &entry, 'r');
    if (!file)
        return false;
    uint64_t requested;
    if (!parse_number(args[1], &requested))
        return fail(&shell->fat, "size must be a nonnegative integer");
    uint32_t remaining = le32(entry.raw + 28) - file->offset;
    if (requested < remaining)
        remaining = (uint32_t)requested;
    Chain chain;
    Fat *fat = &shell->fat;
    if (!file_chain(fat, &entry, &chain))
        return false;
    uint32_t offset = file->offset;
    bool ok = true;
    unsigned char buffer[4096];
    while (remaining) {
        size_t piece = fat->cluster_bytes - offset % fat->cluster_bytes;
        if (piece > remaining)
            piece = remaining;
        if (piece > sizeof buffer)
            piece = sizeof buffer;
        if (!(ok = disk_read(fat, data_position(fat, &chain, offset), buffer, piece)))
            break;
        if (fwrite(buffer, 1, piece, stdout) != piece) {
            ok = fail(fat, "cannot print file data");
            break;
        }
        offset += (uint32_t)piece;
        remaining -= (uint32_t)piece;
    }
    free_chain(&chain);
    if (ok) {
        putchar('\n');
        file->offset = offset;
    }
    return ok;
}

bool cmd_write(Shell *shell, char **args)
{
    Entry entry;
    OpenFile *file = require_open(shell, args[0], &entry, 'w');
    if (!file)
        return false;
    Fat *fat = &shell->fat;
    const char *data = args[1];
    size_t length = strlen(data);
    if (length < 2 || data[0] != '"' || data[length - 1] != '"')
        return fail(fat, "write requires a double-quoted string");
    ++data;
    length -= 2;
    if (!length)
        return true;
    if (length > UINT32_MAX - file->offset)
        return fail(fat, "write exceeds the maximum FAT32 file size");
    uint32_t end = file->offset + (uint32_t)length;
    Chain chain;
    if (!file_chain(fat, &entry, &chain))
        return false;
    bool ok = true;
    while (ok && (uint64_t)chain.count * fat->cluster_bytes < end)
        ok = extend_chain(fat, &chain);
    uint32_t offset = file->offset;
    while (ok && offset < end) {
        size_t piece = fat->cluster_bytes - offset % fat->cluster_bytes;
        if (piece > end - offset)
            piece = end - offset;
        ok = disk_write(fat, data_position(fat, &chain, offset), data, piece);
        offset += (uint32_t)piece;
        data += piece;
    }
    if (ok && end > le32(entry.raw + 28)) {
        set_entry_cluster(&entry, chain.items[0]);
        put32(entry.raw + 28, end);
        ok = disk_write(fat, entry.offset, entry.raw, ENTRY_SIZE);
    }
    free_chain(&chain);
    if (!finish_edit(fat, ok))
        return false;
    file->offset = end;
    return true;
}
