//! Extensions: folders in <install>/extensions/<id>/ with a manifest.json.
//! An extension can add widgets, commands, and a data source: a program that prints JSON lines.
//! The data source only runs while one of its widgets is on a tab, so unused extensions cost nothing.
use serde_json::{Map, Value};
use std::collections::{BTreeSet, HashMap};
use std::io::{BufRead, BufReader, Read};
use std::path::PathBuf;
use std::process::{Child, Command, Stdio};
use std::sync::Mutex;
use std::time::Duration;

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

/// "ext:<id>:<command>" -> the action that command stands for.
pub fn command(action: &str) -> Option<String> {
    let (id, cmd) = action.strip_prefix("ext:")?.split_once(':')?;
    let found = manifest(id)?["commands"].as_array()?.iter().find(|c| c["id"].as_str() == Some(cmd))?["action"].as_str()?.to_string();
    (!found.starts_with("ext:")).then_some(found)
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
    let args: Vec<&str> = m["run"]["args"].as_array().into_iter().flatten().filter_map(|a| a.as_str()).collect();
    let d = dir().join(id);
    let exe = if d.join(cmd).is_file() { d.join(cmd) } else { cmd.into() };
    let mut c = Command::new(exe);
    c.args(args).current_dir(&d).stdin(Stdio::null()).stdout(Stdio::piped()).stderr(Stdio::null());
    #[cfg(windows)]
    std::os::windows::process::CommandExt::creation_flags(&mut c, 0x0800_0000);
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
            Ok(p) => crate::widgets(&p).filter_map(|w| w["ext"].as_str().map(String::from)).collect(),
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
