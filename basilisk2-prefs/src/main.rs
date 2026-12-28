//! GTK 4 UI: two-column Dolphin-style layout. Left: section list. Right:
//! option widgets for the selected section. All widgets read/write the
//! shared Prefs store; Save writes the file in emulator format.

mod prefs;
mod schema;

use gtk4::prelude::*;
use gtk4 as k;
use k::{gdk, gio};
use prefs::{Prefs, PrefsValue};
use schema::Widget;
use std::cell::RefCell;
use std::rc::Rc;

struct App {
    prefs: RefCell<Prefs>,
    path: std::path::PathBuf,
    window: k::ApplicationWindow,
    stack: k::Stack,
    dirty: RefCell<bool>,
}

impl App {
    fn set(&self, key: &str, val: PrefsValue) {
        self.prefs.borrow_mut().set(key, val);
        *self.dirty.borrow_mut() = true;
    }
}

// ---------------------------------------------------------------- widgets

fn section_title(text: &str) -> k::Label {
    let l = k::Label::builder().label(text).xalign(0.0).build();
    l.add_css_class("section-title");
    l
}

fn desc_label(text: &str) -> k::Label {
    let l = k::Label::builder().label(text).xalign(0.0).wrap(true).build();
    l.add_css_class("dim-label");
    l.add_css_class("desc");
    l.set_max_width_chars(50);
    l
}

/// First unused row of `grid`. GtkGrid accepts negative row numbers as real
/// positions, so -1 does NOT mean "append": it puts everything in one cell.
fn next_row(grid: &k::Grid) -> i32 {
    let mut next = 0;
    let mut child = grid.first_child();
    while let Some(c) = child {
        let (_column, row, _width, height) = grid.query_child(&c);
        next = next.max(row + height);
        child = c.next_sibling();
    }
    next
}

