//! The keyboard shortcuts of the Modrinth app's modpacks (Minecraft, mods included). Everything is read from each modpack's
//! options.txt. A shortcut is only changed while Minecraft is closed, and the original file is kept once as options.txt.hakim-bak.
use serde_json::{json, Value};
use std::path::{Path, PathBuf};

/// `%APPDATA%\ModrinthApp\profiles`: one folder per modpack.
pub fn root() -> PathBuf {
    std::env::var("APPDATA").map(|a| PathBuf::from(a).join("ModrinthApp").join("profiles")).unwrap_or_default()
}

/// A modpack's name must be a plain folder name in `root`.
fn pack_file(root: &Path, pack: &str) -> Result<PathBuf, String> {
    let plain = !pack.is_empty() && !pack.contains(['/', '\\', ':']) && pack != "." && pack != "..";
    let p = root.join(pack).join("options.txt");
    if plain && p.is_file() {
        Ok(p)
    } else {
        Err("Dat modpack ken ik niet.".into())
    }
}

/// Every modpack, with how many mods it has.
pub fn packs() -> Value {
    packs_in(&root())
}
fn packs_in(root: &Path) -> Value {
    let mut v: Vec<Value> = std::fs::read_dir(root)
        .into_iter()
        .flatten()
        .flatten()
        .filter(|e| e.path().join("options.txt").is_file())
        .map(|e| {
            let mods = std::fs::read_dir(e.path().join("mods")).map(|m| m.flatten().filter(|f| f.path().extension().is_some_and(|x| x == "jar")).count()).unwrap_or(0);
            json!({ "name": e.file_name().to_string_lossy(), "mods": mods })
        })
        .collect();
    v.sort_by(|a, b| a["name"].as_str().cmp(&b["name"].as_str()));
    json!(v)
}

/// "key.keyboard.left.shift" -> "Linker Shift": the name a player sees in Minecraft.
pub fn key_name(key: &str) -> String {
    let k = key.strip_prefix("key.keyboard.").map(|k| {
        match k {
            "space" => "Spatie".to_string(),
            "left.shift" => "Linker Shift".into(),
            "right.shift" => "Rechter Shift".into(),
            "left.control" => "Linker Ctrl".into(),
            "right.control" => "Rechter Ctrl".into(),
            "left.alt" => "Linker Alt".into(),
            "right.alt" => "Rechter Alt".into(),
            "tab" => "Tab".into(),
            "enter" => "Enter".into(),
            "escape" => "Esc".into(),
            "backspace" => "Backspace".into(),
            "grave.accent" => "`".into(),
            "up" => "Pijl omhoog".into(),
            "down" => "Pijl omlaag".into(),
            "left" => "Pijl links".into(),
            "right" => "Pijl rechts".into(),
            "unknown" => "(geen)".into(),
            k if k.len() == 1 => k.to_uppercase(),
            k if k.starts_with('f') && k[1..].parse::<u8>().is_ok() => k.to_uppercase(),
            k if k.starts_with("keypad.") => format!("Numpad {}", &k[7..]),
            k => k.replace('.', " "),
        }
    });
    match key {
        "key.mouse.left" => "Linkermuisknop".into(),
        "key.mouse.right" => "Rechtermuisknop".into(),
        "key.mouse.middle" => "Middelste muisknop".into(),
        _ => k.unwrap_or_else(|| key.to_string()),
    }
}

/// Browser key code ("KeyE", "ShiftLeft") -> the key name Minecraft writes in options.txt.
pub fn key_from_code(code: &str) -> Option<String> {
    let k = match code {
        c if c.len() == 4 && c.starts_with("Key") => c[3..].to_lowercase(),
        c if c.len() == 6 && c.starts_with("Digit") => c[5..].to_string(),
        c if c.starts_with("Numpad") && c.len() == 7 => format!("keypad.{}", &c[6..]),
        c if c.starts_with('F') && c[1..].parse::<u8>().is_ok() => c.to_lowercase(),
        "Space" => "space".into(),
        "Enter" => "enter".into(),
        "Tab" => "tab".into(),
        "Escape" => "escape".into(),
        "Backspace" => "backspace".into(),
        "ShiftLeft" => "left.shift".into(),
        "ShiftRight" => "right.shift".into(),
        "ControlLeft" => "left.control".into(),
        "ControlRight" => "right.control".into(),
        "AltLeft" => "left.alt".into(),
        "AltRight" => "right.alt".into(),
        "ArrowUp" => "up".into(),
        "ArrowDown" => "down".into(),
        "ArrowLeft" => "left".into(),
        "ArrowRight" => "right".into(),
        "Backquote" => "grave.accent".into(),
        "Minus" => "minus".into(),
        "Equal" => "equal".into(),
        "BracketLeft" => "left.bracket".into(),
        "BracketRight" => "right.bracket".into(),
        "Backslash" => "backslash".into(),
        "Semicolon" => "semicolon".into(),
        "Quote" => "apostrophe".into(),
        "Comma" => "comma".into(),
        "Period" => "period".into(),
        "Slash" => "slash".into(),
        "CapsLock" => "caps.lock".into(),
        "Delete" => "delete".into(),
        "Insert" => "insert".into(),
        "Home" => "home".into(),
        "End" => "end".into(),
        "PageUp" => "page.up".into(),
        "PageDown" => "page.down".into(),
        _ => return None,
    };
    Some(format!("key.keyboard.{k}"))
}

