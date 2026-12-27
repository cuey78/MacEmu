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

/// Model ID choices (MacDesc from rom_patches.cpp; 0 = automatic).
pub fn model_choices() -> Vec<(String, i64)> {
    let mut v = vec![("Automatic".to_string(), 0i64)];
    let names = [
        "Macintosh Classic", "Macintosh Plus", "Macintosh SE", "Macintosh II",
        "Macintosh IIx", "Macintosh IIcx", "Macintosh SE/30", "Macintosh IIci",
        "Macintosh Portable", "Macintosh IIfx", "Macintosh Classic II",
        "Macintosh IIvi", "Macintosh LC", "Macintosh IIvx", "Macintosh LC II",
        "Macintosh LC III", "Macintosh Quadra 700", "Macintosh Quadra 900",
        "Macintosh Quadra 950", "Macintosh Centris 650", "Macintosh Quadra 600",
        "Macintosh Quadra 650", "Macintosh Centris 610", "Macintosh Quadra 800",
        "Macintosh Quadra 610", "Mac TV",
    ];
    for (i, n) in names.iter().enumerate() {
        v.push((n.to_string(), (i + 1) as i64));
    }
    // FPU-less variants (ids 27..52 in MacDesc order) and FPU variants
    // (83..111) follow the same table; include the useful ones.
    v.push(("Macintosh Classic (no FPU)".into(), 27));
    v.push(("Macintosh Plus (no FPU)".into(), 28));
    v.push(("Macintosh SE (no FPU)".into(), 29));
    v.push(("Macintosh SE/30 (no FPU)".into(), 34));
    v.push(("Macintosh IIci (no FPU)".into(), 35));
    v.push(("Macintosh Quadra 700 (no FPU)".into(), 44));
    v.push(("Mac TV".into(), 53));
    v.push(("Macintosh Classic (FPU)".into(), 83));
    v.push(("Macintosh SE/30 (FPU)".into(), 89));
    v.push(("Macintosh IIci (FPU)".into(), 90));
    v.push(("Macintosh Quadra 840AV".into(), 112));
    v.push(("Macintosh Quadra 660AV".into(), 113));
    v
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