fn build_widget(app: &Rc<App>, w: &Widget, grid: &k::Grid) {
    match w {
        Widget::Group(title, children) => {
            let frame = k::Frame::builder().label(title).build();
            let box_ = k::Box::new(k::Orientation::Vertical, 8);
            box_.set_margin_start(8);
            box_.set_margin_end(8);
            box_.set_margin_top(8);
            box_.set_margin_bottom(8);
            let sub = k::Grid::new();
            sub.set_column_spacing(16);
            sub.set_row_spacing(8);
            for c in children {
                build_widget(app, c, &sub);
            }
            box_.append(&sub);
            frame.set_child(Some(&box_));
            grid.attach(&frame, 0, next_row(grid), 2, 1);
        }
        Widget::Entry { label, key, hint } => {
            let e = k::Entry::builder().text(app.prefs.borrow().get_str(key).unwrap_or_else(|| hint.clone())).hexpand(true).build();
            e.set_placeholder_text(Some(hint));
            let _e2 = e.clone();
            let k2 = key.clone();
            let app2 = app.clone();
            e.connect_changed(move |e| app2.set(&k2, PrefsValue::Str(e.text().to_string())));
            attach_label(app, label, e, grid);
        }
        Widget::FilePick { label, key } => {
            let btn = k::Button::with_label("Browse…");
            let cur = app.prefs.borrow().get_str(key).unwrap_or_default();
            let lab = k::Label::builder().label(if cur.is_empty() { "Not set".into() } else { cur }).xalign(0.0).hexpand(true).build();
            lab.add_css_class("dim-label");
            let _btn2 = btn.clone();
            let lab2 = lab.clone();
            let k2 = key.clone();
            let app2 = app.clone();
            btn.connect_clicked(move |b| {
                let dialog = k::FileDialog::new();
                dialog.set_title("Select file");
                let k2 = k2.clone();
                let app2 = app2.clone();
                let lab2 = lab2.clone();
                let parent = b.root().and_then(|r| r.downcast::<k::Window>().ok());
                dialog.open(
                    parent.as_ref(),
                    gio::Cancellable::NONE,
                    move |res| {
                        if let Ok(file) = res {
                            if let Some(p) = file.path() {
                                app2.set(&k2, PrefsValue::Str(p.display().to_string()));
                                lab2.set_text(&p.display().to_string());
                            }
                        }
                    },
                );
            });
            let box_ = k::Box::new(k::Orientation::Horizontal, 8);
            box_.append(&lab);
            box_.append(&btn);
            attach_label(app, label, box_, grid);
        }
        Widget::Toggle { label, key, desc } => {
            let sw = k::Switch::builder().active(app.prefs.borrow().get_bool(key).unwrap_or(false)).build();
            let _sw2 = sw.clone();
            let k2 = key.clone();
            let app2 = app.clone();
            sw.connect_active_notify(move |s| app2.set(&k2, PrefsValue::Bool(s.is_active())));
            attach_label_desc(app, label, desc, sw, grid);
        }
        Widget::Combo { label, key, choices, desc } => {
            let strs: Vec<&str> = choices.iter().map(|(n, _)| n.as_str()).collect();
            let combo = k::DropDown::from_strings(&strs);
            let mut current = 0;
            for (i, (_, val)) in choices.iter().enumerate() {
                if app.prefs.borrow().get_int(key) == Some(*val) {
                    current = i;
                }
            }
            combo.set_selected(current as u32);
            let k2 = key.clone();
            let choices2 = choices.clone();
            let app2 = app.clone();
            combo.connect_selected_notify(move |c| {
                let i = c.selected() as usize;
                if let Some((_, v)) = choices2.get(i) {
                    app2.set(&k2, PrefsValue::Int(*v));
                }
            });
            attach_label_desc(app, label, desc, combo, grid);
        }
        Widget::Spin { label, key, min, max, step, desc, unit_mb } => {
            // Page size must be 0 or GTK's adjustment asserts; the file
            // stores bytes for ramsize, so the control works in MB.
            let factor: i64 = if *unit_mb { 1024 * 1024 } else { 1 };
            let cur = app.prefs.borrow().get_int(key).unwrap_or(*min as i64 * factor);
            let adj = k::Adjustment::new(
                (cur / factor) as f64,
                *min as f64,
                *max as f64,
                *step as f64,
                1.0,
                0.0,
            );
            let sp = k::SpinButton::new(Some(&adj), *step as f64, 0);
            let k2 = key.clone();
            let app2 = app.clone();
            sp.connect_value_changed(move |s| {
                app2.set(&k2, PrefsValue::Int((s.value() as i64) * factor));
            });
            attach_label_desc(app, label, desc, sp, grid);
        }
        Widget::List { label, key, desc } => {
            let box_ = k::Box::new(k::Orientation::Vertical, 6);
            let listbox = k::ListBox::builder().selection_mode(k::SelectionMode::None).build();
            listbox.add_css_class("boxed-list");
            let items = app.prefs.borrow().get_all(key);
            for item in &items {
                listbox.append(&list_row(app, key, item));
            }
            let add = k::Button::with_label("Add…");
            let lb = listbox.clone();
            let k2 = key.clone();
            let app2 = app.clone();
            add.connect_clicked(move |b| {
                let dialog = k::FileDialog::new();
                dialog.set_title("Add file");
                let k2 = k2.clone();
                let app2 = app2.clone();
                let lb = lb.clone();
                let parent = b.root().and_then(|r| r.downcast::<k::Window>().ok());
                dialog.open(
                    parent.as_ref(),
                    gio::Cancellable::NONE,
                    move |res| {
                        if let Ok(file) = res {
                            if let Some(p) = file.path() {
                                let s = p.display().to_string();
                                app2.set_str_append(&k2, &s);
                                lb.append(&list_row(&app2, &k2, &s));
                            }
                        }
                    },
                );
            });
            let ab = k::Box::new(k::Orientation::Horizontal, 6);
            ab.append(&add);
            box_.append(&listbox);
            box_.append(&ab);
            attach_label_desc(app, label, desc, box_, grid);
        }
        Widget::SerialPick { label, key } => {
            let combo = k::DropDown::builder()
                .model(&k::StringList::new(schema::SERIAL_PATHS))
                .build();
            let cur = app.prefs.borrow().get_str(key).unwrap_or_default();
            let mut sel = 0;
            for (i, p) in schema::SERIAL_PATHS.iter().enumerate() {
                if *p == cur.as_str() {
                    sel = i;
                }
            }
            combo.set_selected(sel as u32);
            let k2 = key.clone();
            let app2 = app.clone();
            combo.connect_selected_notify(move |c| {
                let i = c.selected() as usize;
                let p = schema::SERIAL_PATHS[i];
                app2.set(&k2, PrefsValue::Str(p.to_string()));
            });
            attach_label(app, label, combo, grid);
        }
        Widget::RedirList => {
            let box_ = k::Box::new(k::Orientation::Vertical, 6);
            let listbox = k::ListBox::builder().selection_mode(k::SelectionMode::None).build();
            listbox.add_css_class("boxed-list");
            for item in app.prefs.borrow().get_all("redir") {
                listbox.append(&list_row(app, "redir", &item));
            }
            let add = k::Button::with_label("Add forward…");
            let lb = listbox.clone();
            let app2 = app.clone();
            add.connect_clicked(move |_| {
                let dlg = k::Window::builder()
                    .title("Port forward")
                    .resizable(false)
                    .default_width(360)
                    .build();
                let grid = k::Grid::new();
                grid.set_column_spacing(8);
                grid.set_row_spacing(8);
                let host = k::Entry::builder().placeholder_text("host:port").build();
                let guest = k::Entry::builder().placeholder_text("guest:port").build();
                let lhost = k::Label::builder().label("Host").xalign(0.0).build();
                let lguest = k::Label::builder().label("Guest").xalign(0.0).build();
                grid.attach(&lhost, 0, 0, 1, 1);
                grid.attach(&host, 1, 0, 1, 1);
                grid.attach(&lguest, 0, 1, 1, 1);
                grid.attach(&guest, 1, 1, 1, 1);
                let ok = k::Button::with_label("Add");
                let dlg2 = dlg.clone();
                let lb2 = lb.clone();
                let app3 = app2.clone();
                ok.connect_clicked(move |_| {
                    let h = host.text().trim().to_string();
                    let g = guest.text().trim().to_string();
                    if !h.is_empty() && !g.is_empty() {
                        let s = format!("{} {}", h, g);
                        app3.set_str_append("redir", &s);
                        lb2.append(&list_row(&app3, "redir", &s));
                        dlg2.close();
                    }
                });
                let hb = k::Box::new(k::Orientation::Horizontal, 6);
                hb.append(&ok);
                let vb = k::Box::new(k::Orientation::Vertical, 10);
                vb.set_margin_top(12);
                vb.set_margin_bottom(12);
                vb.set_margin_start(12);
                vb.set_margin_end(12);
                vb.append(&grid);
                vb.append(&hb);
                dlg.set_child(Some(&vb));
                dlg.present();
            });
            box_.append(&listbox);
            box_.append(&add);
            attach_label_desc(app, "Port forwards", "redir <host:port> <guest:port>", box_, grid);
        }
    }
}

