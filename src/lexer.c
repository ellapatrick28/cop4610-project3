#include "lexer.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

char *get_input(void)
{
    size_t length = 0, capacity = 128;
    char *buffer = malloc(capacity);
    if (!buffer)
        return NULL;
    int ch;
    while ((ch = getchar()) != EOF && ch != '\n') {
        if (length + 1 == capacity) {
            if (capacity > (size_t)-1 / 2)
                break;
            capacity *= 2;
            char *larger = realloc(buffer, capacity);
            if (!larger)
                break;
            buffer = larger;
        }
        buffer[length++] = (char)ch;
    }
    if ((ch == EOF && !length) || (ch != EOF && ch != '\n')) {
        free(buffer);
        return NULL;
    }
    buffer[length] = '\0';
    return buffer;
}

tokenlist *new_tokenlist(void)
{
    return calloc(1, sizeof(tokenlist));
}

bool add_token(tokenlist *tokens, const char *item, size_t length)
{
    char *copy = malloc(length + 1);
    if (!copy)
        return false;
    char **items = realloc(tokens->items, (tokens->size + 2) * sizeof(*items));
    if (!items) {
        free(copy);
        return false;
    }
    memcpy(copy, item, length);
    copy[length] = '\0';
    tokens->items = items;
    items[tokens->size++] = copy;
    items[tokens->size] = NULL;
    return true;
}

tokenlist *get_tokens(char *input)
{
    tokenlist *tokens = new_tokenlist();
    if (!tokens)
        return NULL;
    char *cursor = input;
    while (*cursor) {
        if (isspace((unsigned char)*cursor)) {
            ++cursor;
            continue;
        }
        char *start = cursor;
        if (*cursor == '"') {
            ++cursor;
            while (*cursor && *cursor != '"')
                ++cursor;
            if (!*cursor)
                goto invalid;
            ++cursor;
            if (*cursor && !isspace((unsigned char)*cursor))
                goto invalid;
        } else {
            while (*cursor && !isspace((unsigned char)*cursor) && *cursor != '"')
                ++cursor;
            if (*cursor == '"')
                goto invalid;
        }
        if (!add_token(tokens, start, (size_t)(cursor - start))) {
            free_tokens(tokens);
            return NULL;
        }
    }
    return tokens;

invalid:
    free_tokens(tokens);
    return NULL;
}

void free_tokens(tokenlist *tokens)
{
    for (size_t i = 0; i < tokens->size; ++i)
        free(tokens->items[i]);
    free(tokens->items);
    free(tokens);
}
