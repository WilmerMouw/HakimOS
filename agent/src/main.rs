mod audio;
mod ext;
mod apps;
mod hakim;
mod know;
mod minecraft;
mod input;
mod mirror;
mod pcmstream;
mod shutdown;
mod overlay;
mod share;
mod webcam;
mod studio;
mod sysx;

use serde_json::{json, Map, Value};
use std::io::ErrorKind;
use std::net::{TcpListener, TcpStream};
use std::path::PathBuf;
use std::sync::Mutex;
use std::time::{Duration, Instant, SystemTime};
use tungstenite::handshake::server::{ErrorResponse, Request, Response};
use tungstenite::{Error, Message};

const SLOTS: usize = 4;
// Which program sits on which per-app slider. Slots stay put while the program lives.
static APP_SLOTS: Mutex<[Option<String>; SLOTS]> = Mutex::new([None, None, None, None]);

fn profile_path() -> PathBuf {
    let exe = std::env::current_exe().unwrap();
    exe.parent().unwrap().join("../profiles/default.json")
}

/// Programs the user told Studio to keep off the volume sliders (profile.audio.ignore), lower case, without ".exe".
fn ignored_apps() -> Vec<String> {
    static CACHE: Mutex<Option<(Option<SystemTime>, Vec<String>)>> = Mutex::new(None);
    let stamp = std::fs::metadata(profile_path()).and_then(|m| m.modified()).ok();
    let mut c = CACHE.lock().unwrap();
    if let Some((s, list)) = c.as_ref() {
        if *s == stamp {
            return list.clone();
        }
    }
    let list: Vec<String> = load_profile()
        .map(|p| {
            p["audio"]["ignore"].as_array().into_iter().flatten().filter_map(|v| v.as_str())
                .map(|s| s.trim().to_lowercase().trim_end_matches(".exe").to_string()).filter(|s| !s.is_empty()).collect()
        })
        .unwrap_or_default();
    *c = Some((stamp, list.clone()));
    list
}

fn load_profile() -> Result<Value, String> {
    let text = std::fs::read_to_string(profile_path()).map_err(|e| e.to_string())?;
    serde_json::from_str(&text).map_err(|e| e.to_string())
}

/// Only actions that appear in the profile on this PC may be triggered.
fn has_widget(profile: &Value, kind: &str) -> bool {
    profile["pages"].as_array().into_iter().flatten().any(|p| {
        p["widgets"].as_array().into_iter().flatten().any(|w| w["type"].as_str() == Some(kind))
    })
}

fn allowed(profile: &Value, action: &str) -> bool {
    profile["pages"].as_array().into_iter().flatten().any(|p| {
        p["widgets"].as_array().into_iter().flatten().any(|w| w["action"].as_str() == Some(action) || w["longAction"].as_str() == Some(action))
    })
}

/// Sent by the tablet's volume keys; stored in the profile so it survives a reboot.
fn set_sound_volume(value: Option<f64>) -> Result<(), String> {
    let v = value.ok_or("missing value")?.clamp(0.0, 100.0).round() as u32;
    let mut p = load_profile()?;
    let old = p["sounds"]["volume"].as_u64().unwrap_or(50);
    p["sounds"] = json!({"enabled": v > 0, "volume": if v > 0 { v as u64 } else { old }});
    let path = profile_path();
    let tmp = path.with_extension("tmp");
    std::fs::write(&tmp, serde_json::to_string_pretty(&p).unwrap()).map_err(|e| e.to_string())?;
    std::fs::rename(&tmp, &path).map_err(|e| e.to_string())
}

const REPO: &str = "https://github.com/WilmerMouw/HakimOS";

pub fn devices_path() -> PathBuf {
    profile_path().parent().unwrap().join("devices.json")
}

pub fn device_list() -> Vec<Value> {
    std::fs::read_to_string(devices_path()).ok().and_then(|t| serde_json::from_str(&t).ok()).unwrap_or_default()
}

