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

/// The profile that goes to the tablet: the Minecraft tab gets one tile per modpack, in the free cells.
/// A tile opens that modpack's keyboard; the tablet asks for its shortcuts only then.
pub fn attach(profile: &mut Value) {
    let Some(pages) = profile["pages"].as_array_mut() else { return };
    for page in pages.iter_mut() {
        if page["app"].as_str() != Some("Modrinth App") {
            continue;
        }
        let names: Vec<String> = packs().as_array().into_iter().flatten().filter_map(|p| p["name"].as_str().map(String::from)).collect();
        let cols = page["grid"]["cols"].as_u64().unwrap_or(4) as usize;
        let mut rows = page["grid"]["rows"].as_u64().unwrap_or(3) as usize;
        let Some(widgets) = page["widgets"].as_array_mut() else { continue };
        let mut taken: Vec<(usize, usize)> = widgets.iter().flat_map(|w| {
            let (x, y) = (w["x"].as_u64().unwrap_or(0) as usize, w["y"].as_u64().unwrap_or(0) as usize);
            let (ww, hh) = (w["w"].as_u64().unwrap_or(1) as usize, w["h"].as_u64().unwrap_or(1) as usize);
            (0..hh).flat_map(move |dy| (0..ww).map(move |dx| (x + dx, y + dy)))
        }).collect();
        let mut free = || loop {
            for y in 0..rows {
                for x in 0..cols {
                    if !taken.contains(&(x, y)) {
                        taken.push((x, y));
                        return (x, y);
                    }
                }
            }
            rows += 1; // no room left: one more row
        };
        for name in names {
            let (x, y) = free();
            widgets.push(json!({"type": "button", "icon": "keyboard", "label": name, "action": "mc:keys", "mc": name, "auto": true, "x": x, "y": y, "w": 1, "h": 1}));
        }
        page["grid"]["rows"] = json!(rows);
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

/// "key_key.attack:key.mouse.left" -> ("key.attack", "key.mouse.left", "")
/// A shortcut with a modifier: "key_key.jei.focusSearch:key.keyboard.f:CONTROL" -> (.., "key.keyboard.f", "CONTROL")
fn parse(line: &str) -> Option<(String, String, String)> {
    let (a, rest) = line.trim_end_matches('\r').strip_prefix("key_")?.split_once(':')?;
    let mut it = rest.split(':');
    let key = it.next()?.to_string();
    let m = it.next().unwrap_or("").to_string();
    Some((a.to_string(), key, m))
}

/// "CONTROL" -> "Ctrl", as the tablet shows it; the token for a key press: "ctrl+f".
fn modifier_name(m: &str) -> Option<(&'static str, &'static str)> {
    match m {
        "CONTROL" => Some(("Ctrl", "ctrl")),
        "SHIFT" => Some(("Shift", "shift")),
        "ALT" => Some(("Alt", "alt")),
        _ => None,
    }
}

/// The shortcuts of one modpack, with the ones that share a key.
pub fn keys(pack: &str) -> Result<Value, String> {
    keys_in(&pack_file(&root(), pack)?)
}
fn keys_in(file: &Path) -> Result<Value, String> {
    let text = std::fs::read_to_string(file).map_err(|e| e.to_string())?;
    let binds: Vec<(String, String, String)> = text.lines().filter_map(parse).filter(|(_, k, _)| k != "key.keyboard.unknown").collect();
    let list: Vec<Value> = binds
        .iter()
        .map(|(a, k, m)| {
            let owner_mod = a.split('.').next().unwrap_or("");
            let owner = if owner_mod == "key" { "Minecraft".to_string() } else { owner_mod.to_string() };
            let mn = modifier_name(m);
            let label = match mn {
                Some((shown, _)) => format!("{shown} {}", key_name(k)),
                None => key_name(k),
            };
            let token = match (button_token(k), mn) {
                (Some(t), Some((_, mt))) => Some(format!("{mt}+{t}")),
                (Some(t), None) => Some(t),
                _ => None,
            };
            json!({ "action": a, "mod": owner, "key": k, "label": label, "token": token, "modifier": m })
        })
        .collect();
    // the same key with the same modifier on two shortcuts
    let full = |k: &str, m: &str| if m.is_empty() { k.to_string() } else { format!("{k}:{m}") };
    let mut conflicts: Vec<Value> = vec![];
    for (i, (_, k, m)) in binds.iter().enumerate() {
        let same: Vec<&String> = binds.iter().filter(|(_, k2, m2)| full(k2, m2) == full(k, m)).map(|(a2, _, _)| a2).collect();
        if same.len() > 1 && binds[..i].iter().all(|(_, k2, m2)| full(k2, m2) != full(k, m)) {
            conflicts.push(json!({ "key": list[i]["label"].clone(), "actions": same }));
        }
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
        assert_eq!(parse("key_key.jei.focusSearch:key.keyboard.f:CONTROL"), Some(("key.jei.focusSearch".into(), "key.keyboard.f".into(), "CONTROL".into())));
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
    fn combinations() {
        let f = tmp("key_key.jei.focusSearch:key.keyboard.f:CONTROL\nkey_key.drop:key.keyboard.f\nkey_key.use:key.mouse.left:SHIFT\n");
        let v = keys_in(&f).unwrap();
        assert_eq!(v["binds"][0]["label"], "Ctrl F");
        assert_eq!(v["binds"][0]["token"], "ctrl+f");
        assert_eq!(v["binds"][1]["label"], "F");
        assert_eq!(v["binds"][2]["label"], "Shift Linkermuisknop");
        assert_eq!(v["binds"][2]["token"], serde_json::Value::Null);
        // Ctrl+F and F are different shortcuts: no conflict
        assert_eq!(v["conflicts"].as_array().unwrap().len(), 0);
    }
    #[test]
    fn every_pack_gets_a_free_tile() {
        let mut p = json!({"pages": [{"app": "Modrinth App", "grid": {"cols": 4, "rows": 1},
            "widgets": [{"type": "button", "x": 0, "y": 0, "w": 2, "h": 1, "action": "keys:media_play"}]}]});
        attach(&mut p);
        let page = &p["pages"][0];
        let tiles: Vec<&Value> = page["widgets"].as_array().unwrap().iter().filter(|w| w["auto"] == true).collect();
        assert_eq!(tiles.len(), packs().as_array().unwrap().len());
        // no two widgets share a cell
        let mut cells = std::collections::HashSet::new();
        for w in page["widgets"].as_array().unwrap() {
            for dx in 0..w["w"].as_u64().unwrap() { for dy in 0..w["h"].as_u64().unwrap() {
                assert!(cells.insert((w["x"].as_u64().unwrap() + dx, w["y"].as_u64().unwrap() + dy)));
            } }
        }
        assert!(page["grid"]["rows"].as_u64().unwrap() >= 2);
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
