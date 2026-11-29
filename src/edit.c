#include "shell.h"

#include <stdlib.h>
#include <string.h>

static bool new_entry(Fat *fat, const char *name, Entry *entry)
{
    unsigned char key[11];
    if (!short_name(name, key) || key[0] == '.')
        return fail(fat, "invalid name for a new entry");
    *entry = (Entry){0};
    set_entry_name(entry, key);
    return true;
}

static bool initialize_directory(Shell *shell, Entry *entry)
{
    Fat *fat = &shell->fat;
    Chain chain = {0};
    bool ok = extend_chain(fat, &chain);
    if (ok) {
        uint32_t cluster = chain.items[0];
        Entry dot = {0}, parent = {0};
        set_entry_name(&dot, (const unsigned char *)".          ");
        set_entry_name(&parent, (const unsigned char *)"..         ");
        dot.raw[11] = parent.raw[11] = entry->raw[11] = ATTR_DIRECTORY;
        set_entry_cluster(&dot, cluster);
        set_entry_cluster(&parent, shell->cwd == fat->root ? 0 : shell->cwd);
        set_entry_cluster(entry, cluster);
        uint64_t offset = cluster_offset(fat, cluster);
        ok = disk_write(fat, offset, dot.raw, ENTRY_SIZE) &&
             disk_write(fat, offset + ENTRY_SIZE, parent.raw, ENTRY_SIZE);
    }
    free_chain(&chain);
    return ok;
}

static bool create_entry(Shell *shell, const char *name, bool directory)
{
    Fat *fat = &shell->fat;
    Entry entry, existing;
    if (!new_entry(fat, name, &entry) || !find_entry(fat, shell->cwd, name, &existing))
        return false;
    if (existing.offset)
        return fail(fat, "an entry with that name already exists");
    if (!directory)
        entry.raw[11] = 0x20;
    bool ok = (!directory || initialize_directory(shell, &entry)) &&
              insert_entry(fat, shell->cwd, &entry);
    return finish_edit(fat, ok);
}

bool cmd_creat(Shell *shell, char **args)
{
    return create_entry(shell, args[0], false);
}

bool cmd_mkdir(Shell *shell, char **args)
{
    return create_entry(shell, args[0], true);
}

static bool empty_directory(Fat *fat, uint32_t cluster)
{
    Directory dir;
    if (!open_directory(fat, cluster, &dir))
        return false;
    int status;
    while ((status = next_entry(fat, &dir)) > 0 && dot_entry(&dir.entry))
        continue;
    free_chain(&dir.chain);
    return status == 0 || (status > 0 && fail(fat, "directory is not empty"));
}

static bool remove_entry(Shell *shell, const char *name, bool directory)
{
    Fat *fat = &shell->fat;
    Entry entry;
    if (!lookup(shell, name, &entry))
        return false;
    if (dot_entry(&entry))
        return fail(fat, "cannot remove a dot entry");
    if (!!(entry.raw[11] & ATTR_DIRECTORY) != directory)
        return fail(fat, directory ? "entry is not a directory" : "entry is a directory");
    if (opened_file(shell, &entry))
        return fail(fat, "file is open");
    uint32_t first = entry_cluster(&entry);
    if (directory && !empty_directory(fat, first))
        return false;
    Chain chain;
    if (!load_chain(fat, first, &chain))
        return false;
    bool ok = delete_entry(fat, &entry) && release_chain(fat, &chain);
    free_chain(&chain);
    return finish_edit(fat, ok);
}

bool cmd_rm(Shell *shell, char **args)
{
    return remove_entry(shell, args[0], false);
}

bool cmd_rmdir(Shell *shell, char **args)
{
    return remove_entry(shell, args[0], true);
}

static bool update_parent(Fat *fat, uint32_t child, uint32_t parent)
{
    Entry dotdot;
    if (!find_entry(fat, child, "..", &dotdot))
        return false;
    if (!dotdot.offset || !(dotdot.raw[11] & ATTR_DIRECTORY))
        return fail(fat, "directory is missing its parent entry");
    set_entry_cluster(&dotdot, parent == fat->root ? 0 : parent);
    return disk_write(fat, dotdot.offset, dotdot.raw, ENTRY_SIZE);
}

static bool prepare_paths(Shell *shell, Entry *source, Entry *destination, const char *new_name,
                          char *paths[OPEN_LIMIT])
{
    Fat *fat = &shell->fat;
    char name[13];
    entry_name(source, name);
    char *old_path = join_path(fat, shell->path, name);
    if (!old_path)
        return false;
    char *parent = NULL;
    if (destination->offset) {
        entry_name(destination, name);
        parent = join_path(fat, shell->path, name);
    }
    entry_name(source, name);
    char *new_path = NULL;
    if (!destination->offset || parent)
        new_path = join_path(fat, parent ? parent : shell->path, new_name ? new_name : name);
    bool ok = new_path != NULL;
    size_t prefix = strlen(old_path);
    for (size_t i = 0; ok && i < OPEN_LIMIT; ++i) {
        const char *path = shell->files[i].path;
        if (path && !strncmp(path, old_path, prefix) && path[prefix] == '/')
            ok = (paths[i] = join_path(fat, new_path, path + prefix + 1)) != NULL;
    }
    free(old_path);
    free(parent);
    free(new_path);
    return ok;
}

bool cmd_mv(Shell *shell, char **args)
{
    Fat *fat = &shell->fat;
    Entry source, destination, renamed;
    if (!lookup(shell, args[0], &source) || !new_entry(fat, args[1], &renamed) ||
        !find_entry(fat, shell->cwd, args[1], &destination))
        return false;
    if (dot_entry(&source))
        return fail(fat, "cannot move a dot entry");
    if (opened_file(shell, &source))
        return fail(fat, "file is open");
    bool directory = (source.raw[11] & ATTR_DIRECTORY) != 0;
    uint32_t target = 0;
    char new_name[13];
    entry_name(&renamed, new_name);
    if (destination.offset) {
        if (!(destination.raw[11] & ATTR_DIRECTORY))
            return fail(fat, "destination is a file");
        target = entry_cluster(&destination);
        if (source.offset == destination.offset ||
            (directory && entry_cluster(&source) == target))
            return fail(fat, "cannot move a directory into itself");
        char name[13];
        entry_name(&source, name);
        Entry existing;
        if (!find_entry(fat, target, name, &existing))
            return false;
        if (existing.offset)
            return fail(fat, "destination already contains that name");
    }

    char *paths[OPEN_LIMIT] = {0};
    bool ok = !directory || prepare_paths(shell, &source, &destination,
                                          target ? NULL : new_name, paths);
    if (ok && target) {
        ok = insert_entry(fat, target, &source) &&
             (!directory || update_parent(fat, entry_cluster(&source), target)) &&
             delete_entry(fat, &source);
    } else if (ok) {
        ok = delete_entry(fat, &source);
        set_entry_name(&source, renamed.raw);
        ok = ok && disk_write(fat, source.offset, source.raw, ENTRY_SIZE);
    }
    ok = finish_edit(fat, ok);
    for (size_t i = 0; i < OPEN_LIMIT; ++i) {
        if (!paths[i])
            continue;
        if (ok) {
            free(shell->files[i].path);
            shell->files[i].path = paths[i];
        } else {
            free(paths[i]);
        }
    }
    return ok;
}
