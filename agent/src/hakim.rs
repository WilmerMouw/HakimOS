//! "He Hakim": a small voice helper. The tablet's microphone (micd, port 8796 through `adb forward`) sends sound only when it
//! hears something. Then a child process (`tabdeck-agent --hakim-ears`, Vosk, offline, CPU only) turns it into words; it is
//! closed again after a short silence, so an idle helper costs no memory. No AI model: the words are matched with the user's own
//! buttons, a few built-in commands and the programs in the Start menu. Sound and text are never stored or sent anywhere.
use serde_json::{json, Value};
use std::io::{BufRead, Read, Write};
use std::net::TcpStream;
use std::process::{Child, Command, Stdio};
use std::sync::atomic::{AtomicBool, AtomicU64, Ordering};
use std::sync::Mutex;
use std::time::{Duration, Instant, SystemTime, UNIX_EPOCH};

pub const PORT: u16 = 8796;
/// Until when a sentence counts as a command without the wake word (ms), and the latest that may be stretched to.
static UNTIL: AtomicU64 = AtomicU64::new(0);
static UNTIL_MAX: AtomicU64 = AtomicU64::new(0);
/// The wake word was just heard and the rest of the sentence is still coming (ms).
static AWAKE: AtomicU64 = AtomicU64::new(0);
/// While he talks himself (ms): what the microphone hears then is not a command.
static TALKS: AtomicU64 = AtomicU64::new(0);
static EARS: AtomicBool = AtomicBool::new(false);
static MIC: AtomicBool = AtomicBool::new(false);

fn now_ms() -> u64 {
    SystemTime::now().duration_since(UNIX_EPOCH).map(|d| d.as_millis() as u64).unwrap_or(0)
}
fn listening() -> bool {
    now_ms() < UNTIL.load(Ordering::Relaxed)
}
fn window(ms: u64) {
    UNTIL.store(now_ms() + ms, Ordering::Relaxed);
    UNTIL_MAX.store(now_ms() + ms + 8000, Ordering::Relaxed);
}

/// Folder with `lib` (libvosk) and `model`; see tools/get-vosk.ps1.
fn vosk_dir() -> std::path::PathBuf {
    match std::env::var("HAKIM_VOSK") {
        Ok(d) => d.into(),
        Err(_) => crate::profile_path().parent().unwrap().join("../vosk"),
    }
}
fn installed() -> bool {
    vosk_dir().join("lib/libvosk.dll").exists() && vosk_dir().join("model/conf/model.conf").exists()
}

/// For the tablet: 0 = off, 1 = waiting for "he Hakim", 2 = listening to a command right now.
pub fn state() -> u8 {
    if listening() || now_ms() < AWAKE.load(Ordering::Relaxed) { 2 } else { MIC.load(Ordering::Relaxed) as u8 }
}

pub fn status() -> Value {
    json!({ "installed": installed(), "mic": MIC.load(Ordering::Relaxed), "ears": EARS.load(Ordering::Relaxed) })
}

/// The "Hakim luistert" button: the next sentence is a command, no wake word needed.
pub fn listen() -> Result<(), String> {
    if !installed() {
        return Err("Hakim: spraakherkenning ontbreekt (tools/get-vosk.ps1)".into());
    }
    window(8000);
    Ok(())
}

// ------------------------------------------------------------------------------------------------ understanding

/// How a name sounds, roughly: the speech model does not know every program name ("die scoort" = Discord).
fn sound(s: &str) -> String {
    let mut t = String::new();
    for c in s.to_lowercase().chars() {
        match c {
            'é' | 'è' | 'ë' | 'ê' => t.push('e'),
            'ï' | 'í' | 'î' => t.push('i'),
            'ö' | 'ó' => t.push('o'),
            'ü' | 'ú' => t.push('u'),
            'á' | 'à' | 'ä' => t.push('a'),
            c if c.is_ascii_alphanumeric() => t.push(c),
            _ => {}
        }
    }
    for (a, b) in [("sch", "sk"), ("ph", "f"), ("ck", "k"), ("qu", "kw"), ("x", "ks"), ("ij", "i"), ("y", "i"), ("c", "k"), ("z", "s"), ("v", "f"), ("d", "t")] {
        t = t.replace(a, b);
    }
    let mut out = String::new();
    for c in t.chars() {
        if out.chars().last() != Some(c) || c.is_ascii_digit() {
            out.push(c);
        }
    }
    out
}

fn likeness(a: &str, b: &str) -> f64 {
    let (a, b): (Vec<char>, Vec<char>) = (sound(a).chars().collect(), sound(b).chars().collect());
    if a.is_empty() || b.is_empty() {
        return 0.0;
    }
    let mut row: Vec<usize> = (0..=b.len()).collect();
    for i in 1..=a.len() {
        let mut diag = row[0];
        row[0] = i;
        for j in 1..=b.len() {
            let v = (diag + (a[i - 1] != b[j - 1]) as usize).min(row[j] + 1).min(row[j - 1] + 1);
            diag = row[j];
            row[j] = v;
        }
    }
    let r = 1.0 - row[b.len()] as f64 / a.len().max(b.len()) as f64;
    if a.len().min(b.len()) < 4 && r < 1.0 { 0.0 } else { r }
}