pub fn forget_device(id: &str) -> Result<(), String> {
    let list: Vec<Value> = device_list().into_iter().filter(|d| d["id"].as_str() != Some(id)).collect();
    std::fs::write(devices_path(), serde_json::to_string_pretty(&list).unwrap()).map_err(|e| e.to_string())
}

/// A tablet says hello when it connects. Unknown ones are remembered and get the project page opened.
fn device_seen(id: &str, name: &str) {
    if id.is_empty() || id.len() > 64 || !id.bytes().all(|b| b.is_ascii_alphanumeric() || b == b'_' || b == b'-') {
        return;
    }
    let now = SystemTime::now().duration_since(SystemTime::UNIX_EPOCH).map(|d| d.as_secs()).unwrap_or(0);
    let mut list = device_list();
    match list.iter_mut().find(|d| d["id"].as_str() == Some(id)) {
        Some(d) => d["last_seen"] = now.into(),
        None => {
            list.push(json!({"id": id, "name": name.chars().take(40).collect::<String>(), "first_seen": now, "last_seen": now}));
            let _ = input::run(REPO);
        }
    }
    let _ = std::fs::write(devices_path(), serde_json::to_string_pretty(&list).unwrap());
}

fn widgets(profile: &Value) -> impl Iterator<Item = &Value> {
    profile["pages"].as_array().into_iter().flatten().flat_map(|p| p["widgets"].as_array().into_iter().flatten())
}

pub fn icon_path(id: &str) -> Option<PathBuf> {
    let ok = id.len() == 16 && id.bytes().all(|b| b.is_ascii_hexdigit());
    ok.then(|| profile_path().parent().unwrap().join("icons").join(format!("{id}.png")))
}

fn levels(meters: &audio::Meters) -> Value {
    let read = meters.read();
    let of = |key: &str| read.iter().find(|(k, _)| k == key).map(|e| e.1).unwrap_or(0);
    let mut m = Map::new();
    m.insert("volume".into(), of("volume").into());
    m.insert("mic".into(), of("mic").into());
    for (i, s) in APP_SLOTS.lock().unwrap().iter().enumerate() {
        m.insert(format!("app{i}"), s.as_deref().map(of).unwrap_or(0).into());
    }
    json!({"type": "levels", "values": m})
}

fn perform(action: &str, value: Option<f64>) -> Result<(), String> {
    let pct = || value.map(|x| x.clamp(0.0, 100.0).round() as u32).ok_or("missing value".to_string());
    match action {
        "volume.set" => audio::set(false, pct()?),
        "mic.set" => audio::set(true, pct()?),
        "volume.mute_toggle" => audio::toggle_mute(false),
        "mic.mute_toggle" => audio::toggle_mute(true),
        "system.lock" => input::lock(),
        "hakim.listen" => hakim::listen(),
        a if a.starts_with("ext:") => match ext::invoke(a, value) {
            Ok(Some(real)) => perform(&real, value),
            Ok(None) => Ok(()),
            Err(e) => Err(e),
        },
        a => {
            if let Some(k) = a.strip_prefix("keys:") {
                input::keys(k)
            } else if let Some(t) = a.strip_prefix("run:") {
                input::run(t)
            } else if let Some(i) = a.strip_prefix("app.set:").and_then(|i| i.parse::<usize>().ok()) {
                let name = APP_SLOTS.lock().unwrap().get(i).cloned().flatten();
                match name {
                    Some(n) => audio::set_app(&n, pct()?),
                    None => Ok(()),
                }
            } else {
                Err(format!("unknown action {a:?}"))
            }
        }
    }
}

