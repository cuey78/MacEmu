//! Basilisk II preferences file format.
//!
//! The original emulator stores preferences as a flat text file with one
//! `keyword value` per line (see `BasiliskII/src/prefs.cpp`). Values may be
//! strings, booleans ("true"/"false") or integers. We keep the full parsed
//! file as an ordered list of entries so round-trips preserve unknown keys,
//! ordering and comments-free structure exactly as the emulator writes it.

use std::collections::HashMap;
use std::fs;
use std::path::{Path, PathBuf};

#[derive(Debug, Clone, PartialEq, Eq)]
pub enum PrefsValue {
    Str(String),
    Bool(bool),
    Int(i64),
}

impl PrefsValue {
    pub fn as_str(&self) -> Option<&str> {
        match self {
            PrefsValue::Str(s) => Some(s),
            _ => None,
        }
    }
    pub fn as_bool(&self) -> Option<bool> {
        match self {
            PrefsValue::Bool(b) => Some(*b),
            _ => None,
        }
    }
    pub fn as_int(&self) -> Option<i64> {
        match self {
            PrefsValue::Int(i) => Some(*i),
            _ => None,
        }
    }
}

/// The whole prefs file: ordered entries plus a name->index map.
pub struct Prefs {
    pub entries: Vec<(String, PrefsValue)>,
    index: HashMap<String, usize>,
}

impl Prefs {
    pub fn new() -> Self {
        Prefs { entries: Vec::new(), index: HashMap::new() }
    }

    /// Load from a file; missing file yields empty prefs (not an error).
    pub fn load(path: &Path) -> Self {
        let mut prefs = Prefs::new();
        let Ok(text) = fs::read_to_string(path) else { return prefs };
        for line in text.lines() {
            let line = line.trim_end();
            if line.is_empty() || line.starts_with('#') || line.starts_with(';') {
                continue;
            }
            // Keyword terminated by whitespace, value is the rest.
            let mut chars = line.char_indices();
            let split = chars.find(|(_, c)| c.is_whitespace()).map(|(i, _)| i);
            let (keyword, value) = match split {
                Some(i) => (&line[..i], line[i..].trim_start()),
                None => (line, ""),
            };
            if keyword.is_empty() {
                continue;
            }
            let val = if value == "true" {
                PrefsValue::Bool(true)
            } else if value == "false" {
                PrefsValue::Bool(false)
            } else if let Some(i) = value.parse::<i64>().ok().filter(|i| i.to_string() == value) {
                PrefsValue::Int(i)
            } else {
                PrefsValue::Str(value.to_string())
            };
            // Push, don't set(): keys like "disk" and "redir" repeat.
            prefs.entries.push((keyword.to_string(), val));
        }
        prefs.reindex();
        prefs
    }

    pub fn set(&mut self, keyword: &str, value: PrefsValue) {
        match self.index.get(keyword) {
            Some(&i) => self.entries[i].1 = value,
            None => {
                self.index.insert(keyword.to_string(), self.entries.len());
                self.entries.push((keyword.to_string(), value));
            }
        }
    }

    pub fn get(&self, keyword: &str) -> Option<&PrefsValue> {
        self.index.get(keyword).map(|&i| &self.entries[i].1)
    }

    pub fn get_str(&self, keyword: &str) -> Option<String> {
        self.get(keyword).and_then(|v| v.as_str()).map(|s| s.to_string())
    }

    pub fn get_bool(&self, keyword: &str) -> Option<bool> {
        self.get(keyword).and_then(|v| v.as_bool())
    }

    pub fn get_int(&self, keyword: &str) -> Option<i64> {
        self.get(keyword).and_then(|v| v.as_int())
    }

    /// All values for a keyword that can repeat (rom, floppy, hardfile, ...).
    pub fn get_all(&self, keyword: &str) -> Vec<String> {
        self.entries
            .iter()
            .filter(|(k, _)| k == keyword)
            .filter_map(|(_, v)| v.as_str())
            .map(|s| s.to_string())
            .collect()
    }

    /// Remove every entry with the keyword.
    #[allow(dead_code)]
    pub fn remove_all(&mut self, keyword: &str) {
        self.entries.retain(|(k, _)| k != keyword);
        self.reindex();
    }

    /// Append a value for a repeating keyword (rom, floppy, hardfile, ...).
    pub fn set_str_append(&mut self, keyword: &str, value: &str) {
        self.entries.push((keyword.to_string(), PrefsValue::Str(value.to_string())));
        self.reindex();
    }

    /// Remove one occurrence of a repeating keyword's value.
    pub fn remove_list_item(&mut self, keyword: &str, value: &str) {
        if let Some(pos) = self
            .entries
            .iter()
            .position(|(k, v)| k == keyword && v.as_str() == Some(value))
        {
            self.entries.remove(pos);
            self.reindex();
        }
    }

    /// Rebuild the name->index map after the entry list changed shape.
    fn reindex(&mut self) {
        self.index.clear();
        for (i, (k, _)) in self.entries.iter().enumerate() {
            self.index.entry(k.clone()).or_insert(i);
        }
    }

    /// Write in the emulator's format: `keyword value\n` per entry.
    pub fn save(&self, path: &Path) -> std::io::Result<()> {
        let mut out = String::new();
        for (k, v) in &self.entries {
            match v {
                PrefsValue::Str(s) => {
                    out.push_str(k);
                    out.push(' ');
                    out.push_str(s);
                    out.push('\n');
                }
                PrefsValue::Bool(b) => {
                    out.push_str(k);
                    out.push(' ');
                    out.push_str(if *b { "true" } else { "false" });
                    out.push('\n');
                }
                PrefsValue::Int(i) => {
                    out.push_str(k);
                    out.push(' ');
                    out.push_str(&i.to_string());
                    out.push('\n');
                }
            }
        }
        fs::write(path, out)
    }
}

/// Default prefs file location, matching the emulator's Unix behaviour.
pub fn default_prefs_path() -> PathBuf {
    if let Ok(home) = std::env::var("HOME") {
        return Path::new(&home).join(".basilisk_ii_prefs");
    }
    PathBuf::from(".basilisk_ii_prefs")
}
#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn repeated_keys_survive_a_round_trip() {
        let path = std::env::temp_dir().join("b2prefs_roundtrip_test");
        let text = "disk /a.img\ndisk /b.img\nredir tcp:1:2\nredir tcp:3:4\nramsize 8388608\nx 007\nfpu false\n";
        fs::write(&path, text).unwrap();
        let prefs = Prefs::load(&path);
        assert_eq!(prefs.get_all("disk"), ["/a.img", "/b.img"]);
        prefs.save(&path).unwrap();
        assert_eq!(fs::read_to_string(&path).unwrap(), text);
        fs::remove_file(&path).unwrap();
    }
}
