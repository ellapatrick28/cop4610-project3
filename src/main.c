#include "lexer.h"
#include "shell.h"

#include <stdlib.h>
#include <string.h>

typedef struct {
    const char *name;
    size_t arguments;
    bool (*run)(Shell *shell, char **args);
} Command;

static bool run_command(Shell *shell, const tokenlist *tokens)
{
    static const Command commands[] = {
        {"info", 0, cmd_info}, {"exit", 0, NULL},
        {"cd", 1, cmd_cd}, {"ls", 0, cmd_ls},
        {"mkdir", 1, cmd_mkdir}, {"creat", 1, cmd_creat},
        {"open", 2, cmd_open}, {"close", 1, cmd_close}, {"lsof", 0, cmd_lsof},
        {"lseek", 2, cmd_lseek}, {"read", 2, cmd_read}, {"write", 2, cmd_write},
        {"mv", 2, cmd_mv}, {"rm", 1, cmd_rm}, {"rmdir", 1, cmd_rmdir}
    };
    if (!tokens->size)
        return true;
    for (size_t i = 0; i < sizeof commands / sizeof commands[0]; ++i) {
        const Command *command = &commands[i];
        if (strcmp(tokens->items[0], command->name))
            continue;
        if (tokens->size != command->arguments + 1) {
            fprintf(stderr, "Error: %s expects %zu argument(s)\n", command->name,
                    command->arguments);
            return true;
        }
        if (!command->run)
            return false;

        shell->fat.error = NULL;
        if (!command->run(shell, tokens->items + 1))
            fprintf(stderr, "Error: %s: %s\n", command->name,
                    shell->fat.error ? shell->fat.error : "operation failed");
        return true;
    }
    fprintf(stderr, "Error: unknown command: %s\n", tokens->items[0]);
    return true;
}

int main(int argc, char **argv)
{
    if (argc != 2) {
        fprintf(stderr, "Usage: %s FAT32_IMAGE\n", argv[0]);
        return EXIT_FAILURE;
    }

    Shell shell = {0};
    if (!mount_image(&shell.fat, argv[1])) {
        fprintf(stderr, "Error: %s: %s\n", argv[1], shell.fat.error);
        if (shell.fat.image)
            fclose(shell.fat.image);
        return EXIT_FAILURE;
    }
    const char *base = strrchr(argv[1], '/');
    shell.image_name = base ? base + 1 : argv[1];
    shell.cwd = shell.fat.root;
    shell.path = malloc(2);
    if (!shell.path) {
        fprintf(stderr, "Error: out of memory\n");
        fclose(shell.fat.image);
        return EXIT_FAILURE;
    }
    strcpy(shell.path, "/");

    bool running = true;
    while (running) {
        printf("%s%s%s> ", shell.image_name, shell.path, shell.path[1] ? "/" : "");
        fflush(stdout);
        char *input = get_input();
        if (!input)
            break;
        tokenlist *tokens = get_tokens(input);
        if (tokens) {
            running = run_command(&shell, tokens);
            free_tokens(tokens);
        } else {
            fprintf(stderr, "Error: invalid quoting or insufficient memory\n");
        }
        free(input);
    }
    for (size_t i = 0; i < OPEN_LIMIT; ++i)
        free(shell.files[i].path);
    free(shell.path);
    if (fclose(shell.fat.image) != 0) {
        fprintf(stderr, "Error: cannot close image\n");
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}
