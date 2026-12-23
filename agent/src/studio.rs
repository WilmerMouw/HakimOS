//! The layout editor: a local web page served by the agent.
//! Whoever can write the profile can make the PC run programs, so every API call needs
//! the token from disk, and the Host header must be ours (blocks DNS rebinding).
use serde_json::Value;
use std::path::PathBuf;
use tiny_http::{Header, Method, Request, Response, Server};

fn addr() -> String {
    format!("127.0.0.1:{}", std::env::var("TABDECK_STUDIO_PORT").unwrap_or("8788".into()))
}

fn token() -> String {
    let path: PathBuf = std::env::current_exe().unwrap().parent().unwrap().join("studio-token");
    if let Ok(t) = std::fs::read_to_string(&path) {
        if t.len() == 48 {
            return t;
        }
    }
    let mut raw = [0u8; 24];
    getrandom::getrandom(&mut raw).expect("no random source");
    let t: String = raw.iter().map(|b| format!("{b:02x}")).collect();
    std::fs::write(&path, &t).expect("cannot store studio token");
    t
}

pub fn open() {
    // The token travels in the fragment, which browsers never send over the network.
    let url = format!("http://{}/#{}", addr(), token());
    #[cfg(windows)]
    {
        let edge = std::process::Command::new("cmd").args(["/C", "start", "", "msedge", &format!("--app={url}")]).status();
        if edge.map(|s| s.success()).unwrap_or(false) {
            return;
        }
    }
    let _ = crate::input::run(&url);
}

fn validate(p: &Value) -> Result<(), String> {
    let pages = p["pages"].as_array().ok_or("pages ontbreekt")?;
    if pages.is_empty() || pages.len() > 16 {
        return Err("1 tot 16 tabbladen".into());
    }
    let mut n = 0;
    for page in pages {
        if page["app"].as_str().is_some_and(|a| a.len() > 60) {
            return Err("programmanaam is te lang".into());
        }
        for w in page["widgets"].as_array().ok_or("widgets ontbreekt")? {
            n += 1;
            if w["longAction"].as_str().is_some_and(|a| a.len() >= 600) {
                return Err("lange-druk-actie is te lang".into());
            }
            match w["type"].as_str() {
                Some("button" | "slider" | "knob") => {
                    let long_ok = w["action"].as_str().is_some_and(|a| a.starts_with("cmd:") || a.starts_with("ps:"));
                    if w["action"].as_str().map(|a| a.len() >= if long_ok { 600 } else { 160 }).unwrap_or(true) {
                        return Err("actie ontbreekt of is te lang".into());
                    }
                }
                Some("game") => {
                    if !matches!(w["game"].as_str(), Some("dice" | "coin" | "reaction" | "tictactoe" | "memory")) {
                        return Err("onbekend spelletje".into());
                    }
                }
                Some("mirror" | "draw" | "music" | "worldmap" | "bluetooth" | "clipboard" | "audioout") => {}
                Some("camera") => {
                    if w["source"].as_str().is_some_and(|v| !matches!(v, "" | "tablet-front" | "tablet-rear")) {
                        return Err("onbekende camerabron".into());
                    }
                    for k in ["ssid", "pass", "url"] {
                        if w[k].as_str().is_some_and(|v| v.len() > 120 || v.contains(['\t', '\n'])) {
                            return Err("camera-instelling is ongeldig of te lang".into());
                        }
                    }
                    if w["url"].as_str().is_some_and(|u| !u.is_empty() && !u.starts_with("rtsp://")) {
                        return Err("camera-adres moet met rtsp:// beginnen".into());
                    }
                }
                Some("gauge" | "text" | "weather") => {
                    if w["state"].as_str().map(|a| a.is_empty() || a.len() >= 64).unwrap_or(true) {
                        return Err("state ontbreekt of is te lang".into());
                    }
                }
                _ => return Err("onbekend type".into()),
            }
            if w["ext"].as_str().is_some_and(|e| !crate::ext::valid_id(e)) {
                return Err("ongeldige extensie".into());
            }
        }
    }
    if n > 128 {
        return Err("maximaal 128 knoppen in totaal".into());
    }
    Ok(())
}

fn save(body: &str) -> Result<(), String> {
    if body.len() > 60_000 {
        return Err("profiel is te groot".into());
    }
    let p: Value = serde_json::from_str(body).map_err(|e| e.to_string())?;
    validate(&p)?;
    let path = crate::profile_path();
    let tmp = path.with_extension("tmp");
    std::fs::write(&tmp, serde_json::to_string_pretty(&p).unwrap()).map_err(|e| e.to_string())?;
    std::fs::rename(&tmp, &path).map_err(|e| e.to_string())
}

