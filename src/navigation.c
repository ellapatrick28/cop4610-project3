#include "shell.h"

#include <inttypes.h>
#include <stdlib.h>
#include <string.h>

char *join_path(Fat *fat, const char *parent, const char *name)
{
    size_t length = strlen(parent) + strlen(name) + 2;
    char *path = malloc(length);
    if (!path) {
        fail(fat, "out of memory");
        return NULL;
    }
    snprintf(path, length, "%s%s%s", parent, strcmp(parent, "/") ? "/" : "", name);
    return path;
}

bool lookup(Shell *shell, const char *name, Entry *entry)
{
    return find_entry(&shell->fat, shell->cwd, name, entry) &&
           (entry->offset || fail(&shell->fat, "entry does not exist"));
}

bool cmd_info(Shell *shell, char **args)
{
    (void)args;
    Fat *fat = &shell->fat;
    printf("Root cluster: %" PRIu32 "\n", fat->root);
    printf("Bytes per sector: %" PRIu32 "\n", fat->sector);
    printf("Sectors per cluster: %" PRIu32 "\n", fat->sectors_per_cluster);
    printf("Total clusters in data region: %" PRIu32 "\n", fat->clusters);
    printf("Entries in one FAT: %" PRIu64 "\n", fat->fat_bytes / 4);
    printf("Image size in bytes: %" PRIu64 "\n", fat->image_size);
    return true;
}

bool cmd_cd(Shell *shell, char **args)
{
    if (!strcmp(args[0], ".") || (shell->cwd == shell->fat.root && !strcmp(args[0], "..")))
        return true;

    Entry entry;
    if (!lookup(shell, args[0], &entry))
        return false;
    if (!(entry.raw[11] & ATTR_DIRECTORY))
        return fail(&shell->fat, "entry is not a directory");
    uint32_t cluster = entry_cluster(&entry);
    bool parent = !strcmp(args[0], "..");
    if (parent && !cluster)
        cluster = shell->fat.root;
    Directory dir;
    if (!open_directory(&shell->fat, cluster, &dir))
        return false;
    free_chain(&dir.chain);
    if (parent) {
        char *last = strrchr(shell->path, '/');
        last[last == shell->path] = '\0';
    } else {
        char name[13];
        entry_name(&entry, name);
        char *path = join_path(&shell->fat, shell->path, name);
        if (!path)
            return false;
        free(shell->path);
        shell->path = path;
    }
    shell->cwd = cluster;
    return true;
}

bool cmd_ls(Shell *shell, char **args)
{
    (void)args;
    Directory dir;
    if (!open_directory(&shell->fat, shell->cwd, &dir))
        return false;
    int status;
    while ((status = next_entry(&shell->fat, &dir)) > 0) {
        char name[13];
        entry_name(&dir.entry, name);
        puts(name);
    }
    free_chain(&dir.chain);
    return status >= 0;
}