/// Puts the shortcuts of each keyboard button ("mc:keys") into the profile that goes to the tablet.
pub fn attach(profile: &mut Value) {
    let Some(pages) = profile["pages"].as_array_mut() else { return };
    for page in pages.iter_mut() {
        let Some(widgets) = page["widgets"].as_array_mut() else { continue };
        for w in widgets.iter_mut() {
            if w["action"].as_str() != Some("mc:keys") {
                continue;
            }
            let pack = w["mc"].as_str().unwrap_or("").to_string();
            let Ok(k) = keys(&pack) else { continue };
            w["binds"] = k["binds"].clone();
        }
    }
}

/// The token the HakimOS "keys:" buttons understand (see input::keys), when there is one.
pub fn button_token(key: &str) -> Option<String> {
    let k = key.strip_prefix("key.keyboard.")?;
    Some(match k {
        "left.shift" | "right.shift" => "shift".into(),
        "left.control" | "right.control" => "ctrl".into(),
        "left.alt" | "right.alt" => "alt".into(),
        "escape" => "esc".into(),
        "space" | "enter" | "tab" => k.into(),
        k if k.len() == 1 && k.as_bytes()[0].is_ascii_alphanumeric() => k.into(),
        k if k.starts_with('f') && k[1..].parse::<u8>().is_ok() => k.into(),
        _ => return None,
    })
}

/// "key_key.attack:key.mouse.left" -> ("key.attack", "key.mouse.left")
fn parse(line: &str) -> Option<(String, String)> {
    let (a, k) = line.trim_end_matches('\r').strip_prefix("key_")?.split_once(':')?;
    Some((a.to_string(), k.to_string()))
}

/// The shortcuts of one modpack, with the ones that share a key.
pub fn keys(pack: &str) -> Result<Value, String> {
    keys_in(&pack_file(&root(), pack)?)
}
fn keys_in(file: &Path) -> Result<Value, String> {
    let text = std::fs::read_to_string(file).map_err(|e| e.to_string())?;
    let binds: Vec<(String, String)> = text.lines().filter_map(parse).filter(|(_, k)| k != "key.keyboard.unknown").collect();
    let list: Vec<Value> = binds
        .iter()
        .map(|(a, k)| {
            let m = a.split('.').next().unwrap_or("");
            let owner = if m == "key" { "Minecraft".to_string() } else { m.to_string() };
            json!({ "action": a, "mod": owner, "key": k, "label": key_name(k), "token": button_token(k) })
        })
        .collect();
    // the same key on two shortcuts
    let mut conflicts: Vec<Value> = vec![];
    for (i, (a, k)) in binds.iter().enumerate() {
        let same: Vec<&String> = binds.iter().filter(|(_, k2)| k2 == k).map(|(a2, _)| a2).collect();
        if same.len() > 1 && binds[..i].iter().all(|(_, k2)| k2 != k) {
            conflicts.push(json!({ "key": key_name(k), "actions": same }));
        }
        let _ = a;
    }
    Ok(json!({ "binds": list, "conflicts": conflicts, "running": game_running() }))
}

/// Minecraft (javaw.exe) is open: its options must not be changed under it.
pub fn game_running() -> bool {
    crate::hakim::quiet(std::process::Command::new("tasklist").args(["/FI", "IMAGENAME eq javaw.exe", "/NH"]))
        .output()
        .map(|o| String::from_utf8_lossy(&o.stdout).to_lowercase().contains("javaw.exe"))
        .unwrap_or(false)
}