/// 1.0 = the whole name; a single word out of a longer name counts a little less.
fn score(said: &str, name: &str) -> f64 {
    let whole = likeness(said, name);
    let words: Vec<&str> = name.split(|c: char| !c.is_alphanumeric()).filter(|w| w.len() > 3).collect();
    let part = if words.len() > 1 { words.iter().map(|w| likeness(said, w)).fold(0.0, f64::max) - 0.12 } else { 0.0 };
    whole.max(part)
}

fn number(words: &[&str]) -> Option<u32> {
    const ONE: [&str; 20] = ["nul", "een", "twee", "drie", "vier", "vijf", "zes", "zeven", "acht", "negen", "tien", "elf", "twaalf", "dertien", "veertien", "vijftien", "zestien", "zeventien", "achttien", "negentien"];
    const TEN: [&str; 8] = ["twintig", "dertig", "veertig", "vijftig", "zestig", "zeventig", "tachtig", "negentig"];
    let w: String = words.iter().filter(|w| !matches!(**w, "procent" | "op" | "naar")).copied().collect::<String>().replace(['é', 'ë'], "e");
    if let Ok(n) = w.parse::<u32>() {
        return (n <= 100).then_some(n);
    }
    match w.as_str() {
        "honderd" | "vol" | "maximaal" | "maximum" => return Some(100),
        "helft" | "dehelft" => return Some(50),
        _ => {}
    }
    if let Some(i) = ONE.iter().position(|x| *x == w) {
        return Some(i as u32);
    }
    for (t, ten) in TEN.iter().enumerate() {
        if let Some(rest) = w.strip_suffix(ten) {
            let base = 20 + 10 * t as u32;
            if rest.is_empty() {
                return Some(base);
            }
            return rest.strip_suffix("en").and_then(|r| ONE[1..10].iter().position(|x| *x == r)).map(|i| base + i as u32 + 1);
        }
    }
    None
}

#[derive(Debug, PartialEq, Clone)]
struct Plan {
    action: String,
    value: Option<f64>,
    say: String,
}
#[derive(Default)]
struct Ctx {
    volume: u32,
    muted: bool,
    mic_muted: bool,
    webcam: bool,
    /// (label, action) of the user's buttons
    buttons: Vec<(String, String)>,
    /// (name, AppsFolder id)
    apps: Vec<(String, String)>,
}

fn best<'a>(said: &str, list: &'a [(String, String)]) -> Option<(f64, &'a (String, String))> {
    list.iter().map(|x| (score(said, &x.0), x)).filter(|x| x.0 >= 0.7).fold(None, |a: Option<(f64, _)>, x| match a {
        // on a tie the shorter name wins ("Steam" over "Steam Support Center")
        Some(b) if b.0 > x.0 || (b.0 == x.0 && b.1 .0.len() <= x.1 .0.len()) => Some(b),
        _ => Some(x),
    })
}

