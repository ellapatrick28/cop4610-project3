#ifndef SHELL_H
#define SHELL_H

#include "fat.h"

#define OPEN_LIMIT 10

typedef struct {
    uint64_t position;
    uint32_t offset;
    char name[13];
    char mode[4];
    char *path;
} OpenFile;

typedef struct {
    Fat fat;
    const char *image_name;
    uint32_t cwd;
    char *path;
    OpenFile files[OPEN_LIMIT];
} Shell;

char *join_path(Fat *fat, const char *parent, const char *name);
bool lookup(Shell *shell, const char *name, Entry *entry);
OpenFile *opened_file(Shell *shell, const Entry *entry);
bool cmd_info(Shell *shell, char **args);
bool cmd_cd(Shell *shell, char **args);
bool cmd_ls(Shell *shell, char **args);
bool cmd_creat(Shell *shell, char **args);
bool cmd_mkdir(Shell *shell, char **args);
bool cmd_open(Shell *shell, char **args);
bool cmd_close(Shell *shell, char **args);
bool cmd_lsof(Shell *shell, char **args);
bool cmd_lseek(Shell *shell, char **args);
bool cmd_read(Shell *shell, char **args);
bool cmd_write(Shell *shell, char **args);
bool cmd_mv(Shell *shell, char **args);
bool cmd_rm(Shell *shell, char **args);
bool cmd_rmdir(Shell *shell, char **args);

#endif
