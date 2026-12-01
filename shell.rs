use std::io::Write;

use crate::directory::{self, Directory, Entry, DIRECTORY};
use crate::fat::{Fat, Result};
use crate::lexer::Token;

const OPEN_LIMIT: usize = 10;

struct OpenFile {
    position: u64,
    name: String,
    mode: String,
    offset: u32,
    path: String,
}

pub struct Shell {
    fat: Fat,
    cwd: u32,
    pub path: String,
    files: [Option<OpenFile>; OPEN_LIMIT],
}

fn join(parent: &str, name: &str) -> String {
    format!("{}/{}", parent.trim_end_matches('/'), name)
}

fn number(text: &str) -> Result<u64> {
    if text.is_empty() || !text.bytes().all(|byte| byte.is_ascii_digit()) {
        return Err("expected a nonnegative integer".into());
    }
    text.parse().map_err(|_| "number is too large".into())
}

impl Shell {
    pub fn new(fat: Fat) -> Self {
        Self {
            cwd: fat.root,
            path: "/".into(),
            files: Default::default(),
            fat,
        }
    }

    pub fn run(&mut self, tokens: &[Token<'_>], out: &mut impl Write) -> Result<bool> {
        let command = match tokens.first() {
            Some(token) if !token.quoted => token.text,
            Some(_) => return Err("invalid command name".into()),
            None => return Ok(true),
        };
        let expected = match command {
            "info" | "exit" | "ls" | "lsof" => 0,
            "cd" | "mkdir" | "creat" | "close" | "rm" | "rmdir" => 1,
            "open" | "read" | "write" | "lseek" | "mv" => 2,
            _ => return Err(format!("unknown command: {command}")),
        };
        let args = &tokens[1..];
        if args.len() != expected {
            return Err(format!("{command} expects {expected} argument(s)"));
        }
        if args
            .iter()
            .enumerate()
            .any(|(i, token)| token.quoted && (command != "write" || i != 1))
        {
            return Err(format!("{command}: unexpected quoted argument"));
        }
        let result = match command {
            "exit" => return Ok(false),
            "info" => self.info(out),
            "ls" => self.ls(out),
            "cd" => self.cd(args[0].text),
            "mkdir" => self.create(args[0].text, true),
            "creat" => self.create(args[0].text, false),
            "open" => self.open(args[0].text, args[1].text),
            "close" => self.close(args[0].text),
            "lsof" => self.lsof(out),
            "lseek" => self.seek(args[0].text, args[1].text),
            "read" => self.read(args[0].text, args[1].text, out),
            "write" if args[1].quoted => self.write(args[0].text, args[1].text),
            "write" => Err("write requires a double-quoted string".into()),
            "mv" => self.move_entry(args[0].text, args[1].text),
            "rm" => self.remove(args[0].text, false),
            "rmdir" => self.remove(args[0].text, true),
            _ => unreachable!(),
        };
        result
            .map(|()| true)
            .map_err(|message| format!("{command}: {message}"))
    }

    fn lookup(&mut self, name: &str) -> Result<Entry> {
        let key = directory::short_name(name)?;
        directory::find(&mut self.fat, self.cwd, &key)?
            .ok_or_else(|| "entry does not exist".into())
    }

    fn info(&self, out: &mut impl Write) -> Result<()> {
        let fat = &self.fat;
        writeln!(
            out,
            "Root cluster: {}\nBytes per sector: {}\nSectors per cluster: {}\n\
             Total clusters in data region: {}\nEntries in one FAT: {}\nImage size in bytes: {}",
            fat.root, fat.sector, fat.spc, fat.clusters, fat.fat_bytes / 4, fat.image_size
        ).map_err(|error| error.to_string())
    }

    fn cd(&mut self, name: &str) -> Result<()> {
        if name == "." || (name == ".." && self.cwd == self.fat.root) {
            return Ok(());
        }
        let entry = self.lookup(name)?;
        if !entry.is_dir() {
            return Err("entry is not a directory".into());
        }
        let mut cluster = entry.cluster();
        if name == ".." && cluster == 0 {
            cluster = self.fat.root;
        }
        Directory::open(&mut self.fat, cluster)?;
        if name == ".." {
            let (parent, _) = self.path.rsplit_once('/').unwrap_or(("", ""));
            let length = parent.len().max(1);
            self.path.truncate(length);
        } else {
            self.path = join(&self.path, &entry.display_name());
        }
        self.cwd = cluster;
        Ok(())
    }

    fn ls(&mut self, out: &mut impl Write) -> Result<()> {
        let mut directory = Directory::open(&mut self.fat, self.cwd)?;
        while let Some(entry) = directory.next(&mut self.fat)? {
            writeln!(out, "{}", entry.display_name()).map_err(|error| error.to_string())?;
        }
        Ok(())
    }

    fn create(&mut self, name: &str, is_dir: bool) -> Result<()> {
        let key = directory::new_name(name)?;
        let cwd = self.cwd;
        if directory::find(&mut self.fat, cwd, &key)?.is_some() {
            return Err("an entry with that name already exists".into());
        }
        self.fat.edit(|fat| {
            let mut entry = Entry::new(&key, if is_dir { DIRECTORY } else { 0x20 });
            if is_dir {
                entry.set_cluster(directory::initialize(fat, cwd)?);
            }
            directory::insert(fat, cwd, &entry)
        })
    }

    fn file(&mut self, name: &str) -> Result<Entry> {
        let entry = self.lookup(name)?;
        if entry.is_dir() {
            return Err("entry is a directory".into());
        }
        Ok(entry)
    }

    fn opened(&self, entry: &Entry) -> Option<usize> {
        self.files.iter().position(|slot| {
            slot.as_ref()
                .map_or(false, |file| file.position == entry.offset)
        })
    }

    fn require_open(&self, entry: &Entry, access: Option<char>) -> Result<usize> {
        let found = self.opened(entry).filter(|&index| {
            let file = self.files[index].as_ref().unwrap();
            access.map_or(true, |mode| file.mode.contains(mode))
        });
        found.ok_or_else(|| match access {
            Some('r') => "file is not open for reading".into(),
            Some('w') => "file is not open for writing".into(),
            _ => "file is not open".into(),
        })
    }

    fn open(&mut self, name: &str, mode: &str) -> Result<()> {
        let entry = self.file(name)?;
        if self.opened(&entry).is_some() {
            return Err("file is already open".into());
        }
        if !matches!(mode, "-r" | "-w" | "-rw" | "-wr") {
            return Err("mode must be -r, -w, -rw, or -wr".into());
        }
        let slot = self
            .files
            .iter_mut()
            .find(|slot| slot.is_none())
            .ok_or("open file limit reached")?;
        let name = entry.display_name();
        let path = join(&self.path, &name);
        *slot = Some(OpenFile {
            position: entry.offset,
            name,
            mode: mode.into(),
            offset: 0,
            path,
        });
        Ok(())
    }

    fn close(&mut self, name: &str) -> Result<()> {
        let entry = self.file(name)?;
        let index = self.require_open(&entry, None)?;
        self.files[index] = None;
        Ok(())
    }

    fn lsof(&self, out: &mut impl Write) -> Result<()> {
        let result = if self.files.iter().all(Option::is_none) {
            writeln!(out, "No files are open.")
        } else {
            writeln!(out, "Index  Name          Mode Offset      Path")
        };
        result.map_err(|error| error.to_string())?;
        for (index, file) in self.files.iter().enumerate() {
            if let Some(file) = file {
                writeln!(
                    out,
                    "{:<6} {:<13} {:<4} {:<11} {}",
                    index, file.name, file.mode, file.offset, file.path
                )
                .map_err(|error| error.to_string())?;
            }
        }
        Ok(())
    }

    fn seek(&mut self, name: &str, offset: &str) -> Result<()> {
        let entry = self.file(name)?;
        let index = self.require_open(&entry, None)?;
        let offset = number(offset)?;
        if offset > u64::from(entry.size()) {
            return Err("offset must be between zero and the file size".into());
        }
        self.files[index].as_mut().unwrap().offset = offset as u32;
        Ok(())
    }

    fn file_chain(&mut self, entry: &Entry) -> Result<Vec<u32>> {
        let chain = self.fat.chain(entry.cluster())?;
        if chain.len() as u64 * (self.fat.block as u64) < u64::from(entry.size()) {
            return Err("file size exceeds its cluster chain".into());
        }
        Ok(chain)
    }

    fn read(&mut self, name: &str, requested: &str, out: &mut impl Write) -> Result<()> {
        let entry = self.file(name)?;
        let index = self.require_open(&entry, Some('r'))?;
        let mut offset = self.files[index].as_ref().unwrap().offset;
        let available = entry
            .size()
            .checked_sub(offset)
            .ok_or("offset exceeds file size")?;
        let mut remaining = number(requested)?.min(u64::from(available)) as usize;
        let chain = self.file_chain(&entry)?;
        let mut buffer = [0; 4096];
        while remaining != 0 {
            let (position, available) = data_position(&self.fat, &chain, offset);
            let piece = available.min(remaining).min(buffer.len());
            self.fat.read(position, &mut buffer[..piece])?;
            out.write_all(&buffer[..piece])
                .map_err(|error| error.to_string())?;
            remaining -= piece;
            offset += piece as u32;
        }
        writeln!(out).map_err(|error| error.to_string())?;
        self.files[index].as_mut().unwrap().offset = offset;
        Ok(())
    }

    fn write(&mut self, name: &str, text: &str) -> Result<()> {
        let mut entry = self.file(name)?;
        let index = self.require_open(&entry, Some('w'))?;
        if text.is_empty() {
            return Ok(());
        }
        let mut offset = self.files[index].as_ref().unwrap().offset;
        if offset > entry.size() {
            return Err("offset exceeds file size".into());
        }
        let end = u32::try_from(text.len())
            .ok()
            .and_then(|len| offset.checked_add(len))
            .ok_or("write exceeds the maximum FAT32 file size")?;
        let mut chain = self.file_chain(&entry)?;
        self.fat.edit(|fat| {
            while chain.len() as u64 * (fat.block as u64) < u64::from(end) {
                fat.extend(&mut chain)?;
            }
            let mut bytes = text.as_bytes();
            while !bytes.is_empty() {
                let (position, available) = data_position(fat, &chain, offset);
                let piece = available.min(bytes.len());
                fat.write(position, &bytes[..piece])?;
                bytes = &bytes[piece..];
                offset += piece as u32;
            }
            if end > entry.size() {
                entry.set_cluster(chain[0]);
                entry.set_size(end);
                entry.store(fat)?;
            }
            Ok(())
        })?;
        self.files[index].as_mut().unwrap().offset = end;
        Ok(())
    }

    fn remove(&mut self, name: &str, is_dir: bool) -> Result<()> {
        let entry = self.lookup(name)?;
        if entry.is_dot() {
            return Err("cannot remove a dot entry".into());
        }
        if entry.is_dir() != is_dir {
            let message = if is_dir {
                "entry is not a directory"
            } else {
                "entry is a directory"
            };
            return Err(message.into());
        }
        if self.opened(&entry).is_some() {
            return Err("file is open".into());
        }
        let first = entry.cluster();
        if is_dir {
            let mut children = Directory::open(&mut self.fat, first)?;
            while let Some(child) = children.next(&mut self.fat)? {
                if !child.is_dot() {
                    return Err("directory is not empty".into());
                }
            }
        }
        let chain = self.fat.chain(first)?;
        self.fat.edit(|fat| {
            entry.delete(fat)?;
            fat.release(&chain)
        })
    }

    fn move_entry(&mut self, name: &str, destination: &str) -> Result<()> {
        let mut source = self.lookup(name)?;
        let key = directory::new_name(destination)?;
        if source.is_dot() {
            return Err("cannot move a dot entry".into());
        }
        if self.opened(&source).is_some() {
            return Err("file is open".into());
        }
        let old_name = source.display_name();
        let existing = directory::find(&mut self.fat, self.cwd, &key)?;
        let (target, new_path) = match existing {
            Some(entry) => {
                if !entry.is_dir() {
                    return Err("destination is a file".into());
                }
                let cluster = entry.cluster();
                if source.offset == entry.offset
                    || (source.is_dir() && source.cluster() == cluster)
                {
                    return Err("cannot move a directory into itself".into());
                }
                let mut source_key = [0; 11];
                source_key.copy_from_slice(&source.raw[..11]);
                if directory::find(&mut self.fat, cluster, &source_key)?.is_some() {
                    return Err("destination already contains that name".into());
                }
                let parent = join(&self.path, &entry.display_name());
                (Some(cluster), join(&parent, &old_name))
            }
            None => (None, join(&self.path, &Entry::new(&key, 0).display_name())),
        };
        let is_directory = source.is_dir();
        let old_path = join(&self.path, &old_name);
        self.fat.edit(|fat| {
            if let Some(cluster) = target {
                directory::insert(fat, cluster, &source)?;
                if is_directory {
                    let mut parent = directory::find(fat, source.cluster(), b"..         ")?
                        .filter(|entry| entry.is_dir())
                        .ok_or("directory is missing its parent entry")?;
                    parent.set_cluster(if cluster == fat.root { 0 } else { cluster });
                    parent.store(fat)?;
                }
                source.delete(fat)
            } else {
                source.delete(fat)?;
                source.rename(&key);
                source.store(fat)
            }
        })?;
        if is_directory {
            for file in self.files.iter_mut().flatten() {
                if let Some(relative) = file
                    .path
                    .strip_prefix(old_path.as_str())
                    .and_then(|suffix| suffix.strip_prefix('/'))
                {
                    file.path = join(&new_path, relative);
                }
            }
        }
        Ok(())
    }
}

fn data_position(fat: &Fat, chain: &[u32], offset: u32) -> (u64, usize) {
    let offset = offset as usize;
    let within = offset % fat.block;
    (
        fat.cluster_offset(chain[offset / fat.block]) + within as u64,
        fat.block - within,
    )
}