fn understand(text: &str, c: &Ctx) -> Option<Plan> {
    let low = text.to_lowercase();
    let mut w: Vec<&str> = low.split(|x: char| x.is_whitespace() || ",.!?%".contains(x)).filter(|x| !x.is_empty()).collect();
    const FILL: [&str; 17] = ["de", "het", "een", "even", "eens", "alsjeblieft", "graag", "app", "programma", "voor", "mij", "me", "nu", "kun", "je", "wil", "maar"];
    while w.first().is_some_and(|x| FILL.contains(x)) {
        w.remove(0);
    }
    while w.last().is_some_and(|x| FILL.contains(x) && *x != "een") {
        w.pop();
    }
    let has = |l: &[&str]| w.iter().any(|x| l.contains(x));
    let plan = |a: &str, v: Option<f64>, s: String| Some(Plan { action: a.into(), value: v, say: s });
    if w.is_empty() {
        return None;
    }
    let opens = matches!(w[0], "open" | "opent" | "openen" | "opend" | "start" | "starten" | "starte");
    if !opens {
        let mic = has(&["microfoon", "micro", "mic"]);
        let vol = has(&["volume", "geluid"]);
        let up = has(&["harder", "hoger", "omhoog", "luider"]);
        let down = has(&["zachter", "lager", "omlaag", "minder"]);
        let off = has(&["uit", "dempen", "demp", "stil", "uitzetten"]);
        let on = has(&["aan", "aanzetten"]);
        if has(&["wissel", "wisselen", "verwissel"]) && (vol || w.len() == 1) {
            return plan("aout.next", None, "Geluidsuitgang wisselen".into());
        }
        if mic && (off || on) {
            if off == c.mic_muted {
                return plan("", None, if off { "Microfoon was al uit" } else { "Microfoon was al aan" }.into());
            }
            return plan("mic.mute_toggle", None, if off { "Microfoon uit" } else { "Microfoon aan" }.into());
        }
        if vol || ((up || down) && w.len() <= 3) {
            let after = w.iter().position(|x| matches!(*x, "op" | "naar")).map(|i| i + 1).or_else(|| w.iter().position(|x| matches!(*x, "volume" | "geluid")).map(|i| i + 1));
            if let Some(n) = after.and_then(|i| number(&w[i..])) {
                return plan("volume.set", Some(n as f64), format!("Volume {n}%"));
            }
            if up || down {
                let n = if up { (c.volume + 10).min(100) } else { c.volume.saturating_sub(10) };
                return plan("volume.set", Some(n as f64), format!("Volume {n}%"));
            }
            if off || on {
                if off == c.muted {
                    return plan("", None, if off { "Geluid was al uit" } else { "Geluid was al aan" }.into());
                }
                return plan("volume.mute_toggle", None, if off { "Geluid uit" } else { "Geluid aan" }.into());
            }
        }
        if w.len() <= 4 {
            if has(&["volgende", "volgend"]) {
                return plan("keys:media_next", None, "Volgende nummer".into());
            }
            if has(&["vorige", "vorig"]) {
                return plan("keys:media_prev", None, "Vorige nummer".into());
            }
            let music = has(&["muziek", "liedje", "nummer", "spotify"]);
            if has(&["pauze", "pauzeer", "pauzeren", "afspelen", "speel"]) || (music && has(&["stop", "verder", "aan", "uit"])) {
                return plan("keys:media_play", None, "Play / pauze".into());
            }
            if has(&["vergrendel", "vergrendelen", "slot"]) {
                return plan("system.lock", None, "Pc vergrendelen".into());
            }
            if has(&["screenshot", "schermafbeelding", "schermafdruk"]) {
                return plan("keys:win+shift+s", None, "Screenshot".into());
            }
            if has(&["bureaublad"]) {
                return plan("keys:win+d", None, "Bureaublad".into());
            }
            if has(&["webcam"]) && (on || off) {
                if on == c.webcam {
                    return plan("", None, if on { "Webcam was al aan" } else { "Webcam was al uit" }.into());
                }
                return plan("webcam.toggle", None, if on { "Webcam aan" } else { "Webcam uit" }.into());
            }
        }
    }
    let mut rest = if opens { &w[1..] } else { &w[..] };
    while rest.first().is_some_and(|x| FILL.contains(x) || *x == "op") {
        rest = &rest[1..];
    }
    let mut said = rest.join(" ");
    // the speech model has no word for Discord; this is what it makes of it
    if opens && (said.ends_with("scoort") || said.ends_with("escort")) {
        said = "discord".into();
    }
    let b = best(&said, &c.buttons).filter(|(s, (_, a))| {
        // a command the user wrote himself only runs on a (nearly) exact match, and only when told to open/start something
        // or when the label is really said: a misheard word must never run a script
        if a.starts_with("cmd:") || a.starts_with("ps:") { *s >= 0.9 } else { opens || *s >= 0.8 }
    });
    let a = if opens { best(&said, &c.apps) } else { None };
    match (b, a) {
        (Some((s, (n, act))), a) if a.map_or(true, |(t, _)| s + 0.05 >= t) => plan(act, None, n.clone()),
        (_, Some((_, (n, id)))) => plan(&format!("app:{id}"), None, format!("{n} openen")),
        _ => None,
    }
}

// ------------------------------------------------------------------------------------------------ doing

fn quiet(c: &mut Command) -> &mut Command {
    #[cfg(windows)]
    {
        use std::os::windows::process::CommandExt;
        c.creation_flags(0x0800_0000);
    }
    c
}

static APPS: Mutex<Option<(Instant, Vec<(String, String)>)>> = Mutex::new(None);

/// Everything in the Start menu, Store apps included. Older than ten minutes: still used, and read again in the background.
fn start_apps() -> Vec<(String, String)> {
    let old = APPS.lock().unwrap().clone();
    match old {
        Some((t, v)) => {
            if t.elapsed() > Duration::from_secs(600) {
                if let Some(c) = APPS.lock().unwrap().as_mut() {
                    c.0 = Instant::now();
                }
                std::thread::spawn(read_apps);
            }
            v
        }
        None => read_apps(),
    }
}

/// On an English Windows the Dutch names work too.
fn add_dutch(v: &mut Vec<(String, String)>) {
    for (nl, en) in [("Rekenmachine", "Calculator"), ("Kladblok", "Notepad"), ("Instellingen", "Settings"), ("Verkenner", "File Explorer"), ("Taakbeheer", "Task Manager"), ("Klok", "Clock"), ("Agenda", "Calendar"), ("Knipprogramma", "Snipping Tool"), ("Foto's", "Photos"), ("Configuratiescherm", "Control Panel")] {
        if !v.iter().any(|a| a.0 == nl) {
            if let Some(id) = v.iter().find(|a| a.0 == en).map(|a| a.1.clone()) {
                v.push((nl.into(), id));
            }
        }
    }
}

fn read_apps() -> Vec<(String, String)> {
    let ps = "[Console]::OutputEncoding=[Text.Encoding]::UTF8; ConvertTo-Json -Compress @(Get-StartApps | Select-Object Name,AppID)";
    let mut v: Vec<(String, String)> = quiet(Command::new("powershell").args(["-NoProfile", "-Command", ps]))
        .output()
        .ok()
        .and_then(|o| serde_json::from_slice::<Value>(&o.stdout).ok())
        .and_then(|v| v.as_array().cloned())
        .unwrap_or_default()
        .iter()
        .filter_map(|a| Some((a["Name"].as_str()?.to_string(), a["AppID"].as_str()?.to_string())))
        .filter(|(n, id)| {
            let n = n.to_lowercase();
            !id.starts_with("http") && !["uninstall", "verwijder", "deïnstall", "readme", "release notes", "documentation", "website"].iter().any(|x| n.contains(x))
        })
        .collect();
    add_dutch(&mut v);
    if !v.is_empty() {
        *APPS.lock().unwrap() = Some((Instant::now(), v.clone()));
    }
    v
}