fn state() -> Value {
    let mut m = Map::new();
    if let Ok((v, muted)) = audio::get(false) {
        m.insert("volume".into(), v.into());
        m.insert("muted".into(), muted.into());
    }
    if let Ok((v, muted)) = audio::get(true) {
        m.insert("mic".into(), v.into());
        m.insert("mic_muted".into(), muted.into());
    }
    let apps = audio::apps(&ignored_apps()).unwrap_or_default();
    let mut slots = APP_SLOTS.lock().unwrap();
    for s in slots.iter_mut() {
        if s.as_ref().is_some_and(|n| !apps.iter().any(|a| &a.name == n)) {
            *s = None;
        }
    }
    for a in &apps {
        if !slots.iter().any(|s| s.as_deref() == Some(&a.name)) {
            if let Some(free) = slots.iter_mut().find(|s| s.is_none()) {
                *free = Some(a.name.clone());
            }
        }
    }
    for (i, s) in slots.iter().enumerate() {
        let app = s.as_ref().and_then(|n| apps.iter().find(|a| &a.name == n));
        m.insert(format!("app{i}.name"), app.map(|a| a.name.clone()).unwrap_or_default().into());
        m.insert(format!("app{i}"), app.map(|a| a.volume as i64).unwrap_or(-1).into());
    }
    sysx::values(&mut m);
    m.extend(ext::values());
    json!({"type": "state", "values": m})
}

/// The PC's wall-clock time as seconds, counted as if the local time were UTC (the tablet runs in UTC).
#[cfg(windows)]
fn local_epoch() -> i64 {
    let t = unsafe { windows::Win32::System::SystemInformation::GetLocalTime() };
    let (y, m, d) = (t.wYear as i64, t.wMonth as i64, t.wDay as i64);
    let y2 = if m <= 2 { y - 1 } else { y };
    let era = y2.div_euclid(400);
    let yoe = y2 - era * 400;
    let doy = (153 * (if m > 2 { m - 3 } else { m + 9 }) + 2) / 5 + d - 1;
    let doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    let days = era * 146097 + doe - 719468;
    days * 86400 + t.wHour as i64 * 3600 + t.wMinute as i64 * 60 + t.wSecond as i64
}
#[cfg(not(windows))]
fn local_epoch() -> i64 {
    // `date +%s:%z` gives "1700000000:+0100": seconds since 1970 and the local offset
    let Ok(o) = std::process::Command::new("date").arg("+%s:%z").output() else { return 0 };
    let t = String::from_utf8_lossy(&o.stdout);
    let Some((secs, z)) = t.trim().split_once(':') else { return 0 };
    let secs: i64 = secs.parse().unwrap_or(0);
    let sign = if z.starts_with('-') { -1 } else { 1 };
    let digits = z.trim_start_matches(['+', '-']);
    let off = if digits.len() == 4 { digits[..2].parse::<i64>().unwrap_or(0) * 3600 + digits[2..].parse::<i64>().unwrap_or(0) * 60 } else { 0 };
    secs + sign * off
}

fn main() {
    let args: Vec<String> = std::env::args().collect();
    match args.get(1).map(String::as_str) {
        Some("--get") => return println!("{:?}", audio::get(false)),
        Some("--state") => return println!("{}", state()),
        Some("--studio") => return studio::open(),
        Some("--hakim-say") => return hakim::say_main(args.get(2).map(String::as_str).unwrap_or("")),
        Some("--hakim-try") => return hakim::try_main(),
        Some("--hakim-learn") => {
            if let Err(e) = hakim::learn_main() {
                eprintln!("hakim: {e}");
            }
            return;
        }
        Some("--hakim-ears") => {
            if let Err(e) = hakim::ears_main() {
                eprintln!("hakim: {e}");
            }
            return;
        }
        Some("--levels") => {
            state();
            let meters = audio::Meters::new();
            for _ in 0..15 {
                println!("{}", levels(&meters));
                std::thread::sleep(Duration::from_millis(200));
            }
            return;
        }
        Some("--set") => {
            let p = args.get(2).and_then(|s| s.parse().ok()).expect("--set <0-100>");
            return audio::set(false, p).unwrap();
        }
        _ => {}
    }
    let addr = args.get(1).cloned().unwrap_or("127.0.0.1:8787".into());
    // A second agent on another port (for testing) must not touch the tablet's USB link.
    let primary = addr.ends_with(":8787");
    let listener = TcpListener::bind(&addr).expect("cannot bind");
    println!("tabdeck-agent listening on ws://{addr}");
    let port = addr.rsplit(':').next().unwrap_or("8787").to_string();
    if primary {
        std::thread::spawn(move || usb_link(port));
        std::thread::spawn(hakim::serve);
    }
    std::thread::spawn(studio::serve);
    std::thread::spawn(ext::manager);
    std::thread::spawn(mirror::serve);
    std::thread::spawn(pcmstream::serve);
    sysx::start();
    std::thread::spawn(share::serve);
    shutdown::watch();
    for stream in listener.incoming().flatten() {
        std::thread::spawn(move || serve(stream));
    }
}

