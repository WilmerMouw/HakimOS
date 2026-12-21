//! Extensions: folders in <install>/extensions/<id>/ with a manifest.json.
//! An extension can add widgets, commands, and a data source: a program that prints JSON lines.
//! The data source only runs while one of its widgets is on a tab, so unused extensions cost nothing.
use serde_json::{Map, Value};
use std::collections::{BTreeSet, HashMap};
use std::io::{BufRead, BufReader, Read};
use std::path::PathBuf;
use std::process::{Child, Command, Stdio};
use std::sync::atomic::{AtomicI64, Ordering};
use std::sync::Mutex;
use std::time::Duration;

/// Page currently shown on the tablet (-1 = none). Extensions marked "lazy" only run while one of their widgets is visible.
static VIEW: AtomicI64 = AtomicI64::new(-1);
pub fn set_view(page: i64) {
    VIEW.store(page, Ordering::Relaxed);
}

static VALUES: Mutex<Option<Map<String, Value>>> = Mutex::new(None);

pub fn dir() -> PathBuf {
    std::env::current_exe().unwrap().parent().unwrap().join("../extensions")
}

pub fn valid_id(id: &str) -> bool {
    !id.is_empty() && id.len() <= 40 && id.bytes().all(|b| b.is_ascii_lowercase() || b.is_ascii_digit() || b == b'-')
}

fn manifest(id: &str) -> Option<Value> {
    if !valid_id(id) {
        return None;
    }
    let text = std::fs::read_to_string(dir().join(id).join("manifest.json")).ok()?;
    let m: Value = serde_json::from_str(&text).ok()?;
    (m["id"].as_str() == Some(id)).then_some(m)
}

pub fn list() -> Vec<Value> {
    let mut out = vec![];
    for e in std::fs::read_dir(dir()).into_iter().flatten().flatten() {
        if let Some(m) = e.file_name().to_str().and_then(manifest) {
            out.push(m);
        }
    }
    out.sort_by(|a, b| a["name"].as_str().cmp(&b["name"].as_str()));
    out
}

/// Settings the user chose in Studio, on top of the defaults from the manifest.
pub fn settings(id: &str) -> Map<String, Value> {
    let mut out = Map::new();
    for s in manifest(id).map(|m| m["settings"].clone()).and_then(|s| s.as_array().cloned()).unwrap_or_default() {
        if let Some(k) = s["key"].as_str() {
            out.insert(k.into(), s["default"].clone());
        }
    }
    if let Ok(t) = std::fs::read_to_string(dir().join(id).join("settings.json")) {
        if let Ok(Value::Object(o)) = serde_json::from_str(&t) {
            for (k, v) in o {
                if out.contains_key(&k) {
                    out.insert(k, v);
                }
            }
        }
    }
    out
}

pub fn save_settings(id: &str, body: &str) -> Result<(), String> {
    manifest(id).ok_or("onbekende extensie")?;
    let v: Value = serde_json::from_str(body).map_err(|e| e.to_string())?;
    if !v.is_object() || body.len() > 8000 {
        return Err("ongeldige instellingen".into());
    }
    std::fs::write(dir().join(id).join("settings.json"), body).map_err(|e| e.to_string())
}

fn subst(s: &str, id: &str, arg: &str, value: Option<f64>) -> String {
    let mut out = s
        .replace("{arg}", arg)
        .replace("{value}", &value.map(|v| v.round().to_string()).unwrap_or_default())
        .replace("{dir}", &dir().join(id).to_string_lossy());
    for (k, v) in settings(id) {
        let t = match v {
            Value::String(x) => x,
            o => o.to_string(),
        };
        out = out.replace(&format!("{{settings.{k}}}"), &t);
    }
    out
}

/// On Linux there is no PowerShell: an extension's `powershell ... -File x.ps1 args` runs `python3 x.py args` instead
/// when the extension ships that Python version next to the script. Returns None when there is no Linux version.
fn linux_port(dir: &std::path::Path, cmd: &str, args: Vec<String>) -> Option<(String, Vec<String>)> {
    if cfg!(windows) || cmd != "powershell" {
        return Some((cmd.to_string(), args));
    }
    let i = args.iter().position(|a| a.eq_ignore_ascii_case("-File"))?;
    let script = args.get(i + 1)?;
    let py = std::path::Path::new(script).with_extension("py");
    if !dir.join(&py).is_file() {
        return None;
    }
    let mut out = vec![py.to_string_lossy().to_string()];
    out.extend(args[i + 2..].iter().cloned());
    Some(("python3".to_string(), out))
}

fn hide(c: &mut Command) {
    #[cfg(windows)]
    std::os::windows::process::CommandExt::creation_flags(c, 0x0800_0000);
    let _ = c;
}

