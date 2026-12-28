//! Preference schema: sections and widget descriptors, mapped from the
//! original `BasiliskII/src/prefs_items.cpp` (common_prefs_items) plus the
//! Unix platform items. Layout is Dolphin-style: sidebar of sections, each
//! section a column of option widgets.

/// Section names in sidebar order.
#[allow(dead_code)]
pub const SECTIONS: &[&str] = &[
    "System",
    "CPU",
    "Display",
    "Sound",
    "Storage",
    "Serial",
    "Network",
    "Input",
    "Advanced",
];

/// A widget row inside a section. Read/write logic lives in ui.rs.
#[derive(Debug, Clone)]
pub enum Widget {
    /// Titled group containing child rows.
    #[allow(dead_code)]
    Group(String, Vec<Widget>),
    /// Label + text entry bound to a single string key.
    Entry { label: String, key: String, hint: String },
    /// Label + file chooser button bound to a single string key.
    FilePick { label: String, key: String },
    /// Label + switch bound to a bool key.
    Toggle { label: String, key: String, desc: String },
    /// Label + combo bound to an int key with fixed choices.
    Combo { label: String, key: String, choices: Vec<(String, i64)>, desc: String },
    /// Label + spin button bound to an int key.
    Spin { label: String, key: String, min: i64, max: i64, step: i64, desc: String, unit_mb: bool },
    /// Repeating string key shown as an editable list with add/remove.
    List { label: String, key: String, desc: String },
    /// Special: serial port A/B (string keys seriala/serialb).
    SerialPick { label: String, key: String },
    /// Special: redir forwards (repeating "host:port guest:port").
    RedirList,
}

/// Model ID choices. `modelid` is the Gestalt ID minus 6; names and IDs come
/// from MacDesc in `BasiliskII/src/rom_patches.cpp`.
pub fn model_choices() -> Vec<(String, i64)> {
    [
        ("Mac II", 0),
        ("Mac IIx", 1),
        ("Mac IIcx", 2),
        ("Mac SE/030", 3),
        ("Mac Portable", 4),
        ("Mac IIci", 5),
        ("Mac IIfx", 7),
        ("Mac Classic", 11),
        ("Mac IIsi", 12),
        ("Mac LC", 13),
        ("Quadra 900", 14),
        ("PowerBook 170", 15),
        ("Quadra 700", 16),
        ("Classic II", 17),
        ("PowerBook 100", 18),
        ("PowerBook 140", 19),
        ("Quadra 950", 20),
        ("Mac LCIII/Performa 450", 21),
        ("PowerBook Duo 210", 23),
        ("Centris 650", 24),
        ("PowerBook Duo 230", 26),
        ("PowerBook 180", 27),
        ("PowerBook 160", 28),
        ("Quadra 800", 29),
        ("Quadra 650", 30),
        ("Mac LCII", 31),
        ("PowerBook Duo 250", 32),
        ("Mac IIvi", 38),
        ("Mac IIvm/Performa 600", 39),
        ("Mac IIvx", 42),
        ("Color Classic/Performa 250", 43),
        ("PowerBook 165c", 44),
        ("Centris 610", 46),
        ("Quadra 610", 47),
        ("PowerBook 145", 48),
        ("Mac LC520", 50),
        ("Quadra/Centris 660AV", 54),
        ("Performa 46x", 56),
        ("PowerBook 180c", 65),
        ("PowerBook 520/520c/540/540c", 66),
        ("PowerBook Duo 270c", 71),
        ("Quadra 840AV", 72),
        ("Performa 550", 74),
        ("PowerBook 165", 78),
        ("PowerBook 190", 79),
        ("Mac TV", 82),
        ("Mac LC475/Performa 47x", 83),
        ("Mac LC575", 86),
        ("Quadra 605", 88),
        ("Quadra 630", 92),
        ("Mac LC580", 93),
        ("PowerBook Duo 280", 96),
        ("PowerBook Duo 280c", 97),
        ("PowerBook 150", 109),
    ]
    .iter()
    .map(|&(n, id)| (n.to_string(), id))
    .collect()
}

pub fn cpu_choices() -> Vec<(String, i64)> {
    vec![("68020".into(), 2), ("68030".into(), 3), ("68040".into(), 4)]
}

pub fn depth_choices() -> Vec<(String, i64)> {
    vec![
        ("Follow desktop".into(), 0),
        ("8 bit".into(), 8),
        ("16 bit".into(), 16),
        ("24/32 bit".into(), 32),
    ]
}

pub fn frameskip_choices() -> Vec<(String, i64)> {
    (0..=10).map(|i| (format!("{}", i), i)).collect()
}

pub fn window_scale_choices() -> Vec<(String, i64)> {
    vec![("1x".into(), 1), ("2x".into(), 2), ("4x".into(), 4)]
}

pub fn filter_choices() -> Vec<(String, i64)> {
    vec![
        ("Nearest (crisp)".into(), 0),
        ("Linear (smooth)".into(), 1),
    ]
}

pub fn keyboard_choices() -> Vec<(String, i64)> {
    vec![
        ("Apple Desktop Bus (standard)".into(), 5),
        ("ADB, no mouse port".into(), 4),
    ]
}

/// Serial device paths offered by the SerialPick widget.
pub const SERIAL_PATHS: &[&str] = &[
    "/dev/ttyS0",
    "/dev/ttyS1",
    "/dev/ttyS2",
    "/dev/ttyS3",
    "/dev/ttyUSB0",
    "/dev/ttyUSB1",
    "None",
];