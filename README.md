# COP 4610 Project 3 · FAT32 File System Utility

`filesys` is a C99 shell for browsing and modifying a FAT32 disk image. It opens the image directly in user space. It uses the standard Rust library and does not require root access.

## Group Members and Division of Labor

**Group Number:** 4

| **Team Member** | **FSUID** |
|---|---|
| Ella Patrick | `ejp23e` |
| Kayla Saniei | `ks24b` |
| Brooke Bowes | `beb24` |

The following table lists the work covered by this project and the contributors for each part.

| **Part** | **Completed work** | **Contributor(s)** |
|---|---|---|
| 1. Mount | Parse the boot sector, report geometry, and close the image | Ella Patrick, Kayla Saniei |
| 2. Navigate | Track the current directory and traverse directory chains | Ella Patrick, Brooke Bowes |
| 3. Create | Create empty files and initialize directories | Ella Patrick, Kayla Saniei |
| 4. Read | Track open files, permissions, and offsets and read file data | Ella Patrick, Brooke Bowes |
| 5. Update | Write across clusters, rename entries, and move entries | Kayla Saniei, Brooke Bowes |
| 6. Delete | Remove entries and return their clusters to the free pool | Kayla Saniei, Brooke Bowes |
| Extra Credit | Extra credit work | Ella Patrick, Kayla Saniei, Brooke Bowes |

## File Listing

| File | Purpose |
| --- | --- |
| `src/main.rs` | Startup, interactive prompt, and input loop |
| `src/lexer.rs` | Tokenizes commands and double-quoted write strings |
| `src/fat.rs` | Volume geometry, FAT entries, allocation, and image I/O |
| `src/directory.rs` | Short names, directory traversal, and entry updates |
| `src/shell.rs` | Command dispatch and implementations, working directory, and open files |
| `Cargo.toml`, `Cargo.lock` | Cargo package configuration and lockfile |
| `.gitignore` | Excludes Cargo build output and disk images |

## Build and Run

From the project directory with Cargo and Rust 1.61 or newer:

```sh
cargo build --locked --offline
./target/debug/filesys /path/to/fat32.img
```

If the course image is still compressed, extract it with
`tar -xzf fat32.img.tar.gz`. The shell modifies the image passed on the command
line. Use a writable copy for testing. Run `cargo clean` to remove build products.

## Extra Credit
We completed this project in Rust to meet to project requirements


## Commands

| **Command** | **Behavior** |
|---|---|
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

Names refer to entries in the current directory. The shell uses FAT short names and skips long-name records. It can open up to ten files at once. Failed edits attempt to restore the bytes modified by that command. Use one writer per image. The in-memory undo records are lost if the process dies mid-edit.

## AI Tools Used

- **Claude:** Used as an AI-assisted coding tool during project development.
- **ChatGPT:** Used to assist with writing and organizing this README.
