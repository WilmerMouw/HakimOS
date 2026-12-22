//! Every program and game on the PC, for the voice helper. Nothing runs in the background: known programs come from a small
//! file, and only when somebody asks for a program that is not in it the PC is searched (apps.ps1: Start menu, Store, desktop,
//! Steam, Epic, GOG, installed programs). What is found is remembered.
use base64::Engine;
use serde_json::{json, Value};
use std::io::Write;
use std::process::{Command, Stdio};
use std::sync::Mutex;

#[derive(Clone, Debug, Default, PartialEq)]
pub struct App {
    pub name: String,
    /// an URL, a file or shell:AppsFolder\...
    pub target: String,
    /// what the speech model makes of the name ("die scoort" = Discord)
    pub heard: Vec<String>,
}

static KNOWN: Mutex<Option<Vec<App>>> = Mutex::new(None);

fn file() -> std::path::PathBuf {
    crate::profile_path().parent().unwrap().join("../hakim-apps.json")
}

pub fn known() -> Vec<App> {
    KNOWN
        .lock()
        .unwrap()
        .get_or_insert_with(|| {
            let v: Value = std::fs::read(file()).ok().and_then(|b| serde_json::from_slice(&b).ok()).unwrap_or(Value::Null);
            let s = |v: &Value| v.as_str().unwrap_or("").to_string();
            v.as_array().map(|a| a.iter().map(|x| App { name: s(&x[0]), target: s(&x[1]), heard: x[2].as_array().map(|h| h.iter().map(s).collect()).unwrap_or_default() }).collect()).unwrap_or_default()
        })
        .clone()
}

fn remember(v: &[App]) {
    let j: Vec<Value> = v.iter().map(|a| json!([a.name, a.target, a.heard])).collect();
    let tmp = file().with_extension("tmp");
    if std::fs::write(&tmp, serde_json::to_vec(&j).unwrap()).is_ok() {
        let _ = std::fs::rename(&tmp, file());
    }
    *KNOWN.lock().unwrap() = Some(v.to_vec());
}

fn plain(s: &str) -> String {
    s.to_lowercase().chars().filter(|c| c.is_alphanumeric()).collect()
}

/// Raw finds -> one entry per program, without uninstallers, manuals and websites; Dutch names for Windows' own programs.
fn tidy(raw: Vec<(String, String)>) -> Vec<App> {
    const NOT: [&str; 22] = ["uninstall", "verwijder", "deïnstall", "readme", "release notes", "documentation", "website", "manual", "faqs", "wiki", "general help", "bluescreenview help", "format reference", "localization reference", "support center", "link support", "reset preferences", "error reporter", "updater", "module docs", "install additional", " setup"];
    let mut v: Vec<App> = vec![];
    for (name, target) in raw {
        let name = name.replace(['™', '®', '©'], "").trim().to_string();
        let low = name.to_lowercase();
        if name.is_empty() || target.starts_with("http") || target.contains("AppsFolder\\http") || NOT.iter().any(|x| low.contains(x)) || v.iter().any(|a| plain(&a.name) == plain(&name)) {
            continue;
        }
        v.push(App { name, target, heard: vec![] });
    }
    for (nl, en) in [("Rekenmachine", "Calculator"), ("Kladblok", "Notepad"), ("Instellingen", "Settings"), ("Verkenner", "File Explorer"), ("Taakbeheer", "Task Manager"), ("Klok", "Clock"), ("Agenda", "Calendar"), ("Knipprogramma", "Snipping Tool"), ("Foto's", "Photos"), ("Configuratiescherm", "Control Panel"), ("Weer", "Weather"), ("Opdrachtprompt", "Command Prompt")] {
        if !v.iter().any(|a| a.name == nl) {
            if let Some(t) = v.iter().find(|a| a.name == en).map(|a| a.target.clone()) {
                v.push(App { name: nl.into(), target: t, heard: vec![] });
            }
        }
    }
    v
}

fn list() -> Vec<App> {
    let utf16: Vec<u8> = include_str!("apps.ps1").trim_start_matches('\u{feff}').encode_utf16().flat_map(|c| c.to_le_bytes()).collect();
    let code = base64::engine::general_purpose::STANDARD.encode(utf16);
    let out = crate::hakim::quiet(Command::new("powershell").args(["-NoProfile", "-NonInteractive", "-EncodedCommand", &code])).stdin(Stdio::null()).stderr(Stdio::null()).output();
    let v: Value = out.ok().and_then(|o| serde_json::from_slice(&o.stdout).ok()).unwrap_or(Value::Null);
    tidy(v.as_array().map(|a| a.iter().filter_map(|x| Some((x[0].as_str()?.to_string(), x[1].as_str()?.to_string()))).collect()).unwrap_or_default())
}

