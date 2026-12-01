use crate::fat::{u16_at, u32_at, Fat, Result};

pub const DIRECTORY: u8 = 0x10;
const SLOT: usize = 32;
pub type Name = [u8; 11];

pub fn short_name(name: &str) -> Result<Name> {
    let mut key = [b' '; 11];
    if name == "." || name == ".." {
        key[..name.len()].copy_from_slice(name.as_bytes());
        return Ok(key);
    }
    let (base, ext) = match name.split_once('.') {
        Some((base, ext)) if !ext.is_empty() => (base, ext),
        Some(_) => return Err("invalid FAT short name".into()),
        None => (name, ""),
    };
    if base.is_empty()
        || base.len() > 8
        || ext.len() > 3
        || base
            .bytes()
            .chain(ext.bytes())
            .any(|byte| !(0x21..=0x7e).contains(&byte) || b"\"*+,./:;<=>?[\\]|".contains(&byte))
    {
        return Err("invalid FAT short name".into());
    }
    key[..base.len()].copy_from_slice(base.as_bytes());
    key[8..8 + ext.len()].copy_from_slice(ext.as_bytes());
    key.make_ascii_uppercase();
    Ok(key)
}

pub fn new_name(name: &str) -> Result<Name> {
    let key = short_name(name)?;
    if key[0] == b'.' {
        return Err("invalid name for a new entry".into());
    }
    Ok(key)
}

pub struct Entry {
    pub raw: [u8; SLOT],
    pub offset: u64,
    long_slots: Vec<u64>,
}

impl Entry {
    pub fn new(key: &Name, attributes: u8) -> Self {
        let mut entry = Self {
            raw: [0; SLOT],
            offset: 0,
            long_slots: Vec::new(),
        };
        entry.rename(key);
        entry.raw[11] = attributes;
        entry
    }

    pub fn rename(&mut self, key: &Name) {
        self.raw[..11].copy_from_slice(key);
        self.raw[12] &= !0x18;
    }

    pub fn display_name(&self) -> String {
        fn part(bytes: &[u8]) -> &[u8] {
            let end = bytes
                .iter()
                .rposition(|&byte| byte != b' ')
                .map_or(0, |i| i + 1);
            &bytes[..end]
        }
        let mut base = part(&self.raw[..8]).to_vec();
        if base.first() == Some(&0x05) {
            base[0] = 0xe5;
        }
        let extension = part(&self.raw[8..11]);
        if !extension.is_empty() {
            base.push(b'.');
            base.extend_from_slice(extension);
        }
        String::from_utf8_lossy(&base).into_owned()
    }

    pub fn is_dot(&self) -> bool {
        self.raw.starts_with(b". ") || self.raw.starts_with(b".. ")
    }

    pub fn is_dir(&self) -> bool {
        self.raw[11] & DIRECTORY != 0
    }

    pub fn cluster(&self) -> u32 {
        (u32::from(u16_at(&self.raw, 20) & 0x0fff) << 16) | u32::from(u16_at(&self.raw, 26))
    }

    pub fn set_cluster(&mut self, cluster: u32) {
        let bytes = cluster.to_le_bytes();
        self.raw[20..22].copy_from_slice(&bytes[2..]);
        self.raw[26..28].copy_from_slice(&bytes[..2]);
    }

    pub fn size(&self) -> u32 {
        u32_at(&self.raw, 28)
    }

    pub fn set_size(&mut self, size: u32) {
        self.raw[28..32].copy_from_slice(&size.to_le_bytes());
    }

    pub fn store(&self, fat: &mut Fat) -> Result<()> {
        fat.write(self.offset, &self.raw)
    }

    pub fn delete(&self, fat: &mut Fat) -> Result<()> {
        for &offset in &self.long_slots {
            fat.write(offset, &[0xe5])?;
        }
        fat.write(self.offset, &[0xe5])
    }
}

struct Slots {
    chain: Vec<u32>,
    index: usize,
    within: usize,
}

impl Slots {
    fn new(fat: &mut Fat, cluster: u32) -> Result<Self> {
        if !fat.valid_cluster(cluster) {
            return Err("invalid directory cluster".into());
        }
        Ok(Self {
            chain: fat.chain(cluster)?,
            index: 0,
            within: 0,
        })
    }

    fn position(&self, fat: &Fat) -> Option<u64> {
        self.chain
            .get(self.index)
            .map(|&cluster| fat.cluster_offset(cluster) + self.within as u64)
    }

    fn next(&mut self, fat: &mut Fat) -> Result<Option<(u64, [u8; SLOT])>> {
        let offset = match self.position(fat) {
            Some(offset) => offset,
            None => return Ok(None),
        };
        let mut raw = [0; SLOT];
        fat.read(offset, &mut raw)?;
        self.within += SLOT;
        if self.within == fat.block {
            self.index += 1;
            self.within = 0;
        }
        Ok(Some((offset, raw)))
    }
}

pub struct Directory {
    slots: Slots,
}

impl Directory {
    pub fn open(fat: &mut Fat, cluster: u32) -> Result<Self> {
        Ok(Self {
            slots: Slots::new(fat, cluster)?,
        })
    }

    pub fn next(&mut self, fat: &mut Fat) -> Result<Option<Entry>> {
        let mut long_slots = Vec::new();
        while let Some((offset, raw)) = self.slots.next(fat)? {
            match (raw[0], raw[11]) {
                (0, _) => return Ok(None),
                (0xe5, _) => long_slots.clear(),
                (first, 0x0f) => {
                    if first & 0x40 != 0 {
                        long_slots.clear();
                    }
                    if long_slots.len() < 20 {
                        long_slots.push(offset);
                    }
                }
                (_, attrs) if attrs & 0x08 == 0 => {
                    return Ok(Some(Entry {
                        raw,
                        offset,
                        long_slots,
                    }));
                }
                _ => long_slots.clear(),
            }
        }
        Ok(None)
    }
}

pub fn find(fat: &mut Fat, dir: u32, key: &Name) -> Result<Option<Entry>> {
    let mut entries = Directory::open(fat, dir)?;
    while let Some(entry) = entries.next(fat)? {
        if entry.raw[..11].eq_ignore_ascii_case(key) {
            return Ok(Some(entry));
        }
    }
    Ok(None)
}

pub fn insert(fat: &mut Fat, dir: u32, entry: &Entry) -> Result<()> {
    let mut slots = Slots::new(fat, dir)?;
    while let Some((offset, raw)) = slots.next(fat)? {
        if raw[0] == 0 {
            if let Some(next) = slots.position(fat) {
                fat.write(next, &[0])?;
            }
        }
        if raw[0] == 0 || raw[0] == 0xe5 {
            return fat.write(offset, &entry.raw);
        }
    }
    let cluster = fat.extend(&mut slots.chain)?;
    fat.write(fat.cluster_offset(cluster), &entry.raw)
}

pub fn initialize(fat: &mut Fat, cwd: u32) -> Result<u32> {
    let cluster = fat.extend(&mut Vec::new())?;
    let mut dot = Entry::new(b".          ", DIRECTORY);
    let mut parent = Entry::new(b"..         ", DIRECTORY);
    dot.set_cluster(cluster);
    parent.set_cluster(if cwd == fat.root { 0 } else { cwd });
    let offset = fat.cluster_offset(cluster);
    fat.write(offset, &dot.raw)?;
    fat.write(offset + SLOT as u64, &parent.raw)?;
    Ok(cluster)
}