fn context(need_apps: bool) -> Ctx {
    let profile = crate::load_profile().unwrap_or(Value::Null);
    let (volume, muted) = crate::audio::get(false).unwrap_or((50, false));
    let buttons = crate::widgets(&profile)
        .filter(|w| w["type"] == "button")
        .filter_map(|w| Some((w["label"].as_str()?.to_string(), w["action"].as_str()?.to_string())))
        .filter(|(l, a)| !l.is_empty() && a != "hakim.listen" && !a.starts_with("slider.") && !a.starts_with("page:"))
        .collect();
    Ctx {
        volume,
        muted,
        mic_muted: crate::audio::get(true).map(|x| x.1).unwrap_or(false),
        webcam: crate::webcam::active(),
        buttons,
        apps: if need_apps { start_apps() } else { vec![] },
    }
}

/// Small talk: questions he can answer himself. `now` is the local time in seconds since 1970.
fn chat(low: &str, now: i64) -> Option<String> {
    let w: Vec<&str> = low.split(|x: char| !x.is_alphanumeric()).filter(|x| !x.is_empty()).collect();
    let has = |x: &str| w.contains(&x);
    let (days, secs) = (now.div_euclid(86400), now.rem_euclid(86400));
    if has("laat") && (has("hoe") || has("is")) {
        let (h, m) = (secs / 3600, secs / 60 % 60);
        return Some(if m == 0 { format!("Het is {h} uur.") } else { format!("Het is {h} uur {m}.") });
    }
    if (has("dag") || has("datum")) && (has("welke") || has("vandaag") || has("wat")) {
        const DAY: [&str; 7] = ["donderdag", "vrijdag", "zaterdag", "zondag", "maandag", "dinsdag", "woensdag"];
        const MON: [&str; 12] = ["januari", "februari", "maart", "april", "mei", "juni", "juli", "augustus", "september", "oktober", "november", "december"];
        let z = days + 719468;
        let doe = z.rem_euclid(146097);
        let yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
        let doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
        let mp = (5 * doy + 2) / 153;
        return Some(format!("Het is {} {} {}.", DAY[days.rem_euclid(7) as usize], doy - (153 * mp + 2) / 5 + 1, MON[((mp + 2) % 12) as usize]));
    }
    if has("wie") && has("ben") {
        return Some("Ik ben Hakim, het boekje van HakimOS.".into());
    }
    if has("wat") && (has("kan") || has("kun")) {
        return Some("Ik kan programma's openen, het volume regelen, muziek bedienen en op je knoppen drukken.".into());
    }
    if has("gaat") && has("hoe") {
        return Some("Met mij gaat het goed!".into());
    }
    if has("bedankt") || has("dank") || has("dankjewel") {
        return Some("Graag gedaan!".into());
    }
    if w.len() <= 2 && (has("hallo") || has("hoi")) {
        return Some("Hallo!".into());
    }
    None
}

/// What he says after doing something.
fn reply(p: &Plan) -> String {
    if let Some(n) = p.say.strip_suffix(" openen") {
        format!("Oké, ik open {n}.")
    } else if p.action == "volume.set" {
        format!("Het volume staat op {} procent.", p.value.unwrap_or(0.0))
    } else if p.action.is_empty() {
        format!("{}.", p.say)
    } else {
        format!("Oké. {}.", p.say)
    }
}

/// One command, done and answered by the book on the tablet.
pub fn ask(text: &str) -> Result<String, String> {
    let r = command(text);
    match &r {
        Ok(t) => say(t, t),
        Err(e) => say(e, "Sorry, dat lukt niet."),
    }
    r
}

/// Runs one spoken (or typed) command and returns his answer.
fn command(text: &str) -> Result<String, String> {
    let low = text.trim().to_lowercase();
    if let Some(t) = chat(&low, crate::local_epoch()) {
        return Ok(t);
    }
    let c = context(low.contains("open") || low.contains("start"));
    let Some(p) = understand(&low, &c) else { return Err(format!("Sorry, dat snap ik niet. Ik hoorde: {low}")) };
    if let Some(id) = p.action.strip_prefix("app:") {
        quiet(Command::new("explorer.exe").arg(format!("shell:AppsFolder\\{id}"))).spawn().map_err(|e| e.to_string())?;
    } else if !p.action.is_empty() {
        crate::sysx::handle(&p.action, p.value).unwrap_or_else(|| crate::perform(&p.action, p.value))?;
    }
    Ok(reply(&p))
}

// ------------------------------------------------------------------------------------------------ talking

struct Answer {
    n: u64,
    msgs: Vec<String>,
}
static ANSWER: Mutex<Answer> = Mutex::new(Answer { n: 0, msgs: vec![] });

/// The messages of his last answer for a tablet that has seen answer `seen`; u64::MAX = only tell the number.
pub fn answer(seen: u64) -> (u64, Option<Vec<String>>) {
    let a = ANSWER.lock().unwrap();
    (a.n, (seen != u64::MAX && a.n != seen).then(|| a.msgs.clone()))
}