/// Sets (or adds) one shortcut in a modpack. Refused while Minecraft runs.
pub fn set(pack: &str, action: &str, code: &str) -> Result<(), String> {
    if game_running() {
        return Err("Minecraft draait nog. Sluit het eerst, dan kan ik de sneltoets opslaan.".into());
    }
    let file = pack_file(&root(), pack)?;
    set_in(&file, action, code)
}
fn set_in(file: &Path, action: &str, code: &str) -> Result<(), String> {
    let ok_action = !action.is_empty() && action.len() < 80 && action.chars().all(|c| c.is_ascii_alphanumeric() || "._".contains(c));
    if !ok_action {
        return Err("Die sneltoets-naam klopt niet.".into());
    }
    let key = key_from_code(code).ok_or("Die toets kan ik niet opslaan.")?;
    let text = std::fs::read_to_string(file).map_err(|e| e.to_string())?;
    let bak = file.with_file_name("options.txt.hakim-bak");
    if !bak.exists() {
        std::fs::copy(file, &bak).map_err(|e| e.to_string())?;
    }
    let want = format!("key_{action}:");
    let mut found = false;
    let mut out: Vec<String> = text
        .split('\n')
        .map(|l| {
            if l.trim_end_matches('\r').starts_with(&want) {
                found = true;
                format!("{want}{key}")
            } else {
                l.to_string()
            }
        })
        .collect();
    if !found {
        let at = out.iter().rposition(|l| !l.is_empty()).map(|i| i + 1).unwrap_or(0);
        out.insert(at, format!("{want}{key}"));
    }
    let tmp = file.with_extension("txt.tmp");
    std::fs::write(&tmp, out.join("\n")).map_err(|e| e.to_string())?;
    std::fs::rename(&tmp, file).map_err(|e| e.to_string())
}

/// "Create%20Live%205" -> "Create Live 5" (the names in /api/minecraft/keys/<pack>)
pub fn unescape(s: &str) -> String {
    let b = s.as_bytes();
    let mut out = Vec::new();
    let mut i = 0;
    while i < b.len() {
        if b[i] == b'%' && i + 2 < b.len() {
            if let Ok(v) = u8::from_str_radix(&s[i + 1..i + 3], 16) {
                out.push(v);
                i += 3;
                continue;
            }
        }
        out.push(b[i]);
        i += 1;
    }
    String::from_utf8_lossy(&out).into_owned()
}

#[cfg(test)]
mod tests {
    use super::*;
    fn tmp(text: &str) -> PathBuf {
        let d = std::env::temp_dir().join(format!("hakim-mc-{}-{}", std::process::id(), text.len()));
        let _ = std::fs::create_dir_all(&d);
        let f = d.join("options.txt");
        std::fs::write(&f, text).unwrap();
        let _ = std::fs::remove_file(d.join("options.txt.hakim-bak"));
        f
    }
    #[test]
    fn names_and_codes() {
        assert_eq!(key_name("key.keyboard.left.shift"), "Linker Shift");
        assert_eq!(key_name("key.keyboard.e"), "E");
        assert_eq!(key_name("key.mouse.left"), "Linkermuisknop");
        assert_eq!(key_from_code("KeyE").as_deref(), Some("key.keyboard.e"));
        assert_eq!(key_from_code("ShiftLeft").as_deref(), Some("key.keyboard.left.shift"));
        assert_eq!(key_from_code("F5").as_deref(), Some("key.keyboard.f5"));
        assert_eq!(key_from_code("Digit7").as_deref(), Some("key.keyboard.7"));
        assert_eq!(key_from_code("Ä"), None);
        assert_eq!(button_token("key.keyboard.left.control").as_deref(), Some("ctrl"));
        assert_eq!(button_token("key.keyboard.left.bracket"), None);
        assert_eq!(unescape("Create%20Live%205"), "Create Live 5");
    }
    #[test]
    fn conflicts_and_mods() {
        let f = tmp("version:3465\nkey_key.inventory:key.keyboard.e\nkey_jei.recipes:key.keyboard.e\nkey_key.drop:key.keyboard.q\nkey_key.use:key.mouse.right\nkey_key.jump:key.keyboard.unknown\n");
        let v = keys_in(&f).unwrap();
        assert_eq!(v["binds"].as_array().unwrap().len(), 4);
        assert_eq!(v["binds"][1]["mod"], "jei");
        assert_eq!(v["binds"][0]["mod"], "Minecraft");
        assert_eq!(v["conflicts"].as_array().unwrap().len(), 1);
        assert_eq!(v["conflicts"][0]["key"], "E");
    }
    #[test]
    fn set_keeps_the_rest_and_a_backup() {
        let f = tmp("fov:0.0\nkey_key.drop:key.keyboard.q\nfullscreen:false\n");
        set_in(&f, "key.drop", "KeyG").unwrap();
        set_in(&f, "jei.recipes", "KeyR").unwrap();
        set_in(&f, "key.drop", "KeyH").unwrap();
        let t = std::fs::read_to_string(&f).unwrap();
        assert_eq!(t, "fov:0.0\nkey_key.drop:key.keyboard.h\nfullscreen:false\nkey_jei.recipes:key.keyboard.r\n");
        assert_eq!(std::fs::read_to_string(f.with_file_name("options.txt.hakim-bak")).unwrap(), "fov:0.0\nkey_key.drop:key.keyboard.q\nfullscreen:false\n");
        assert!(set_in(&f, "../x", "KeyA").is_err());
        assert!(set_in(&f, "key.drop", "Ä").is_err());
    }
}