/// Searches the whole PC.
pub fn search() -> Vec<App> {
    let old = known();
    let mut v = list();
    if v.is_empty() {
        return old;
    }
    for a in &mut v {
        if let Some(o) = old.iter().find(|o| o.name == a.name) {
            a.heard = o.heard.clone();
        }
    }
    remember(&v);
    v
}

/// The speech model has no word for most names, so they are spoken to it once, to learn how it hears them. First only the few
/// that look most like what was `said`: that is quick.
pub fn learn_near(v: &mut [App], said: &[String]) {
    let mut near: Vec<(f64, usize)> = v.iter().enumerate().filter(|(_, a)| a.heard.is_empty()).map(|(i, a)| (said.iter().map(|s| crate::hakim::rough(s, &a.name)).fold(0.0, f64::max), i)).collect();
    near.sort_by(|a, b| b.0.total_cmp(&a.0));
    near.truncate(8);
    learn_these(v, near.into_iter().map(|x| x.1).collect());
}
/// ... and all the others, a part at a time.
pub fn learn_all(v: &mut [App]) {
    static BUSY: Mutex<()> = Mutex::new(());
    let Ok(_one) = BUSY.try_lock() else { return };
    let rest: Vec<usize> = (0..v.len()).filter(|i| v[*i].heard.is_empty()).collect();
    for part in rest.chunks(100) {
        learn_these(v, part.to_vec());
    }
}
fn learn_these(v: &mut [App], which: Vec<usize>) {
    let names: Vec<String> = which.iter().map(|i| v[*i].name.clone()).collect();
    for (n, mut heard) in learn(&names) {
        if let Some(a) = v.iter_mut().find(|a| a.name == n) {
            if heard.is_empty() {
                heard.push(format!("open {}", n.to_lowercase())); // done, nothing useful
            }
            a.heard = heard;
        }
    }
    // somebody else may have learned others in the meantime
    for o in known() {
        if let Some(a) = v.iter_mut().find(|a| a.name == o.name && a.heard.is_empty()) {
            a.heard = o.heard;
        }
    }
    remember(v);
}

fn learn(names: &[String]) -> Vec<(String, Vec<String>)> {
    let Ok(exe) = std::env::current_exe() else { return vec![] };
    let mut c = Command::new(exe);
    crate::hakim::quiet(c.arg("--hakim-learn"));
    #[cfg(windows)]
    std::os::windows::process::CommandExt::creation_flags(&mut c, 0x0800_4000); // no window, and other programs go first
    let Ok(mut c) = c.stdin(Stdio::piped()).stdout(Stdio::piped()).stderr(Stdio::null()).spawn() else { return vec![] };
    if let Some(mut i) = c.stdin.take() {
        let _ = i.write_all(names.join("\n").as_bytes());
    }
    let Ok(o) = c.wait_with_output() else { return vec![] };
    String::from_utf8_lossy(&o.stdout)
        .lines()
        .filter_map(|l| {
            let mut p = l.split('\t');
            Some((p.next()?.to_string(), p.filter(|x| !x.is_empty()).map(String::from).collect()))
        })
        .collect()
}

pub fn open(target: &str) -> Result<(), String> {
    let gone = target.get(1..3) == Some(":\\") && !std::path::Path::new(target).exists();
    if gone {
        remember(&known().into_iter().filter(|a| a.target != target).collect::<Vec<_>>());
        return Err("Sorry, dat programma staat niet meer op je pc.".into());
    }
    #[cfg(windows)]
    unsafe {
        use windows::core::{w, HSTRING, PCWSTR};
        use windows::Win32::UI::{Shell::ShellExecuteW, WindowsAndMessaging::SW_SHOWNORMAL};
        let dir = std::path::Path::new(target).parent().filter(|_| target.get(1..3) == Some(":\\")).map(|d| HSTRING::from(d.as_os_str()));
        let r = ShellExecuteW(None, w!("open"), &HSTRING::from(target), PCWSTR::null(), dir.as_ref().map(|d| PCWSTR(d.as_ptr())).unwrap_or(PCWSTR::null()), SW_SHOWNORMAL);
        return if r.0 as usize > 32 { Ok(()) } else { Err("Sorry, dat programma start niet.".into()) };
    }
    #[cfg(not(windows))]
    crate::input::run(target)
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn tidy_list() {
        let v = tidy([("Calculator", "shell:AppsFolder\\K"), ("Uninstall Steam", "x"), ("Rocket League®", "r"), ("ROCKET LEAGUE", "q"), ("Node.js website", "https://nodejs.org")].map(|(a, b)| (a.to_string(), b.to_string())).to_vec());
        assert_eq!(v.iter().map(|a| a.name.as_str()).collect::<Vec<_>>(), ["Calculator", "Rocket League", "Rekenmachine"]);
        assert_eq!(v[2].target, "shell:AppsFolder\\K");
    }
}