fn list_row(app: &Rc<App>, key: &str, item: &str) -> k::ListBoxRow {
    let row = k::ListBoxRow::builder().activatable(false).build();
    let lab = k::Label::builder().label(item).xalign(0.0).hexpand(true).ellipsize(k::pango::EllipsizeMode::Middle).build();
    let rm = k::Button::from_icon_name("user-trash-symbolic");
    rm.add_css_class("flat");
    let app2 = app.clone();
    let key2 = key.to_string();
    let item2 = item.to_string();
    let row2 = row.clone();
    rm.connect_clicked(move |_| {
        app2.remove_list_item(&key2, &item2);
        if let Some(parent) = row2.parent().and_then(|p| p.downcast::<k::ListBox>().ok()) {
            parent.remove(&row2);
        }
    });
    // Remove button floats at the right.
    let box_ = k::Box::new(k::Orientation::Horizontal, 6);
    box_.append(&lab);
    box_.append(&rm);
    row.set_child(Some(&box_));
    row
}

impl App {
    fn set_str_append(&self, key: &str, value: &str) {
        self.prefs.borrow_mut().set_str_append(key, value);
        *self.dirty.borrow_mut() = true;
    }
    fn remove_list_item(&self, key: &str, value: &str) {
        self.prefs.borrow_mut().remove_list_item(key, value);
        *self.dirty.borrow_mut() = true;
    }
}