/// "ext:<id>:<command>[:<argument>]". Either returns an action for the agent to perform, or runs the command itself.
pub fn invoke(action: &str, value: Option<f64>) -> Result<Option<String>, String> {
    let rest = action.strip_prefix("ext:").ok_or("geen extensie-actie")?;
    let mut it = rest.splitn(3, ':');
    let id = it.next().unwrap_or("");
    let cmd = it.next().ok_or("commando ontbreekt")?;
    let arg = it.next().unwrap_or("");
    if arg.len() > 80 || arg.contains("..") || !arg.chars().all(|c| c.is_alphanumeric() || " ._-()".contains(c)) {
        return Err("ongeldig argument".into());
    }
    let m = manifest(id).ok_or("onbekende extensie")?;
    let c = m["commands"].as_array().into_iter().flatten().find(|c| c["id"].as_str() == Some(cmd)).ok_or("onbekend commando")?;
    if let Some(a) = c["action"].as_str() {
        let real = subst(a, id, arg, value);
        return if real.starts_with("ext:") { Err("een commando mag geen ander extensie-commando zijn".into()) } else { Ok(Some(real)) };
    }
    let prog = c["exec"]["cmd"].as_str().ok_or("exec.cmd ontbreekt")?;
    let d = dir().join(id);
    let args: Vec<String> = c["exec"]["args"].as_array().into_iter().flatten().filter_map(|a| a.as_str()).map(|a| subst(a, id, arg, value)).collect();
    let (prog, args) = linux_port(&d, prog, args).ok_or("deze extensie werkt nog niet op Linux")?;
    let exe = if d.join(&prog).is_file() { d.join(&prog) } else { prog.into() };
    let mut p = Command::new(exe);
    p.args(args).current_dir(&d).stdin(Stdio::null()).stdout(Stdio::null()).stderr(Stdio::null());
    hide(&mut p);
    p.spawn().map_err(|e| e.to_string())?;
    Ok(None)
}

fn safe_name(s: &str) -> bool {
    !s.is_empty() && s.len() <= 80 && !s.contains("..") && s.chars().all(|c| c.is_alphanumeric() || " ._-()".contains(c))
}

/// Files in one of the folders an extension says users may fill (manifest "uploads").
pub fn list_files(id: &str, folder: &str) -> Result<Vec<String>, String> {
    let m = manifest(id).ok_or("onbekende extensie")?;
    if !m["uploads"].as_array().into_iter().flatten().any(|u| u.as_str() == Some(folder)) {
        return Err("map niet toegestaan".into());
    }
    let mut v: Vec<String> = std::fs::read_dir(dir().join(id).join(folder)).into_iter().flatten().flatten().filter_map(|e| e.file_name().into_string().ok()).collect();
    v.sort();
    Ok(v)
}

pub fn save_file(id: &str, folder: &str, name: &str, bytes: &[u8]) -> Result<(), String> {
    list_files(id, folder)?;
    let ok = [".wav", ".png", ".json", ".txt"].iter().any(|e| name.to_lowercase().ends_with(e));
    if !safe_name(name) || !ok {
        return Err("bestandsnaam of -type niet toegestaan (wav, png, json, txt)".into());
    }
    let d = dir().join(id).join(folder);
    std::fs::create_dir_all(&d).map_err(|e| e.to_string())?;
    std::fs::write(d.join(name), bytes).map_err(|e| e.to_string())
}

pub fn values() -> Map<String, Value> {
    VALUES.lock().unwrap().clone().unwrap_or_default()
}

fn clear(id: &str) {
    if let Some(m) = VALUES.lock().unwrap().as_mut() {
        let prefix = format!("{id}.");
        m.retain(|k, _| !k.starts_with(&prefix));
    }
}

pub fn remove(id: &str) -> Result<(), String> {
    if !valid_id(id) {
        return Err("ongeldige naam".into());
    }
    std::fs::remove_dir_all(dir().join(id)).map_err(|e| e.to_string())
}

