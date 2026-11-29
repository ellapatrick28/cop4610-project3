# COP 4610 Project 3 · FAT32 File System Utility

`filesys` is a C99 shell for browsing and modifying a FAT32 disk image. It
opens the image directly in user space. It uses the standard C library and
does not require root access.

## Group Members and Division of Labor

Add the group members' names and FSUIDs and record who actually completed each
part before submitting. The following table lists the work covered by this
project.

| Part | Completed work | Contributor(s) |
| --- | --- | --- |
| 1. Mount | Parse the boot sector, report geometry, and close the image | |
| 2. Navigate | Track the current directory and traverse directory chains | |
| 3. Create | Create empty files and initialize directories | |
| 4. Read | Track open files, permissions, and offsets and read file data | |
| 5. Update | Write across clusters, rename entries, and move entries | |
| 6. Delete | Remove entries and return their clusters to the free pool | |

## File Listing

| File | Purpose |
| --- | --- |
| `src/main.c` | Image startup, interactive prompt, and command dispatch |
| `src/lexer.c`, `include/lexer.h` | Starter input and token-list interface with quoted strings and EOF handling |
| `src/fat.c`, `include/fat.h` | Boot sector, FAT entries, cluster chains, and image I/O |
| `src/directory.c` | Short names and directory lookup, insertion, and deletion |
| `src/navigation.c` | Image information, directory navigation, and listing |
| `src/file.c` | Open-file table, seek, read, and write |
| `src/edit.c` | File and directory creation, movement, and removal |
| `include/shell.h` | Shell state and command declarations |
| `Makefile` | Builds `bin/filesys` |
| `.gitignore` | Excludes build products and local disk images |

## Build and Run

From the project directory on linprog or another system with GCC and Make:

```sh
make
./bin/filesys /path/to/fat32.img
```

If the course image is still compressed, extract it with
`tar -xzf fat32.img.tar.gz`. The shell modifies the image passed on the command
line. Use a writable copy for testing. Run `make clean` to remove build products.

## Commands

| Command | Behavior |
| --- | --- |
| `info` | Show boot-sector geometry and image size |
| `ls` | List short names, including dot entries where present |
| `cd DIR` | Enter a directory or use `cd ..` to go up |
| `mkdir DIR` / `creat FILE` | Create a directory or an empty file |
| `open FILE MODE` | Open at offset zero using `-r`, `-w`, `-rw`, or `-wr` |
| `lsof` / `close FILE` | List open files or close a file |
| `lseek FILE OFFSET` | Set the offset to a byte position from zero through EOF |
| `read FILE SIZE` | Read up to SIZE bytes and advance the offset |
| `write FILE "text"` | Write text at the current offset and extend the file as needed |
| `mv NAME DEST` | Rename to an unused name or move into an existing directory |
| `rm FILE` / `rmdir DIR` | Remove a closed file or an empty directory |
| `exit` | Close the image and exit |

Names refer to entries in the current directory. The shell uses FAT short
names and skips long-name records. It can open up to ten files at once. Failed
edits attempt to restore the bytes modified by that command. Use one writer
per image. The in-memory undo records are lost if the process dies mid-edit.