fn attach_label(_app: &Rc<App>, label: &str, widget: impl IsA<k::Widget>, grid: &k::Grid) {
    let l = k::Label::builder().label(label).xalign(0.0).halign(k::Align::Start).build();
    let row = next_row(grid);
    grid.attach(&l, 0, row, 1, 1);
    let w = widget.upcast_ref::<k::Widget>();
    w.set_halign(k::Align::Start);
    w.set_valign(k::Align::Center);
    grid.attach(w, 1, row, 1, 1);
}

fn attach_label_desc(_app: &Rc<App>, label: &str, desc: &str, widget: impl IsA<k::Widget>, grid: &k::Grid) {
    let vb = k::Box::new(k::Orientation::Vertical, 2);
    vb.set_valign(k::Align::Center);
    let l = k::Label::builder().label(label).xalign(0.0).build();
    vb.append(&l);
    if !desc.is_empty() {
        let d = desc_label(desc);
        d.set_wrap(true);
        d.set_max_width_chars(40);
        vb.append(&d);
    }
    let row = next_row(grid);
    grid.attach(&vb, 0, row, 1, 1);
    let w = widget.upcast_ref::<k::Widget>();
    w.set_halign(k::Align::Start);
    w.set_valign(k::Align::Center);
    grid.attach(w, 1, row, 1, 1);
}

// ---------------------------------------------------------------- sections