// Keeps the USB tunnel to the tablet alive; it is lost on every replug or tablet reboot.
fn usb_link(port: String) {
    let name = if cfg!(windows) { "adb.exe" } else { "adb" };
    let bundled = std::env::current_exe().ok().and_then(|p| Some(p.parent()?.join("platform-tools").join(name)));
    let adb = bundled.filter(|p| p.exists()).unwrap_or(name.into());
    let spec = format!("tcp:{port}");
    let video = format!("tcp:{}", mirror::port());
    let pcm = format!("tcp:{}", pcmstream::PORT);
    let share = format!("tcp:{}", share::PORT);
    let cam = format!("tcp:{}", webcam::PORT);
    let mic = format!("tcp:{}", hakim::PORT);
    loop {
        // With a VR headset attached adb refuses commands without a serial, so always address the tablet.
        if let Some(serial) = tablet_serial(&adb) {
            let run = |args: &[&str]| {
                let _ = std::process::Command::new(&adb).args(["-s", serial.as_str()]).args(args).output();
            };
            run(&["reverse", spec.as_str(), spec.as_str()]);
            run(&["reverse", video.as_str(), video.as_str()]);
            run(&["reverse", pcm.as_str(), pcm.as_str()]);
            run(&["reverse", share.as_str(), share.as_str()]);
            run(&["forward", cam.as_str(), cam.as_str()]);
            run(&["forward", mic.as_str(), mic.as_str()]);
        }
        std::thread::sleep(Duration::from_secs(3));
    }
}

// The serial of the tablet among the adb devices. A Samsung (model SM_...) wins; otherwise any device
// that is not a VR headset (Quest). None when only a headset, or nothing, is attached.
pub fn tablet_serial(adb: &std::path::Path) -> Option<String> {
    let out = std::process::Command::new(adb).args(["devices", "-l"]).output().ok()?;
    let mut others = Vec::new();
    for line in String::from_utf8_lossy(&out.stdout).lines().skip(1) {
        let mut parts = line.split_whitespace();
        // HakimOS runs its own adbd from the recovery ramdisk, so the tablet shows as "recovery"; that is fine.
        let (Some(serial), Some("device" | "recovery")) = (parts.next(), parts.next()) else { continue };
        if line.contains("model:SM_") {
            return Some(serial.to_string());
        }
        if !line.contains("vr_") && !line.contains("model:Quest") {
            others.push(serial.to_string());
        }
    }
    others.into_iter().next()
}

