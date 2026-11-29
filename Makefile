CC := gcc
CPPFLAGS := -Iinclude
CFLAGS := -std=c99 -g -Wall -Wextra -Wpedantic
SRC := $(wildcard src/*.c)
OBJ := $(patsubst src/%.c,obj/%.o,$(SRC))
EXEC := bin/filesys

all: $(EXEC)

$(EXEC): $(OBJ) | bin
	$(CC) $(LDFLAGS) $(OBJ) $(LDLIBS) -o $@

obj/%.o: src/%.c | obj
	$(CC) $(CPPFLAGS) $(CFLAGS) -MMD -MP -c $< -o $@

bin obj:
	mkdir -p $@

run: $(EXEC)
	$(EXEC) "$(IMAGE)"

clean:
	rm -rf obj bin

-include $(OBJ:.o=.d)

.PHONY: all run clean