/// Shows `text` next to the book on the tablet and speaks `aloud` (profile.voice.speaker: tablet, pc or off).
/// Windows' own voice makes the sound, in a child process, so nothing stays in memory.
fn say(text: &str, aloud: &str) {
    let plain: String = text.chars().filter(|c| !c.is_control()).take(150).map(|c| match c {
        'é' | 'è' | 'ë' | 'ê' => 'e', 'ï' | 'í' | 'î' => 'i', 'ö' | 'ó' | 'ô' => 'o', 'ü' | 'ú' | 'û' => 'u', 'á' | 'à' | 'ä' | 'â' => 'a', c => c,
    }).collect();
    let aloud = aloud.to_string();
    std::thread::spawn(move || {
        let v = crate::load_profile().map(|p| p["voice"].clone()).unwrap_or(Value::Null);
        let to = v["speaker"].as_str().unwrap_or("tablet").to_string();
        let vol = v["volume"].as_f64().unwrap_or(100.0).clamp(0.0, 100.0) / 100.0;
        let mut pcm = if to == "off" || vol == 0.0 { vec![] } else { speech(&aloud) };
        for s in pcm.chunks_exact_mut(2) {
            let x = (i16::from_le_bytes([s[0], s[1]]) as f64 * vol) as i16;
            s.copy_from_slice(&x.to_le_bytes());
        }
        let ms = pcm.len() as u64 / 32;
        if ms > 0 {
            TALKS.store(now_ms() + ms + 900, Ordering::Relaxed);
        }
        use base64::Engine;
        let data = if to == "tablet" { base64::engine::general_purpose::STANDARD.encode(&pcm) } else { String::new() };
        let parts: Vec<&str> = if data.is_empty() { vec![""] } else { data.as_bytes().chunks(40_000).map(|c| std::str::from_utf8(c).unwrap()).collect() };
        let msgs = parts.iter().enumerate().map(|(i, d)| json!({"type": "say", "text": plain, "ms": ms, "i": i, "n": parts.len(), "data": d}).to_string()).collect();
        {
            let mut a = ANSWER.lock().unwrap();
            a.n += 1;
            a.msgs = msgs;
        }
        if to == "pc" && ms > 0 {
            play_here(&pcm);
        }
    });
}

/// 16 kHz mono PCM of a Dutch sentence; empty when Windows has no Dutch voice.
fn speech(text: &str) -> Vec<u8> {
    let Ok(exe) = std::env::current_exe() else { return vec![] };
    let mut v = quiet(Command::new(exe).arg("--hakim-say").arg(text)).stdin(Stdio::null()).stderr(Stdio::null()).output().map(|o| o.stdout).unwrap_or_default();
    v.truncate(v.len() & !1);
    v
}

#[cfg(windows)]
fn play_here(pcm: &[u8]) {
    use windows::Win32::Media::Audio::{PlaySoundW, SND_MEMORY, SND_NODEFAULT, SND_SYNC};
    let mut w = b"RIFF".to_vec();
    w.extend((36 + pcm.len() as u32).to_le_bytes());
    w.extend(b"WAVEfmt ");
    for (v, n) in [(16u32, 4), (1, 2), (1, 2), (16000, 4), (32000, 4), (2, 2), (16, 2)] {
        w.extend(&v.to_le_bytes()[..n]);
    }
    w.extend(b"data");
    w.extend((pcm.len() as u32).to_le_bytes());
    w.extend(pcm);
    unsafe {
        let _ = PlaySoundW(windows::core::PCWSTR(w.as_ptr() as *const u16), None, SND_MEMORY | SND_SYNC | SND_NODEFAULT);
    }
}
#[cfg(not(windows))]
fn play_here(_: &[u8]) {}

/// The child process that speaks: raw PCM on stdout, silence at both ends cut off, as loud as fits.
#[cfg(windows)]
pub fn say_main(text: &str) {
    use windows::core::HSTRING;
    use windows::Media::SpeechSynthesis::SpeechSynthesizer;
    use windows::Storage::Streams::DataReader;
    let wav = || -> windows::core::Result<Vec<u8>> {
        let s = SpeechSynthesizer::new()?;
        let voice = SpeechSynthesizer::AllVoices()?.into_iter().find(|v| v.Language().is_ok_and(|l| l.to_string().starts_with("nl")));
        let Some(voice) = voice else { return Ok(vec![]) };
        s.SetVoice(&voice)?;
        let st = s.SynthesizeTextToStreamAsync(&HSTRING::from(text))?.get()?;
        let n = st.Size()? as u32;
        let r = DataReader::CreateDataReader(&st.GetInputStreamAt(0)?)?;
        r.LoadAsync(n)?.get()?;
        let mut b = vec![0u8; n as usize];
        r.ReadBytes(&mut b)?;
        Ok(b)
    };
    let w = match wav() {
        Ok(w) => w,
        Err(e) => return eprintln!("{e}"),
    };
    let u32_at = |i: usize| w.get(i..i + 4).map(|b| u32::from_le_bytes([b[0], b[1], b[2], b[3]])).unwrap_or(0);
    let (mut i, mut rate, mut pcm) = (12, 16000u32, vec![]);
    while i + 8 <= w.len() {
        let n = u32_at(i + 4) as usize;
        match &w[i..i + 4] {
            b"fmt " => rate = u32_at(i + 12).max(1),
            b"data" => pcm = w[i + 8..(i + 8 + n).min(w.len())].chunks_exact(2).map(|b| i16::from_le_bytes([b[0], b[1]]) as f32).collect::<Vec<f32>>(),
            _ => {}
        }
        i += 8 + n + (n & 1);
    }
    if rate != 16000 {
        let step = rate as f32 / 16000.0;
        pcm = (0..(pcm.len() as f32 / step) as usize).map(|k| pcm[(k as f32 * step) as usize]).collect();
    }
    let peak = pcm.iter().fold(1f32, |p, x| p.max(x.abs()));
    let (Some(a), Some(b)) = (pcm.iter().position(|x| x.abs() > peak * 0.02), pcm.iter().rposition(|x| x.abs() > peak * 0.02)) else { return };
    let out: Vec<u8> = pcm[a.saturating_sub(400)..(b + 1600).min(pcm.len())].iter().flat_map(|x| ((x * 30000.0 / peak) as i16).to_le_bytes()).collect();
    let _ = std::io::stdout().write_all(&out);
}
#[cfg(not(windows))]
pub fn say_main(_: &str) {}