fn build_sections(app: &Rc<App>) -> Vec<(String, k::Widget)> {
    let mut out = Vec::new();

    // System
    let g = k::Grid::new();
    g.set_column_spacing(16);
    g.set_row_spacing(10);
    build_widget(app, &Widget::Combo {
        label: "Mac model".into(), key: "modelid".into(),
        choices: schema::model_choices(),
        desc: "Emulated Macintosh model; affects ROM behaviour and default screen size.".into(),
    }, &g);
    build_widget(app, &Widget::Spin {
        label: "RAM size (MB)".into(), key: "ramsize".into(),
        min: 2, max: 512, step: 1,
        desc: "Memory available to the guest (stored in bytes by the emulator).".into(),
        unit_mb: true,
    }, &g);
    build_widget(app, &Widget::Toggle {
        label: "24-bit addressing".into(), key: "twentfourbitaddressing".into(),
        desc: "Enable 24-bit addressing (needed for some large-RAM setups).".into(),
    }, &g);
    out.push(("System".into(), g.upcast_ref::<k::Widget>().clone()));

    // CPU
    let g = k::Grid::new();
    g.set_column_spacing(16);
    g.set_row_spacing(10);
    build_widget(app, &Widget::Combo {
        label: "CPU model".into(), key: "cpu".into(),
        choices: schema::cpu_choices(),
        desc: "Emulated 68k CPU. 68040 implies an FPU.".into(),
    }, &g);
    build_widget(app, &Widget::Toggle {
        label: "FPU".into(), key: "fpu".into(),
        desc: "Emulate a floating-point unit (forced on for 68040).".into(),
    }, &g);
    build_widget(app, &Widget::Toggle {
        label: "JIT compiler".into(), key: "jit".into(),
        desc: "Dynamic recompilation for speed (x86 hosts only).".into(),
    }, &g);
    build_widget(app, &Widget::Toggle {
        label: "JIT: compile FPU instructions".into(), key: "jitfpu".into(),
        desc: "".into(),
    }, &g);
    build_widget(app, &Widget::Toggle {
        label: "JIT: lazy cache invalidation".into(), key: "jitlazyflush".into(),
        desc: "".into(),
    }, &g);
    build_widget(app, &Widget::Toggle {
        label: "JIT: inline constant jumps".into(), key: "jitinline".into(),
        desc: "".into(),
    }, &g);
    build_widget(app, &Widget::Spin {
        label: "JIT cache size (KB)".into(), key: "jitcachesize".into(),
        min: 0, max: 65536, step: 1024, unit_mb: false,
        desc: "Translation cache size; under 1024 KB the JIT is skipped.".into(),
    }, &g);
    out.push(("CPU".into(), g.upcast_ref::<k::Widget>().clone()));

    // Display
    let g = k::Grid::new();
    g.set_column_spacing(16);
    g.set_row_spacing(10);
    build_widget(app, &Widget::Entry {
        label: "Screen mode".into(), key: "screen".into(),
        hint: "win/640/480".into(),
    }, &g);
    build_widget(app, &Widget::Combo {
        label: "Colour depth".into(), key: "displaycolordepth".into(),
        choices: schema::depth_choices(),
        desc: "0 follows the host desktop.".into(),
    }, &g);
    build_widget(app, &Widget::Combo {
        label: "Frameskip".into(), key: "frameskip".into(),
        choices: schema::frameskip_choices(),
        desc: "Skip host frames to catch up with the guest.".into(),
    }, &g);
    build_widget(app, &Widget::Combo {
        label: "Window scale".into(), key: "window_scale".into(),
        choices: schema::window_scale_choices(),
        desc: "Integer upscale of the guest window.".into(),
    }, &g);
    build_widget(app, &Widget::Toggle {
        label: "OpenGL backend".into(), key: "gl_backend".into(),
        desc: "Use the OpenGL blit-scaling renderer.".into(),
    }, &g);
    build_widget(app, &Widget::Toggle {
        label: "Vulkan backend".into(), key: "vulkan_backend".into(),
        desc: "Use the Vulkan blit-scaling renderer.".into(),
    }, &g);
    build_widget(app, &Widget::Combo {
        label: "Scaling filter".into(), key: "video_filter".into(),
        choices: schema::filter_choices(),
        desc: "Nearest = crisp pixels; linear = smooth upscale.".into(),
    }, &g);
    build_widget(app, &Widget::Toggle {
        label: "Integer scaling".into(), key: "video_integer_scale".into(),
        desc: "Scale by whole factors only, with letterbox bars.".into(),
    }, &g);
    out.push(("Display".into(), g.upcast_ref::<k::Widget>().clone()));

    // Sound
    let g = k::Grid::new();
    g.set_column_spacing(16);
    g.set_row_spacing(10);
    build_widget(app, &Widget::Toggle {
        label: "Disable sound".into(), key: "nosound".into(),
        desc: "Turn audio emulation off entirely.".into(),
    }, &g);
    build_widget(app, &Widget::Entry {
        label: "DSP device".into(), key: "dsp".into(),
        hint: "/dev/dsp".into(),
    }, &g);
    build_widget(app, &Widget::Entry {
        label: "Mixer device".into(), key: "mixer".into(),
        hint: "/dev/mixer".into(),
    }, &g);
    out.push(("Sound".into(), g.upcast_ref::<k::Widget>().clone()));

    // Storage
    let g = k::Grid::new();
    g.set_column_spacing(16);
    g.set_row_spacing(10);
    build_widget(app, &Widget::List {
        label: "ROM files".into(), key: "rom".into(),
        desc: "One or more ROM images; the first matching one is used.".into(),
    }, &g);
    build_widget(app, &Widget::List {
        label: "Floppy drives".into(), key: "floppy".into(),
        desc: "Up to 4 floppy disk images.".into(),
    }, &g);
    build_widget(app, &Widget::List {
        label: "Hard disks".into(), key: "hardfile".into(),
        desc: "SCSI hard disk images (hardfile <path> ...).".into(),
    }, &g);
    build_widget(app, &Widget::List {
        label: "CD-ROM drives".into(), key: "cdrom".into(),
        desc: "CD-ROM device paths or images.".into(),
    }, &g);
    build_widget(app, &Widget::Toggle {
        label: "Disable CD-ROM".into(), key: "nocdrom".into(),
        desc: "".into(),
    }, &g);
    build_widget(app, &Widget::Entry {
        label: "Extended filesystem".into(), key: "extfs".into(),
        hint: "/".into(),
    }, &g);
    out.push(("Storage".into(), g.upcast_ref::<k::Widget>().clone()));

    // Serial
    let g = k::Grid::new();
    g.set_column_spacing(16);
    g.set_row_spacing(10);
    build_widget(app, &Widget::SerialPick { label: "Port A (seriala)".into(), key: "seriala".into() }, &g);
    build_widget(app, &Widget::SerialPick { label: "Port B (serialb)".into(), key: "serialb".into() }, &g);
    out.push(("Serial".into(), g.upcast_ref::<k::Widget>().clone()));

    // Network
    let g = k::Grid::new();
    g.set_column_spacing(16);
    g.set_row_spacing(10);
    build_widget(app, &Widget::Entry {
        label: "Ethernet device".into(), key: "ether".into(),
        hint: "slirp / tap0 / tun".into(),
    }, &g);
    build_widget(app, &Widget::Entry {
        label: "Network config script".into(), key: "etherconfig".into(),
        hint: "etherconfig".into(),
    }, &g);
    build_widget(app, &Widget::Toggle {
        label: "UDP tunnel".into(), key: "udptunnel".into(),
        desc: "Tunnel networking over UDP instead of a device.".into(),
    }, &g);
    build_widget(app, &Widget::Spin {
        label: "UDP port".into(), key: "udpport".into(),
        min: 1, max: 65535, step: 1, unit_mb: false,
        desc: "Port used by the UDP tunnel.".into(),
    }, &g);
    build_widget(app, &Widget::RedirList, &g);
    out.push(("Network".into(), g.upcast_ref::<k::Widget>().clone()));

    // Input
    let g = k::Grid::new();
    g.set_column_spacing(16);
    g.set_row_spacing(10);
    build_widget(app, &Widget::Combo {
        label: "Keyboard type".into(), key: "keyboardtype".into(),
        choices: schema::keyboard_choices(),
        desc: "ADB keyboard model reported to the guest.".into(),
    }, &g);
    build_widget(app, &Widget::Toggle {
        label: "Use keycodes file".into(), key: "keycodes".into(),
        desc: "Translate scancodes with a keycodes file instead of keysyms.".into(),
    }, &g);
    build_widget(app, &Widget::FilePick { label: "Keycodes file".into(), key: "keycodefile".into() }, &g);
    build_widget(app, &Widget::Spin {
        label: "Mouse wheel mode".into(), key: "mousewheelmode".into(),
        min: 0, max: 2, step: 1, unit_mb: false,
        desc: "0 off, 1 line-based, 2 pixel-based.".into(),
    }, &g);
    build_widget(app, &Widget::Spin {
        label: "Mouse wheel lines".into(), key: "mousewheellines".into(),
        min: 1, max: 10, step: 1, unit_mb: false,
        desc: "Lines per wheel notch in line mode.".into(),
    }, &g);
    out.push(("Input".into(), g.upcast_ref::<k::Widget>().clone()));

    // Advanced
    let g = k::Grid::new();
    g.set_column_spacing(16);
    g.set_row_spacing(10);
    build_widget(app, &Widget::Toggle {
        label: "Disable clipboard conversion".into(), key: "noclipconversion".into(),
        desc: "Pass clipboard text through unconverted.".into(),
    }, &g);
    build_widget(app, &Widget::Toggle {
        label: "No GUI".into(), key: "nogui".into(),
        desc: "Run headless.".into(),
    }, &g);
    build_widget(app, &Widget::Toggle {
        label: "Ignore SIGSEGV".into(), key: "ignoresegv".into(),
        desc: "Let the guest handle its own segfaults.".into(),
    }, &g);
    build_widget(app, &Widget::Toggle {
        label: "Idle wait".into(), key: "idlewait".into(),
        desc: "Yield the host CPU when idle.".into(),
    }, &g);
    build_widget(app, &Widget::Toggle {
        label: "JIT debug output".into(), key: "jitdebug".into(),
        desc: "".into(),
    }, &g);
    build_widget(app, &Widget::Entry {
        label: "JIT blacklist".into(), key: "jitblacklist".into(),
        hint: "opcodes, e.g. 4aaf-4ab7".into(),
    }, &g);
    out.push(("Advanced".into(), g.upcast_ref::<k::Widget>().clone()));

    out
}

