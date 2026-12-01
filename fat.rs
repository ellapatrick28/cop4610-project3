use std::fs::{File, OpenOptions};
use std::io::{self, Read, Seek, SeekFrom, Write};
use std::path::Path;

pub const END: u32 = 0x0fff_ffff;
pub type Result<T> = std::result::Result<T, String>;

pub fn u16_at(data: &[u8], at: usize) -> u16 {
    u16::from_le_bytes([data[at], data[at + 1]])
}

pub fn u32_at(data: &[u8], at: usize) -> u32 {
    u32::from_le_bytes([data[at], data[at + 1], data[at + 2], data[at + 3]])
}

fn io_error(error: io::Error) -> String {
    error.to_string()
}

pub struct Fat {
    file: File,
    pub sector: u32,
    pub spc: u32,
    pub block: usize,
    pub clusters: u32,
    pub root: u32,
    pub fat_bytes: u64,
    pub image_size: u64,
    reserved: u32,
    copies: u32,
    active: u32,
    mirrored: bool,
    data: u64,
    fsinfo: u32,
    backup: u32,
    undo: Vec<(u64, Vec<u8>)>,
    allocation_changed: bool,
    next_free: u32,
}

impl Fat {
    pub fn open(path: &Path) -> Result<Self> {
        let mut file = OpenOptions::new()
            .read(true)
            .write(true)
            .open(path)
            .map_err(io_error)?;
        let image_size = file.metadata().map_err(io_error)?.len();
        let mut boot = [0; 512];
        file.read_exact(&mut boot).map_err(io_error)?;
        let sector = u32::from(u16_at(&boot, 11));
        let spc = u32::from(boot[13]);
        let reserved = u32::from(u16_at(&boot, 14));
        let copies = u32::from(boot[16]);
        let total = u64::from(u32_at(&boot, 32));
        let fat_sectors = u64::from(u32_at(&boot, 36));
        let flags = u16_at(&boot, 40);
        let mirrored = flags & 0x80 == 0;
        let active = if mirrored { 0 } else { u32::from(flags & 15) };
        let root = u32_at(&boot, 44);
        let first_data = u64::from(reserved) + u64::from(copies) * fat_sectors;
        if boot[510..512] != [0x55, 0xaa]
            || u16_at(&boot, 17) != 0
            || u16_at(&boot, 19) != 0
            || u16_at(&boot, 22) != 0
            || u16_at(&boot, 42) != 0
            || !matches!(sector, 512 | 1024 | 2048 | 4096)
            || !spc.is_power_of_two()
            || spc > 128
            || reserved == 0
            || fat_sectors == 0
            || active >= copies
            || first_data >= total
            || total * u64::from(sector) > image_size
        {
            return Err("invalid FAT32 boot sector".into());
        }
        let clusters = (total - first_data) / u64::from(spc);
        let fat_bytes = fat_sectors * u64::from(sector);
        if clusters > 0x0fff_ffee
            || clusters + 2 > fat_bytes / 4
            || root < 2
            || u64::from(root) >= clusters + 2
        {
            return Err("invalid FAT32 volume layout".into());
        }
        Ok(Self {
            file,
            sector,
            spc,
            block: (sector * spc) as usize,
            clusters: clusters as u32,
            root,
            fat_bytes,
            image_size,
            reserved,
            copies,
            active,
            mirrored,
            data: first_data * u64::from(sector),
            fsinfo: u32::from(u16_at(&boot, 48)),
            backup: u32::from(u16_at(&boot, 50)),
            undo: Vec::new(),
            allocation_changed: false,
            next_free: 2,
        })
    }

    pub fn read(&mut self, offset: u64, bytes: &mut [u8]) -> Result<()> {
        self.file.seek(SeekFrom::Start(offset)).map_err(io_error)?;
        self.file.read_exact(bytes).map_err(io_error)
    }

    fn write_raw(&mut self, offset: u64, bytes: &[u8]) -> Result<()> {
        self.file.seek(SeekFrom::Start(offset)).map_err(io_error)?;
        self.file.write_all(bytes).map_err(io_error)
    }

    pub fn write(&mut self, offset: u64, bytes: &[u8]) -> Result<()> {
        let mut original = vec![0; bytes.len()];
        self.read(offset, &mut original)?;
        self.undo.push((offset, original));
        self.write_raw(offset, bytes)
    }