/// What follows the wake word, if it was said.
fn after_wake(text: &str) -> Option<String> {
    let w: Vec<&str> = text.split_whitespace().collect();
    let i = w.iter().position(|x| matches!(*x, "hakim" | "akim" | "hakims"))?;
    Some(w[i + 1..].join(" "))
}

/// One sentence, understood twice: freely, and with only the words the helper knows (that one survives bad sound).
fn heard(line: &str) {
    if line == "!" {
        return AWAKE.store(now_ms() + 6000, Ordering::Relaxed);
    }
    AWAKE.store(0, Ordering::Relaxed);
    let (free, known) = line.split_once('\t').unwrap_or((line, ""));
    let known = known.replace("[unk]", " ");
    let mut tries: Vec<String> = [after_wake(free), after_wake(&known)].into_iter().flatten().collect();
    if tries.is_empty() {
        if !listening() {
            return;
        }
        tries = vec![free.to_string(), known];
    }
    tries.retain(|t| !t.trim().is_empty());
    if tries.is_empty() {
        if !free.is_empty() || line.contains("hakim") {
            window(6000);
        }
        return;
    }
    UNTIL.store(0, Ordering::Relaxed);
    let mut said = String::new();
    for t in &tries {
        match command(t) {
            Ok(m) => return say(&m, &m),
            Err(e) if said.is_empty() => said = e,
            Err(_) => {}
        }
    }
    say(&said, "Sorry, dat snap ik niet.");
}

/// Words for the second, strict listener: the commands plus the names of the user's buttons and programs.
fn words() -> String {
    const BASE: &str = "hé hakim open start het de op naar en zet volume geluid microfoon harder zachter hoger lager aan uit volgende vorige nummer liedje muziek pauze stop vergrendel pc computer screenshot bureaublad webcam wissel procent een twee drie vier vijf zes zeven acht negen tien vijftien twintig dertig veertig vijftig zestig zeventig tachtig negentig honderd klap blok die scoort hoe laat is welke dag vandaag datum wie wat ben je jij kan kun gaat bedankt dankjewel hallo";
    let c = context(true);
    let mut v: Vec<String> = BASE.split(' ').map(String::from).collect();
    for n in c.buttons.iter().chain(c.apps.iter()) {
        v.extend(n.0.to_lowercase().split(|x: char| !x.is_alphabetic()).filter(|x| x.len() > 2).map(String::from));
    }
    v.sort();
    v.dedup();
    v.push("[unk]".into());
    serde_json::to_string(&v).unwrap()
}

// ------------------------------------------------------------------------------------------------ hearing

fn ears() -> Option<Child> {
    let mut c = quiet(Command::new(std::env::current_exe().ok()?).arg("--hakim-ears").env("HAKIM_WORDS", words())).stdin(Stdio::piped()).stdout(Stdio::piped()).stderr(Stdio::null()).spawn().ok()?;
    let out = c.stdout.take()?;
    std::thread::spawn(move || {
        for l in std::io::BufReader::new(out).lines().map_while(Result::ok) {
            heard(&l);
        }
    });
    Some(c)
}

