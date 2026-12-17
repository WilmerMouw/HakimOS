//! The layout editor: a local web page served by the agent.
//! Whoever can write the profile can make the PC run programs, so every API call needs
//! the token from disk, and the Host header must be ours (blocks DNS rebinding).
use serde_json::Value;
use std::path::PathBuf;
use tiny_http::{Header, Method, Request, Response, Server};

const ADDR: &str = "127.0.0.1:8788";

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
    let url = format!("http://{ADDR}/#{}", token());
    let edge = std::process::Command::new("cmd").args(["/C", "start", "", "msedge", &format!("--app={url}")]).status();
    if !edge.map(|s| s.success()).unwrap_or(false) {
        let _ = crate::input::run(&url);
    }
}

fn validate(p: &Value) -> Result<(), String> {
    let pages = p["pages"].as_array().ok_or("pages ontbreekt")?;
    if pages.is_empty() || pages.len() > 8 {
        return Err("1 tot 8 tabbladen".into());
    }
    let mut n = 0;
    for page in pages {
        for w in page["widgets"].as_array().ok_or("widgets ontbreekt")? {
            n += 1;
            if !matches!(w["type"].as_str(), Some("button" | "slider" | "knob")) {
                return Err("onbekend type".into());
            }
            if w["action"].as_str().map(|a| a.len() >= 160).unwrap_or(true) {
                return Err("actie ontbreekt of is te lang".into());
            }
        }
    }
    if n > 128 {
        return Err("maximaal 128 knoppen in totaal".into());
    }
    Ok(())
}

fn save(body: &str) -> Result<(), String> {
    if body.len() > 50_000 {
        return Err("profiel is te groot".into());
    }
    let p: Value = serde_json::from_str(body).map_err(|e| e.to_string())?;
    validate(&p)?;
    let path = crate::profile_path();
    let tmp = path.with_extension("tmp");
    std::fs::write(&tmp, serde_json::to_string_pretty(&p).unwrap()).map_err(|e| e.to_string())?;
    std::fs::rename(&tmp, &path).map_err(|e| e.to_string())
}

fn header(req: &Request, name: &'static str) -> String {
    req.headers().iter().find(|h| h.field.equiv(name)).map(|h| h.value.to_string()).unwrap_or_default()
}

pub fn serve() {
    let server = match Server::http(ADDR) {
        Ok(s) => s,
        Err(e) => return eprintln!("studio: {e}"),
    };
    let token = token();
    for mut req in server.incoming_requests() {
        let authed = header(&req, "X-Token") == token;
        let (code, mime, body) = if header(&req, "Host") != ADDR {
            (403, "text/plain", "verkeerde host".to_string())
        } else {
            match (req.method().clone(), req.url().to_string().as_str()) {
                (Method::Get, "/") => (200, "text/html; charset=utf-8", include_str!("studio.html").to_string()),
                (_, "/api/profile") if !authed => (401, "text/plain", "open Studio via studio.cmd".to_string()),
                (Method::Get, "/api/profile") => match std::fs::read_to_string(crate::profile_path()) {
                    Ok(t) => (200, "application/json", t),
                    Err(e) => (500, "text/plain", e.to_string()),
                },
                (Method::Put, "/api/profile") => {
                    let mut text = String::new();
                    let read = std::io::Read::read_to_string(&mut std::io::Read::take(req.as_reader(), 60_000), &mut text);
                    match read.map_err(|e| e.to_string()).and_then(|_| save(&text)) {
                        Ok(()) => (200, "text/plain", "ok".to_string()),
                        Err(e) => (400, "text/plain", e),
                    }
                }
                _ => (404, "text/plain", "niet gevonden".to_string()),
            }
        };
        let r = Response::from_string(body)
            .with_status_code(code)
            .with_header(Header::from_bytes("Content-Type", mime).unwrap());
        let _ = req.respond(r);
    }
}