    pub fn edit<T>(&mut self, action: impl FnOnce(&mut Self) -> Result<T>) -> Result<T> {
        let previous_hint = self.next_free;
        let result = action(self).and_then(|value| {
            if self.allocation_changed && self.fsinfo != 0 && self.fsinfo != 0xffff {
                self.invalidate_fsinfo(self.fsinfo)?;
                if self.backup != 0 {
                    self.invalidate_fsinfo(self.backup + self.fsinfo)?;
                }
            }
            self.file.flush().map_err(io_error)?;
            Ok(value)
        });
        self.allocation_changed = false;
        if result.is_ok() {
            self.undo.clear();
            return result;
        }
        self.next_free = previous_hint;
        let mut restored = true;
        while let Some((offset, bytes)) = self.undo.pop() {
            restored &= self.write_raw(offset, &bytes).is_ok();
        }
        if restored {
            result
        } else {
            Err("could not restore original image bytes".into())
        }
    }

    fn invalidate_fsinfo(&mut self, sector: u32) -> Result<()> {
        if sector >= self.reserved {
            return Ok(());
        }
        let offset = u64::from(sector) * u64::from(self.sector);
        let mut bytes = [0; 512];
        self.read(offset, &mut bytes)?;
        if u32_at(&bytes, 0) == 0x4161_5252
            && u32_at(&bytes, 484) == 0x6141_7272
            && u32_at(&bytes, 508) == 0xaa55_0000
        {
            self.write(offset + 488, &[0xff; 8])?;
        }
        Ok(())
    }

    pub fn valid_cluster(&self, cluster: u32) -> bool {
        (2..self.clusters + 2).contains(&cluster)
    }

    pub fn cluster_offset(&self, cluster: u32) -> u64 {
        self.data + u64::from(cluster - 2) * self.block as u64
    }

    fn fat_offset(&self, copy: u32, cluster: u32) -> u64 {
        u64::from(self.reserved) * u64::from(self.sector)
            + u64::from(copy) * self.fat_bytes
            + 4 * u64::from(cluster)
    }

    fn get(&mut self, cluster: u32) -> Result<u32> {
        let mut bytes = [0; 4];
        self.read(self.fat_offset(self.active, cluster), &mut bytes)?;
        Ok(u32::from_le_bytes(bytes) & END)
    }

    fn set(&mut self, cluster: u32, value: u32) -> Result<()> {
        for copy in 0..self.copies {
            if !self.mirrored && copy != self.active {
                continue;
            }
            let offset = self.fat_offset(copy, cluster);
            let mut bytes = [0; 4];
            self.read(offset, &mut bytes)?;
            let entry = (u32::from_le_bytes(bytes) & !END) | value;
            self.write(offset, &entry.to_le_bytes())?;
        }
        Ok(())
    }

    pub fn chain(&mut self, first: u32) -> Result<Vec<u32>> {
        let mut chain = Vec::new();
        if first == 0 {
            return Ok(chain);
        }
        let mut cluster = first;
        while self.valid_cluster(cluster) && chain.len() < self.clusters as usize {
            chain.push(cluster);
            cluster = self.get(cluster)?;
            if cluster >= 0x0fff_fff8 {
                return Ok(chain);
            }
        }
        Err("invalid or cyclic cluster chain".into())
    }

    pub fn extend(&mut self, chain: &mut Vec<u32>) -> Result<u32> {
        let mut cluster = self.next_free;
        while self.valid_cluster(cluster) && self.get(cluster)? != 0 {
            cluster += 1;
        }
        if !self.valid_cluster(cluster) {
            return Err("no free clusters".into());
        }
        self.write(self.cluster_offset(cluster), &vec![0; self.block])?;
        self.set(cluster, END)?;
        if let Some(&tail) = chain.last() {
            self.set(tail, cluster)?;
        }
        chain.push(cluster);
        self.next_free = cluster + 1;
        self.allocation_changed = true;
        Ok(cluster)
    }

    pub fn release(&mut self, chain: &[u32]) -> Result<()> {
        for &cluster in chain {
            self.set(cluster, 0)?;
            self.next_free = self.next_free.min(cluster);
        }
        self.allocation_changed |= !chain.is_empty();
        Ok(())
    }
}