/// Follows the tablet's microphone while the helper is on (profile.voice.enabled) or its button was pressed.
pub fn serve() {
    loop {
        let on = || installed() && (listening() || crate::load_profile().map(|p| p["voice"]["enabled"] == true).unwrap_or(false));
        if !on() {
            std::thread::sleep(Duration::from_millis(300));
            continue;
        }
        let mut child: Option<Child> = None;
        start_apps();
        if let Ok(mut s) = TcpStream::connect(("127.0.0.1", PORT)) {
            let _ = s.set_read_timeout(Some(Duration::from_secs(4)));
            let (mut last_sound, mut last_check) = (Instant::now(), Instant::now());
            loop {
                let mut n = [0u8; 2];
                if s.read_exact(&mut n).is_err() {
                    break;
                }
                MIC.store(true, Ordering::Relaxed);
                let mut n = u16::from_le_bytes(n) as usize;
                let mut msg = vec![0u8; 2 + n];
                msg[..2].copy_from_slice(&(n as u16).to_le_bytes());
                if s.read_exact(&mut msg[2..]).is_err() {
                    break;
                }
                if now_ms() < TALKS.load(Ordering::Relaxed) {
                    n = 0;
                    msg = vec![0, 0];
                }
                if n > 0 {
                    last_sound = Instant::now();
                    if listening() {
                        let t = (now_ms() + 3000).min(UNTIL_MAX.load(Ordering::Relaxed));
                        UNTIL.fetch_max(t, Ordering::Relaxed);
                    }
                    if child.is_none() {
                        child = ears();
                    }
                }
                let broken = child.as_mut().is_some_and(|c| c.stdin.as_mut().map_or(true, |i| i.write_all(&msg).is_err()));
                if broken || last_sound.elapsed() > Duration::from_secs(15) {
                    stop(&mut child);
                }
                EARS.store(child.is_some(), Ordering::Relaxed);
                if last_check.elapsed() > Duration::from_secs(1) {
                    last_check = Instant::now();
                    if !on() {
                        break;
                    }
                }
            }
        }
        stop(&mut child);
        MIC.store(false, Ordering::Relaxed);
        EARS.store(false, Ordering::Relaxed);
        std::thread::sleep(Duration::from_millis(if listening() { 300 } else { 2000 }));
    }
}

fn stop(c: &mut Option<Child>) {
    if let Some(mut c) = c.take() {
        drop(c.stdin.take()); // end of input: it finishes its last sentence and leaves
        std::thread::spawn(move || {
            std::thread::sleep(Duration::from_secs(3));
            let _ = c.kill();
            let _ = c.wait();
        });
    }
}