/// Installs or updates from a .zip with manifest.json at its root or in one top folder.
pub fn install(bytes: &[u8]) -> Result<String, String> {
    let mut z = zip::ZipArchive::new(std::io::Cursor::new(bytes)).map_err(|_| "dit is geen zipbestand".to_string())?;
    if z.len() > 500 {
        return Err("te veel bestanden in de extensie".into());
    }
    let mut base = None;
    for i in 0..z.len() {
        let f = z.by_index(i).map_err(|e| e.to_string())?;
        let name = f.name().to_string();
        if (name == "manifest.json" || (name.ends_with("/manifest.json") && name.matches('/').count() == 1)) && base.is_none() {
            base = Some(name.trim_end_matches("manifest.json").to_string());
        }
    }
    let base = base.ok_or("manifest.json ontbreekt")?;
    let mut text = String::new();
    z.by_name(&format!("{base}manifest.json")).map_err(|e| e.to_string())?.read_to_string(&mut text).map_err(|e| e.to_string())?;
    let m: Value = serde_json::from_str(&text).map_err(|e| format!("manifest is niet goed: {e}"))?;
    let id = m["id"].as_str().filter(|i| valid_id(i)).ok_or("id in manifest ontbreekt of is ongeldig (alleen a-z, 0-9 en -)")?.to_string();
    m["name"].as_str().ok_or("name ontbreekt in manifest")?;
    m["version"].as_str().ok_or("version ontbreekt in manifest")?;
    let dest = dir().join(&id);
    let tmp = dir().join(format!(".{id}.new"));
    let _ = std::fs::remove_dir_all(&tmp);
    let mut total = 0u64;
    for i in 0..z.len() {
        let mut f = z.by_index(i).map_err(|e| e.to_string())?;
        let Some(p) = f.enclosed_name() else { continue };
        let Ok(rel) = p.strip_prefix(&base) else { continue };
        if rel.as_os_str().is_empty() {
            continue;
        }
        let target = tmp.join(rel);
        if f.is_dir() {
            std::fs::create_dir_all(&target).map_err(|e| e.to_string())?;
            continue;
        }
        total += f.size();
        if total > 30_000_000 {
            let _ = std::fs::remove_dir_all(&tmp);
            return Err("extensie is te groot".into());
        }
        std::fs::create_dir_all(target.parent().unwrap()).map_err(|e| e.to_string())?;
        let mut out = std::fs::File::create(&target).map_err(|e| e.to_string())?;
        std::io::copy(&mut f, &mut out).map_err(|e| e.to_string())?;
    }
    let _ = std::fs::remove_dir_all(&dest);
    std::fs::rename(&tmp, &dest).map_err(|e| e.to_string())?;
    Ok(id)
}

fn start(id: &str) -> Option<Child> {
    let m = manifest(id)?;
    let cmd = m["run"]["cmd"].as_str()?;
    let args: Vec<String> = m["run"]["args"].as_array().into_iter().flatten().filter_map(|a| a.as_str()).map(String::from).collect();
    let d = dir().join(id);
    let (cmd, args) = linux_port(&d, cmd, args)?;
    let exe = if d.join(&cmd).is_file() { d.join(&cmd) } else { cmd.into() };
    let mut c = Command::new(exe);
    c.args(args).current_dir(&d).stdin(Stdio::null()).stdout(Stdio::piped()).stderr(Stdio::null());
    hide(&mut c);
    let mut child = c.spawn().ok()?;
    let out = child.stdout.take()?;
    let id = id.to_string();
    std::thread::spawn(move || {
        for line in BufReader::new(out).lines().map_while(Result::ok) {
            if let Ok(Value::Object(o)) = serde_json::from_str::<Value>(&line) {
                let mut g = VALUES.lock().unwrap();
                let m = g.get_or_insert_with(Map::new);
                for (k, v) in o.into_iter().take(64) {
                    m.insert(format!("{id}.{k}"), v);
                }
            }
        }
    });
    Some(child)
}

/// Starts data sources that a widget needs, stops the ones nothing uses any more.
pub fn manager() {
    let mut running: HashMap<String, Child> = HashMap::new();
    loop {
        let needed: BTreeSet<String> = match crate::load_profile() {
            Ok(p) => {
                let view = VIEW.load(Ordering::Relaxed);
                let mut set: BTreeSet<String> = BTreeSet::new();
                for (i, page) in p["pages"].as_array().into_iter().flatten().enumerate() {
                    for w in page["widgets"].as_array().into_iter().flatten() {
                        let Some(id) = w["ext"].as_str() else { continue };
                        let lazy = manifest(id).is_some_and(|m| m["lazy"].as_bool() == Some(true));
                        if !lazy || view == i as i64 {
                            set.insert(id.to_string());
                        }
                    }
                }
                set
            }
            Err(_) => BTreeSet::new(),
        };
        running.retain(|id, child| {
            let keep = needed.contains(id) && child.try_wait().ok().flatten().is_none();
            if !keep {
                let _ = child.kill();
                let _ = child.wait();
                clear(id);
            }
            keep
        });
        for id in &needed {
            if !running.contains_key(id) {
                if let Some(c) = start(id) {
                    running.insert(id.clone(), c);
                }
            }
        }
        std::thread::sleep(Duration::from_secs(2));
    }
}