fn body_of(req: &mut Request, max: u64) -> Result<Vec<u8>, String> {
    let mut b = vec![];
    std::io::Read::read_to_end(&mut std::io::Read::take(req.as_reader(), max), &mut b).map_err(|e| e.to_string())?;
    Ok(b)
}

fn save_icon(png: &[u8]) -> Result<String, String> {
    // Must fit in one WebSocket frame to the tablet after base64.
    if png.len() > 45_000 || !png.starts_with(b"\x89PNG") {
        return Err("plaatje is te groot of geen PNG".into());
    }
    let hash = png.iter().fold(0xcbf29ce484222325u64, |h, &b| (h ^ b as u64).wrapping_mul(0x100000001b3));
    let id = format!("{hash:016x}");
    let path = crate::icon_path(&id).unwrap();
    std::fs::create_dir_all(path.parent().unwrap()).map_err(|e| e.to_string())?;
    std::fs::write(path, png).map_err(|e| e.to_string())?;
    Ok(id)
}

fn save_bg(png: &[u8]) -> Result<String, String> {
    if png.len() > 3_500_000 || !png.starts_with(b"\x89PNG") {
        return Err("achtergrond is te groot of geen PNG".into());
    }
    let hash = png.iter().fold(0xcbf29ce484222325u64, |h, &b| (h ^ b as u64).wrapping_mul(0x100000001b3));
    let id = format!("{hash:016x}");
    let path = crate::icon_path(&id).unwrap();
    std::fs::create_dir_all(path.parent().unwrap()).map_err(|e| e.to_string())?;
    std::fs::write(path, png).map_err(|e| e.to_string())?;
    Ok(id)
}

fn header(req: &Request, name: &'static str) -> String {
    req.headers().iter().find(|h| h.field.equiv(name)).map(|h| h.value.to_string()).unwrap_or_default()
}