fn serve(stream: TcpStream) {
    // Web pages can open WebSockets to localhost; they always send Origin, the shell never does.
    let check = |req: &Request, resp: Response| {
        if req.headers().contains_key("origin") {
            let mut e = ErrorResponse::new(None);
            *e.status_mut() = tungstenite::http::StatusCode::FORBIDDEN;
            Err(e)
        } else {
            Ok(resp)
        }
    };
    let Ok(mut ws) = tungstenite::accept_hdr(stream, check) else { return };
    let _ = ws.get_ref().set_read_timeout(Some(Duration::from_millis(15)));
    println!("tab connected");
    struct ViewGuard;
    impl Drop for ViewGuard {
        fn drop(&mut self) {
            ext::set_view(-1);
        }
    }
    let _view_guard = ViewGuard;
    let mut profile = Value::Null;
    let mut stamp: Option<SystemTime> = None;
    let mut sent = Value::Null;
    let mut next_poll = Instant::now();
    let mut next_file = Instant::now();
    let mut images_sent: Vec<String> = vec![];
    let mut meters: Option<(audio::Meters, Instant)> = None;
    let mut next_levels = Instant::now();
    let mut levels_sent = Value::Null;
    let mut next_fg = Instant::now();
    let mut next_time = Instant::now();
    let mut next_cover = Instant::now();
    let mut cover_sent: Option<Option<SystemTime>> = None;
    let mut last_fg: Option<String> = None;
    let mut said = hakim::answer(u64::MAX).0;
    'conn: loop {
        if let (n, Some(msgs)) = hakim::answer(said) {
            said = n;
            for m in msgs {
                if ws.send(Message::Text(m)).is_err() {
                    break 'conn;
                }
            }
        }
        if Instant::now() >= next_file {
            next_file = Instant::now() + Duration::from_millis(500);
            let now = std::fs::metadata(profile_path()).and_then(|m| m.modified()).ok();
            if now != stamp {
                stamp = now;
                match load_profile() {
                    Ok(p) => {
                        // Pictures go first, so they are there when the layout refers to them.
                        for id in widgets(&p).filter_map(|w| w["image"].as_str()) {
                            if images_sent.iter().any(|s| s == id) {
                                continue;
                            }
                            let Some(data) = icon_path(id).and_then(|f| std::fs::read(f).ok()) else { continue };
                            use base64::Engine;
                            let b64 = base64::engine::general_purpose::STANDARD.encode(data);
                            let msg = json!({"type": "image", "id": id, "data": b64}).to_string();
                            if ws.send(Message::Text(msg)).is_err() {
                                break 'conn;
                            }
                            images_sent.push(id.to_string());
                        }
                        if let Some(id) = p["theme"]["bgImage"].as_str() {
                            if !images_sent.iter().any(|s| s == id) {
                                if let Some(data) = icon_path(id).and_then(|f| std::fs::read(f).ok()) {
                                    use base64::Engine;
                                    let b64 = base64::engine::general_purpose::STANDARD.encode(data);
                                    let parts: Vec<&str> = b64.as_bytes().chunks(40_000).map(|c| std::str::from_utf8(c).unwrap()).collect();
                                    for (i, part) in parts.iter().enumerate() {
                                        let msg = json!({"type": "bgchunk", "id": id, "i": i, "n": parts.len(), "data": part}).to_string();
                                        if ws.send(Message::Text(msg)).is_err() {
                                            break 'conn;
                                        }
                                    }
                                    images_sent.push(id.to_string());
                                }
                            }
                        }
                        let mut sendp = p.clone();
                        minecraft::attach(&mut sendp);
                        let msg = json!({"type": "profile", "profile": sendp}).to_string();
                        if ws.send(Message::Text(msg)).is_err() {
                            break;
                        }
                        profile = p;
                        cover_sent = None;
                        sent = Value::Null;
                        next_poll = Instant::now();
                    }
                    Err(e) => eprintln!("profile: {e}"),
                }
            }
        }
        if Instant::now() >= next_levels {
            next_levels = Instant::now() + Duration::from_millis(50);
            if widgets(&profile).any(|w| {
                let st = w["state"].as_str().unwrap_or("");
                let levelled = w["type"] == "slider" && (st == "volume" || st == "mic" || st.starts_with("app"));
                w["meter"].as_bool() == Some(true) || (levelled && w["meter"].as_bool() != Some(false))
            }) {
                if meters.as_ref().map(|m| m.1.elapsed() > Duration::from_secs(1)).unwrap_or(true) {
                    meters = Some((audio::Meters::new(), Instant::now()));
                }
                let l = levels(&meters.as_ref().unwrap().0);
                if l != levels_sent {
                    if ws.send(Message::Text(l.to_string())).is_err() {
                        break;
                    }
                    levels_sent = l;
                }
            } else {
                meters = None;
            }
        }
        if Instant::now() >= next_cover {
            next_cover = Instant::now() + Duration::from_millis(700);
            if widgets(&profile).any(|w| w["type"] == "music") {
                let f = ext::dir().join("music").join("cover.rgb565");
                let stamp = std::fs::metadata(&f).and_then(|m| m.modified()).ok();
                if cover_sent != Some(stamp) {
                    use base64::Engine;
                    let data = std::fs::read(&f).ok().filter(|d| d.len() == 128 * 128 * 2).map(|d| base64::engine::general_purpose::STANDARD.encode(d)).unwrap_or_default();
                    if ws.send(Message::Text(json!({"type": "cover", "data": data}).to_string())).is_err() {
                        break;
                    }
                    cover_sent = Some(stamp);
                }
            }
        }
        if Instant::now() >= next_time {
            next_time = Instant::now() + Duration::from_secs(20);
            if ws.send(Message::Text(json!({"type": "time", "t": local_epoch()}).to_string())).is_err() {
                break;
            }
        }
        if Instant::now() >= next_fg {
            next_fg = Instant::now() + Duration::from_secs(1);
            let pages = profile["pages"].as_array().cloned().unwrap_or_default();
            if pages.iter().any(|p| p["app"].as_str().is_some_and(|a| !a.is_empty())) {
                let fg = input::foreground_exe();
                if fg != last_fg {
                    last_fg = fg.clone();
                    let hit = fg.and_then(|fg| {
                        pages.iter().position(|p| p["app"].as_str().is_some_and(|a| {
                            let a = a.trim().to_lowercase();
                            !a.is_empty() && (a == fg || format!("{a}.exe") == fg)
                        }))
                    });
                    if let Some(i) = hit {
                        if ws.send(Message::Text(json!({"type": "page", "index": i}).to_string())).is_err() {
                            break;
                        }
                    }
                }
            }
        }
        match ws.read() {
            Ok(Message::Text(t)) => {
                if let Ok(v) = serde_json::from_str::<Value>(&t) {
                    if v["type"] == "draw" {
                        overlay::handle(&v);
                        continue;
                    }
                    if v["type"] == "mckeys_get" {
                        // the tablet opened a modpack's keyboard: its shortcuts, read now
                        let pack = v["pack"].as_str().unwrap_or("");
                        let reply = match minecraft::keys(pack) {
                            Ok(k) => json!({"type": "mckeys", "pack": pack, "binds": k["binds"]}),
                            Err(e) => json!({"type": "mckeys", "pack": pack, "error": e}),
                        };
                        if ws.send(Message::Text(reply.to_string())).is_err() {
                            break;
                        }
                        continue;
                    }
                    if v["type"] == "view" {
                        ext::set_view(v["page"].as_i64().unwrap_or(-1));
                        continue;
                    }
                    if v["type"] == "hello" {
                        device_seen(v["id"].as_str().unwrap_or(""), v["name"].as_str().unwrap_or("tablet"));
                        continue;
                    }
                    let a = v["action"].as_str().unwrap_or("");
                    let r = if a == "sound.volume" {
                        set_sound_volume(v["value"].as_f64())
                    } else if (sysx::is_widget_action(a) && has_widget(&profile, sysx::widget_for(a)))
                        || (allowed(&profile, a) && (a.starts_with("cmd:") || a.starts_with("ps:") || a == "aout.next" || a == "share.open" || a == "webcam.toggle"))
                    {
                        sysx::handle(a, v["value"].as_f64()).unwrap_or(Ok(()))
                    } else if allowed(&profile, a) {
                        perform(a, v["value"].as_f64())
                    } else {
                        Err(format!("action {a:?} is not in the profile"))
                    };
                    if let Err(e) = r {
                        eprintln!("{e}");
                    }
                    next_poll = Instant::now();
                }
            }
            Ok(Message::Close(_)) => break 'conn,
            Ok(_) => {}
            Err(Error::Io(e)) if matches!(e.kind(), ErrorKind::WouldBlock | ErrorKind::TimedOut) => {}
            Err(_) => break,
        }
        if Instant::now() >= next_poll {
            next_poll = Instant::now() + Duration::from_millis(120);
            let s = state();
            if s != sent {
                if ws.send(Message::Text(s.to_string())).is_err() {
                    break;
                }
                sent = s;
            }
        }
    }
    println!("tab disconnected");
}