/// The child process: blocks (u16 length + 16 kHz mono PCM) on stdin, one recognised sentence per line on stdout.
#[cfg(windows)]
pub fn ears_main() -> Result<(), String> {
    use std::ffi::{c_char, c_int, c_void, CStr, CString};
    use windows::core::{HSTRING, PCSTR};
    use windows::Win32::System::LibraryLoader::{GetProcAddress, LoadLibraryExW, LOAD_WITH_ALTERED_SEARCH_PATH};
    let dir = std::fs::canonicalize(vosk_dir()).map_err(|e| e.to_string())?;
    let plain = |p: std::path::PathBuf| p.to_string_lossy().trim_start_matches(r"\\?\").to_string();
    unsafe {
        let lib = LoadLibraryExW(&HSTRING::from(plain(dir.join("lib").join("libvosk.dll"))), None, LOAD_WITH_ALTERED_SEARCH_PATH).map_err(|e| e.to_string())?;
        macro_rules! get {
            ($n:literal, $t:ty) => {
                std::mem::transmute::<_, $t>(GetProcAddress(lib, PCSTR(concat!($n, "\0").as_ptr())).ok_or($n)?)
            };
        }
        let log = get!("vosk_set_log_level", unsafe extern "C" fn(c_int));
        let model_new = get!("vosk_model_new", unsafe extern "C" fn(*const c_char) -> *mut c_void);
        let rec_new = get!("vosk_recognizer_new", unsafe extern "C" fn(*mut c_void, f32) -> *mut c_void);
        let rec_words = get!("vosk_recognizer_new_grm", unsafe extern "C" fn(*mut c_void, f32, *const c_char) -> *mut c_void);
        let partial = get!("vosk_recognizer_partial_result", unsafe extern "C" fn(*mut c_void) -> *const c_char);
        let accept = get!("vosk_recognizer_accept_waveform", unsafe extern "C" fn(*mut c_void, *const c_char, c_int) -> c_int);
        let result = get!("vosk_recognizer_result", unsafe extern "C" fn(*mut c_void) -> *const c_char);
        let last = get!("vosk_recognizer_final_result", unsafe extern "C" fn(*mut c_void) -> *const c_char);
        log(-1);
        let model = model_new(CString::new(plain(dir.join("model"))).unwrap().as_ptr());
        if model.is_null() {
            return Err("model laadt niet".into());
        }
        let rec = rec_new(model, 16000.0);
        let strict = std::env::var("HAKIM_WORDS").ok().and_then(|w| CString::new(w).ok()).map(|w| rec_words(model, 16000.0, w.as_ptr())).filter(|r| !r.is_null());
        let text = |r: *const c_char| {
            let v: Value = serde_json::from_slice(CStr::from_ptr(r).to_bytes()).unwrap_or(Value::Null);
            v["text"].as_str().unwrap_or("").to_string()
        };
        let mut i = std::io::stdin().lock();
        let (mut fed, mut peak, mut known) = (false, 2500f32, String::new());
        let (mut blocks, mut called) = (0u32, false);
        loop {
            let mut n = [0u8; 2];
            let end = i.read_exact(&mut n).is_err();
            let mut b = vec![0u8; u16::from_le_bytes(n) as usize & !1];
            let pause = end || b.is_empty() || i.read_exact(&mut b).is_err();
            let mut free = None;
            if pause {
                if fed {
                    free = Some(text(last(rec)));
                    fed = false;
                }
            } else {
                // bring every voice to about the same level, near or far from the tablet
                let mut pcm: Vec<f32> = b.chunks_exact(2).map(|x| i16::from_le_bytes([x[0], x[1]]) as f32).collect();
                peak = pcm.iter().fold(peak * 0.998, |p, x| p.max(x.abs())).max(2500.0);
                pcm.iter_mut().for_each(|x| *x *= 20000.0 / peak);
                let b: Vec<u8> = pcm.iter().flat_map(|x| (*x as i16).to_le_bytes()).collect();
                fed = true;
                if strict.is_some_and(|s| accept(s, b.as_ptr() as *const c_char, b.len() as c_int) == 1) {
                    known = known + " " + &text(result(strict.unwrap()));
                }
                blocks += 1;
                if !called && blocks % 5 == 0 && strict.is_some_and(|s| CStr::from_ptr(partial(s)).to_string_lossy().contains("hakim")) {
                    called = true;
                    println!("!"); // already show on the tablet that he is listening
                }
                if accept(rec, b.as_ptr() as *const c_char, b.len() as c_int) == 1 {
                    free = Some(text(result(rec)));
                }
            }
            if let Some(f) = free {
                if let Some(s) = strict {
                    known = known + " " + &text(last(s));
                }
                if called || !(f.is_empty() && known.trim().is_empty()) {
                    called = false;
                    println!("{f}\t{}", known.trim());
                }
                known.clear();
            }
            if end {
                return Ok(());
            }
        }
    }
}
#[cfg(not(windows))]
pub fn ears_main() -> Result<(), String> {
    Err("alleen op Windows".into())
}

#[cfg(test)]
mod tests {
    use super::*;
    fn ctx() -> Ctx {
        let l = |v: &[(&str, &str)]| v.iter().map(|(a, b)| (a.to_string(), b.to_string())).collect();
        Ctx {
            volume: 95,
            buttons: l(&[("Kladblok", "run:notepad.exe"), ("Verkenner", "run:explorer.exe"), ("Opslaan", "keys:ctrl+s"), ("Tijd op de pc", "ps:Get-Date"), ("Spotify", "run:spotify:")]),
            apps: l(&[("Discord", "D"), ("Steam", "S"), ("Steam Support Center", "SS"), ("Google Chrome", "C"), ("Visual Studio Code", "V"), ("Rekenmachine", "R"), ("Blender", "B")]),
            ..Default::default()
        }
    }
    fn act(t: &str) -> String {
        understand(t, &ctx()).map(|p| p.action + &p.value.map(|v| format!("={v}")).unwrap_or_default()).unwrap_or("-".into())
    }
    #[test]
    fn commands() {
        for (t, a) in [
            ("open klap blok", "run:notepad.exe"), ("open die scoort", "app:D"), ("start steam", "app:S"), ("open escort", "app:D"), ("open weer scoort", "app:D"), ("klap blok", "run:notepad.exe"), ("open chrome", "app:C"),
            ("open even de rekenmachine", "app:R"), ("open visual studio code", "app:V"), ("opslaan", "keys:ctrl+s"), ("starten spotify", "run:spotify:"),
            ("zet het geluid harder", "volume.set=100"), ("zachter", "volume.set=85"), ("volume op dertig", "volume.set=30"),
            ("zet het volume op vijf en veertig procent", "volume.set=45"), ("volume op tweeëndertig", "volume.set=32"), ("zet het geluid uit", "volume.mute_toggle"),
            ("geluid aan", ""), ("microfoon uit", "mic.mute_toggle"), ("volgende nummer", "keys:media_next"), ("pauze", "keys:media_play"),
            ("vergrendel de pc", "system.lock"), ("webcam aan", "webcam.toggle"), ("wissel het geluid", "aout.next"), ("tijd op de pc", "ps:Get-Date"),
            // must not do anything
            ("tijd op zee", "-"), ("ik ga morgen naar de markt", "-"), ("open de deur", "-"), ("stoppen", "-"), ("wat eten we vanavond", "-"),
        ] {
            assert_eq!(act(t), a, "{t}");
        }
    }
    #[test]
    fn talk() {
        let t = 1_797_948_300; // Tuesday 22 December 2026, 14:05
        assert_eq!(chat("hoe laat is het", t).as_deref(), Some("Het is 14 uur 5."));
        assert_eq!(chat("welke dag is het vandaag", t).as_deref(), Some("Het is dinsdag 22 december."));
        assert!(chat("wie ben jij", t).is_some());
        for c in ["open klap blok", "zet het geluid uit", "volgende nummer", "webcam aan", "tijd op de pc"] {
            assert_eq!(chat(c, t), None, "{c}");
        }
        let r = |c: &str| reply(&understand(c, &ctx()).unwrap());
        assert_eq!(r("open steam"), "Oké, ik open Steam.");
        assert_eq!(r("volume op dertig"), "Het volume staat op 30 procent.");
        assert_eq!(r("geluid aan"), "Geluid was al aan.");
    }
    #[test]
    fn dutch_names() {
        let mut c = Ctx { apps: vec![("Calculator".into(), "K".into()), ("LibreOffice Calc".into(), "L".into())], ..Default::default() };
        add_dutch(&mut c.apps);
        assert_eq!(understand("open rekenmachine", &c).unwrap().action, "app:K");
    }
    #[test]
    fn wake() {
        assert_eq!(after_wake("hé hakim open steam").as_deref(), Some("open steam"));
        assert_eq!(after_wake("heeft hakim").as_deref(), Some(""));
        assert_eq!(after_wake("hakim").as_deref(), Some(""));
        assert_eq!(after_wake("open steam"), None);
    }
}