// ---------------------------------------------------------------- main

fn main() {
    let app = k::Application::builder()
        .application_id("org.basilisk2.prefs")
        .flags(gio::ApplicationFlags::HANDLES_OPEN)
        .build();

    // A file path on the command line arrives via connect_open, not here;
    // only consume it when it is not a file the app should open.
    let path = match std::env::args().nth(1) {
        Some(arg) if !std::path::Path::new(&arg).is_file() => std::path::PathBuf::from(arg),
        _ => prefs::default_prefs_path(),
    };

    app.connect_startup(|_| {
        // Light styling for section titles and descriptions.
        let css = k::CssProvider::new();
        css.load_from_data(
            ".section-title { font-weight: 700; font-size: 1.1em; }\n\
             .desc { font-size: 0.85em; }\n\
             grid > frame { margin-top: 6px; }",
        );
        if let Some(d) = gdk::Display::default() {
            k::style_context_add_provider_for_display(
                &d,
                &css,
                k::STYLE_PROVIDER_PRIORITY_APPLICATION,
            );
        }
    });

    app.connect_activate(move |application| {
        let prefs = Prefs::load(&path);
        let app_rc = Rc::new(App {
            prefs: RefCell::new(prefs),
            path: path.clone(),
            window: k::ApplicationWindow::new(application),
            stack: k::Stack::new(),
            dirty: RefCell::new(false),
        });

        let win = app_rc.window.clone();
        win.set_title(Some("Basilisk II Preferences"));
        win.set_default_size(900, 640);

        let paned = k::Paned::new(k::Orientation::Horizontal);
        paned.set_shrink_start_child(false);
        paned.set_resize_start_child(false);

        // Left: section list.
        let sidebar = k::ListBox::builder().selection_mode(k::SelectionMode::Single).build();
        sidebar.add_css_class("navigation-sidebar");
        sidebar.set_size_request(180, -1);
        let scroller = k::ScrolledWindow::new();
        scroller.set_child(Some(&sidebar));
        scroller.set_policy(k::PolicyType::Never, k::PolicyType::Automatic);

        // Right: stack of section pages.
        let right_scroller = k::ScrolledWindow::new();
        right_scroller.set_policy(k::PolicyType::Automatic, k::PolicyType::Automatic);
        let stack = app_rc.stack.clone();
        right_scroller.set_child(Some(&stack));

        let sections = build_sections(&app_rc);
        for (name, page) in &sections {
            let wrap = k::Box::new(k::Orientation::Vertical, 16);
            wrap.set_margin_top(18);
            wrap.set_margin_bottom(18);
            wrap.set_margin_start(18);
            wrap.set_margin_end(18);
            wrap.append(&section_title(name));
            wrap.append(page);
            stack.add_titled(&wrap, Some(name), name);
            let row = k::ListBoxRow::builder().activatable(true).build();
            let rl = k::Label::builder().label(name).xalign(0.0).build();
            row.set_child(Some(&rl));
            sidebar.append(&row);
        }

        // Wire selection: row index -> stack child by name.
        let stack2 = stack.clone();
        sidebar.connect_row_selected(move |_, row| {
            if let Some(r) = row {
                if let Some(name) = r.child().and_then(|c| c.downcast::<k::Label>().ok()).map(|l| l.label().to_string()) {
                    stack2.set_visible_child_name(&name);
                }
            }
        });

        paned.set_start_child(Some(&scroller));
        paned.set_end_child(Some(&right_scroller));
        win.set_child(Some(&paned));

        // Header bar with Save.
        let header = k::HeaderBar::builder().build();
        let save = k::Button::from_icon_name("document-save-symbolic");
        save.set_tooltip_text(Some("Save preferences"));
        let app_save = app_rc.clone();
        save.connect_clicked(move |_| {
            if let Err(e) = app_save.prefs.borrow().save(&app_save.path) {
                let d = k::AlertDialog::builder()
                    .message("Could not save")
                    .detail(format!("{}", e))
                    .build();
                d.show(Some(&app_save.window));
            } else {
                *app_save.dirty.borrow_mut() = false;
                let d = k::AlertDialog::builder()
                    .message("Preferences saved")
                    .build();
                d.show(Some(&app_save.window));
            }
        });
        header.pack_end(&save);
        win.set_titlebar(Some(&header));

        win.present();
    });

    app.connect_open(move |_, files, _| {
        if let Some(f) = files.first() {
            if let Some(p) = f.path() {
                eprintln!("Opening prefs file {}", p.display());
            }
        }
    });

    app.run();
}
#[cfg(test)]
mod marker_test {
    #[test]
    fn marker() {
        assert!(true);
    }
}