pub fn serve() {
    let addr = addr();
    let server = match Server::http(&addr) {
        Ok(s) => s,
        Err(e) => return eprintln!("studio: {e}"),
    };
    let token = token();
    for mut req in server.incoming_requests() {
        let authed = header(&req, "X-Token") == token;
        let text = |code: u16, t: &str| (code, "text/plain", t.as_bytes().to_vec());
        let url = req.url().to_string();
        let (code, mime, body) = if header(&req, "Host") != addr {
            text(403, "verkeerde host")
        } else if url.starts_with("/api/") && !authed {
            text(401, "open Studio via de snelkoppeling")
        } else {
            match (req.method().clone(), url.as_str()) {
                (Method::Get, "/") => (200, "text/html; charset=utf-8", include_str!("studio.html").replacen("/*EN*/", include_str!("studio-en.js"), 1).into_bytes()),
                (Method::Get, "/tablet") => (200, "text/html; charset=utf-8", crate::share::PAGE.as_bytes().to_vec()),
                (Method::Get, "/webcam" | "/webcam/front" | "/webcam/rear") => (200, "text/html; charset=utf-8", crate::webcam::PAGE.as_bytes().to_vec()),
                (Method::Get, "/webcam/front/frame" | "/webcam/rear/frame") => (200, "application/octet-stream", crate::webcam::frame(url.contains("rear"))),
                (Method::Get, "/tablet/frame") => {
                    crate::share::touch();
                    (200, "application/octet-stream", crate::share::frame_bytes())
                }
                (Method::Get, "/api/profile") => match std::fs::read(crate::profile_path()) {
                    Ok(t) => (200, "application/json", t),
                    Err(e) => text(500, &e.to_string()),
                },
                (Method::Put, "/api/profile") => match body_of(&mut req, 60_000).and_then(|b| save(&String::from_utf8_lossy(&b))) {
                    Ok(()) => text(200, "ok"),
                    Err(e) => text(400, &e),
                },
                (Method::Post, "/api/bg") => match body_of(&mut req, 4_000_000).and_then(|b| save_bg(&b)) {
                    Ok(id) => text(200, &id),
                    Err(e) => text(400, &e),
                },
                (Method::Post, "/api/icon") => match body_of(&mut req, 60_000).and_then(|b| save_icon(&b)) {
                    Ok(id) => text(200, &id),
                    Err(e) => text(400, &e),
                },
                (Method::Get, "/api/minecraft/packs") => (200, "application/json", crate::minecraft::packs().to_string().into_bytes()),
                (Method::Get, u) if u.starts_with("/api/minecraft/keys/") => match crate::minecraft::keys(&crate::minecraft::unescape(&u[20..])) {
                    Ok(v) => (200, "application/json", v.to_string().into_bytes()),
                    Err(e) => text(400, &e),
                },
                (Method::Post, "/api/minecraft/set") => match body_of(&mut req, 4096).and_then(|b| {
                    let v: serde_json::Value = serde_json::from_slice(&b).map_err(|e| e.to_string())?;
                    crate::minecraft::set(v["pack"].as_str().unwrap_or(""), v["action"].as_str().unwrap_or(""), v["code"].as_str().unwrap_or(""))
                }) {
                    Ok(()) => text(200, "ok"),
                    Err(e) => text(400, &e),
                },
                (Method::Get, "/api/hakim") => (200, "application/json", serde_json::to_vec(&crate::hakim::status()).unwrap()),
                (Method::Post, "/api/hakim") => match body_of(&mut req, 300).and_then(|b| crate::hakim::ask(&String::from_utf8_lossy(&b))) {
                    Ok(t) => text(200, &t),
                    Err(e) => text(400, &e),
                },
                (Method::Get, "/api/devices") => (200, "application/json", serde_json::to_vec(&crate::device_list()).unwrap()),
                (Method::Delete, u) if u.starts_with("/api/devices/") => match crate::forget_device(&u[13..]) {
                    Ok(()) => text(200, "ok"),
                    Err(e) => text(400, &e),
                },
                (Method::Get, u) if u.starts_with("/api/ext/") && u.ends_with("/settings") => {
                    let id = &u[9..u.len() - 9];
                    (200, "application/json", serde_json::to_vec(&crate::ext::settings(id)).unwrap())
                }
                (Method::Put, u) if u.starts_with("/api/ext/") && u.ends_with("/settings") => {
                    let id = u[9..u.len() - 9].to_string();
                    match body_of(&mut req, 10_000).and_then(|b| crate::ext::save_settings(&id, &String::from_utf8_lossy(&b))) {
                        Ok(()) => text(200, "ok"),
                        Err(e) => text(400, &e),
                    }
                }
                (Method::Get, u) if u.starts_with("/api/ext/") && u.contains("/list/") => {
                    let rest = u[9..].to_string();
                    let (id, folder) = rest.split_once("/list/").unwrap();
                    match crate::ext::list_files(id, folder) {
                        Ok(v) => (200, "application/json", serde_json::to_vec(&v).unwrap()),
                        Err(e) => text(400, &e),
                    }
                }
                (Method::Put, u) if u.starts_with("/api/ext/") && u.contains("/file/") => {
                    let rest = u[9..].to_string();
                    let (id, tail) = rest.split_once("/file/").unwrap();
                    let (folder, name) = tail.split_once('/').unwrap_or(("", ""));
                    let name = name.replace("%20", " ");
                    match body_of(&mut req, 8_000_000).and_then(|b| crate::ext::save_file(id, folder, &name, &b)) {
                        Ok(()) => text(200, "ok"),
                        Err(e) => text(400, &e),
                    }
                }
                (Method::Get, "/api/ext") => (200, "application/json", serde_json::to_vec(&crate::ext::list()).unwrap()),
                (Method::Post, "/api/ext") => match body_of(&mut req, 20_000_000).and_then(|b| crate::ext::install(&b)) {
                    Ok(id) => text(200, &id),
                    Err(e) => text(400, &e),
                },
                (Method::Delete, u) if u.starts_with("/api/ext/") => match crate::ext::remove(&u[9..]) {
                    Ok(()) => text(200, "ok"),
                    Err(e) => text(400, &e),
                },
                (Method::Get, u) if u.starts_with("/api/icon/") => {
                    match crate::icon_path(&u[10..]).and_then(|f| std::fs::read(f).ok()) {
                        Some(b) => (200, "image/png", b),
                        None => text(404, "niet gevonden"),
                    }
                }
                (Method::Get, u) if u.starts_with("/api/registry/") => {
                    // The registry copy that came with the install (works offline, and while the GitHub copy is private).
                    let rel = &u[14..];
                    let ok = !rel.is_empty() && !rel.contains("..") && rel.chars().all(|c| c.is_ascii_alphanumeric() || "._-/".contains(c));
                    let ctype = match rel.rsplit('.').next() {
                        Some("json") => "application/json",
                        Some("zip") => "application/zip",
                        Some("png") => "image/png",
                        _ => "application/octet-stream",
                    };
                    let file = crate::ext::dir().parent().map(|p| p.join("registry").join(rel));
                    match file.filter(|_| ok).and_then(|f| std::fs::read(f).ok()) {
                        Some(b) => (200, ctype, b),
                        None => text(404, "niet gevonden"),
                    }
                }
                _ => text(404, "niet gevonden"),
            }
        };
        let r = Response::from_data(body)
            .with_status_code(code)
            .with_header(Header::from_bytes("Content-Type", mime).unwrap());
        let _ = req.respond(r);
    }
}
