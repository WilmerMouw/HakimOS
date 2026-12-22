//! "He Hakim": a small voice helper. The tablet's microphone (micd, port 8796 through `adb forward`) sends sound only when it
//! hears something. Then a child process (`tabdeck-agent --hakim-ears`, Vosk, offline, CPU only) turns it into words; it is
//! closed again after a short silence, so an idle helper costs no memory. No AI model: the words are matched with the user's own
//! buttons, a few built-in commands and the programs in the Start menu. Sound and text are never stored or sent anywhere.
use serde_json::{json, Value};
use crate::apps::App;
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

/// 1.0 = the whole name; a few words out of a longer name ("chrome", "forza horizon") count a little less.
fn score(said: &str, name: &str) -> f64 {
    score_part(said, name, 4)
}
/// `least`: how many letters a part of the name must have.
fn score_part(said: &str, name: &str, least: usize) -> f64 {
    let whole = likeness(said, name);
    let w: Vec<&str> = name.split(|c: char| !c.is_alphanumeric()).filter(|w| !w.is_empty()).collect();
    let mut part = 0f64;
    for a in 0..w.len() {
        for b in a + 1..=w.len() {
            let run = w[a..b].join(" ");
            if b - a < w.len() && run.len() >= least {
                part = part.max(likeness(said, &run) - 0.12);
            }
        }
    }
    whole.max(part)
}
/// For choosing which programs are worth a closer look.
pub fn rough(said: &str, name: &str) -> f64 {
    score(said, name)
}
/// The name in "open X", also when "open" was heard as "over" or glued to the name ("overval prijs" = open Fall Guys).
fn verbless(t: &str) -> String {
    let t = t.trim();
    let (w, rest) = t.split_once(' ').unwrap_or((t, ""));
    if opens(w) || w == "opende" {
        return rest.to_string();
    }
    match w.strip_prefix("over").or(w.strip_prefix("open")) {
        Some(x) => format!("{x} {rest}").trim().to_string(),
        None => t.to_string(),
    }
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
    apps: Vec<App>,
}

/// The best name of at least `min`. On a tie the shorter name wins ("Steam" over "SteamVR"), then the higher number.
fn best<'a, T>(said: &str, list: &'a [T], min: f64, how: impl Fn(&str, &T) -> f64, name: impl Fn(&T) -> &str) -> Option<(f64, &'a T)> {
    let mut b: Option<(f64, &T)> = None;
    for x in list {
        let s = how(said, x);
        if s < min {
            continue;
        }
        let better = b.map_or(true, |(t, y)| {
            let (n, m) = (name(x), name(y));
            s > t + 1e-9 || (s > t - 1e-9 && (n.len() < m.len() || (n.len() == m.len() && n > m)))
        });
        if better {
            b = Some((s, x));
        }
    }
    b
}

fn opens(w: &str) -> bool {
    matches!(w, "open" | "opent" | "openen" | "opend" | "start" | "starten" | "starte")
}
/// The name after "open", if that is what was asked.
fn wanted(text: &str) -> Option<String> {
    let w: Vec<&str> = text.split_whitespace().collect();
    let i = w.iter().position(|x| opens(x)).filter(|i| *i <= 3)?;
    let n = w[i + 1..].iter().skip_while(|x| matches!(**x, "de" | "het" | "een" | "even" | "eens" | "app" | "programma" | "op" | "mijn")).copied().collect::<Vec<_>>().join(" ");
    (!n.is_empty()).then_some(n)
}

/// `min`: how sure a program's name must be.
fn understand(text: &str, c: &Ctx, min: f64) -> Option<Plan> {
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
    let opens = opens(w[0]);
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
    let b = best(&said, &c.buttons, min, |s, x| score(s, &x.0), |x| &x.0).filter(|(s, (_, a))| {
        // a command the user wrote himself only runs on a (nearly) exact match, and only when told to open/start something
        // or when the label is really said: a misheard word must never run a script
        if a.starts_with("cmd:") || a.starts_with("ps:") { *s >= 0.9 } else { opens || *s >= 0.8 }
    });
    let hear = |s: &str, a: &App| a.heard.iter().map(|h| score_part(s, &verbless(h), 8) - 0.01).fold(score(s, &a.name), f64::max);
    let a = if opens { best(&said, &c.apps, min, hear, |a| &a.name) } else { None };
    match (b, a) {
        (Some((s, (n, act))), a) if a.map_or(true, |(t, _)| s + 0.05 >= t) => plan(act, None, n.clone()),
        (_, Some((_, a))) => plan(&format!("app:{}", a.target), None, format!("{} openen", a.name)),
        _ => None,
    }
}

// ------------------------------------------------------------------------------------------------ doing

pub fn quiet(c: &mut Command) -> &mut Command {
    #[cfg(windows)]
    {
        use std::os::windows::process::CommandExt;
        c.creation_flags(0x0800_0000);
    }
    c
}

fn context() -> Ctx {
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
        apps: crate::apps::known(),
    }
}

/// Small talk: questions he can answer himself. `now` is the local time in seconds since 1970.
fn chat(low: &str, now: i64) -> Option<String> {
    let w: Vec<&str> = low.split(|x: char| !x.is_alphanumeric()).filter(|x| !x.is_empty()).collect();
    let has = |x: &str| w.contains(&x);
    let (days, secs) = (now.div_euclid(86400), now.rem_euclid(86400));
    if has("laat") && (has("hoe") || has("is")) && w.len() < 6 {
        let (h, m) = (secs / 3600, secs / 60 % 60);
        return Some(if m == 0 { format!("Het is {h} uur.") } else { format!("Het is {h} uur {m}.") });
    }
    if (has("dag") || has("datum")) && (has("welke") || has("vandaag") || has("wat")) && w.len() < 7 {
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
    if has("wat") && (has("kan") || has("kun")) && (has("je") || has("jij") || has("hakim")) && w.len() < 6 {
        return Some("Ik kan programma's openen, rekenen, dingen opzoeken op internet, het weer vertellen, het volume en je muziek regelen en op je knoppen drukken.".into());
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
    let r = command(&[text.to_string()]);
    match &r {
        Ok(t) => say(t, t),
        Err(e) => say(e, e.split(" Ik hoorde:").next().unwrap()),
    }
    r
}

static DRY: AtomicBool = AtomicBool::new(false);
/// `--hakim-try`: sentences on stdin (as they come from the listener), prints what he would do without doing it.
pub fn try_main() {
    DRY.store(true, Ordering::Relaxed);
    for l in std::io::stdin().lines().map_while(Result::ok) {
        let t: Vec<String> = l.split('\t').map(|t| t.replace("[unk]", " ")).filter_map(|t| after_wake(&t)).collect();
        let (n, t0) = (crate::apps::known().len(), Instant::now());
        println!("{} | {} | {:.1} s, {n} known", l.trim(), command(&t).unwrap_or_else(|e| e), t0.elapsed().as_secs_f32());
    }
}

/// Does one command and returns his answer. `tries` are different readings of the same sentence.
fn command(tries: &[String]) -> Result<String, String> {
    let mut tries: Vec<String> = tries.iter().map(|t| t.split_whitespace().collect::<Vec<_>>().join(" ").to_lowercase()).collect();
    // one of the two listeners heard "open": then "over ..." in the other one is that too
    let first = |t: &String, f: &dyn Fn(&str) -> bool| t.split(' ').next().is_some_and(f);
    if tries.iter().any(|t| first(t, &|w| opens(w))) {
        for t in tries.iter_mut().filter(|t| first(t, &|w| !opens(w) && (w.starts_with("over") || w.starts_with("open")))) {
            *t = format!("open {}", verbless(t));
        }
    }
    let mut c = context();
    // "opus team": exactly how "open Steam" sounds to the speech model
    for t in tries.iter_mut().filter(|t| t.starts_with("op") || t.starts_with("ov")) {
        if let Some(a) = c.apps.iter().find(|a| a.heard.iter().any(|h| likeness(t, h) >= 0.92)) {
            if wanted(t).is_none() {
                *t = format!("open {}", a.name.to_lowercase());
            }
        }
    }
    // a question is only what the full listener heard; the other one has too few words for it
    let ask = tries.first().and_then(|t| crate::know::question(t));
    if ask.is_some() {
        tries.truncate(1);
    }
    for t in &tries {
        if let Some(a) = chat(t, crate::local_epoch()).or_else(|| crate::know::sum(t)) {
            return Ok(a);
        }
        if let Some(p) = understand(t, &c, 0.85) {
            return act(&p);
        }
    }
    if let Some(q) = ask {
        if crate::load_profile().is_ok_and(|p| p["voice"]["web"] == false) {
            return Err("Ik mag niet op internet zoeken. Dat kun je aanzetten in Studio.".into());
        }
        return crate::know::answer(&q, crate::local_epoch(), |url| if DRY.load(Ordering::Relaxed) { println!("browser: {url}"); Ok(()) } else { crate::apps::open(url) });
    }
    // a program he does not know yet: only now he looks for it
    let names: Vec<String> = tries.iter().filter_map(|t| wanted(t)).filter(|n| !n.split(' ').all(|w| opens(w))).collect();
    if names.is_empty() {
        return Err(format!("Sorry, dat snap ik niet. Ik hoorde: {}", tries.first().map(String::as_str).unwrap_or("")));
    }
    if !DRY.load(Ordering::Relaxed) {
        say("Momentje, ik zoek het even op.", "Momentje, ik zoek het even op.");
    }
    let find = |apps: Vec<App>, c: &mut Ctx| {
        c.apps = apps;
        [0.85, 0.7].iter().find_map(|min| names.iter().find_map(|n| understand(&format!("open {n}"), c, *min)))
    };
    let mut apps = crate::apps::search();
    crate::apps::learn_near(&mut apps, &names);
    let hit = find(apps.clone(), &mut c);
    let new = apps.iter().filter(|a| a.heard.is_empty()).count();
    if hit.is_none() && new > 0 && new < 40 {
        crate::apps::learn_all(&mut apps);
        if let Some(p) = find(apps, &mut c) {
            return act(&p);
        }
    } else if new > 0 {
        // the first time: learn how all the other names sound too, once
        let wait = std::thread::spawn(move || crate::apps::learn_all(&mut apps));
        if DRY.load(Ordering::Relaxed) {
            let _ = wait.join();
        }
        if hit.is_none() {
            return Err(format!("Dat ken ik nog niet. Ik leer nu alle programma's op je pc, vraag het zo nog eens. Ik hoorde: {}", names[0]));
        }
    }
    match hit {
        Some(p) => act(&p),
        None => Err(format!("Sorry, dat programma kan ik niet vinden. Ik hoorde: {}", names[0])),
    }
}

fn act(p: &Plan) -> Result<String, String> {
    if DRY.load(Ordering::Relaxed) {
        return Ok(format!("{} -> {}", p.say, p.action));
    }
    if let Some(t) = p.action.strip_prefix("app:") {
        crate::apps::open(t)?;
    } else if !p.action.is_empty() {
        crate::sysx::handle(&p.action, p.value).unwrap_or_else(|| crate::perform(&p.action, p.value))?;
    }
    Ok(reply(p))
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
    let plain: String = text.chars().filter(|c| !c.is_control()).take(330).map(|c| match c {
        '–' | '—' => '-', '’' | '‘' => '\'', '“' | '”' | '„' => '"', 'ç' => 'c', 'ñ' => 'n',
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

/// The child process that speaks: raw PCM on stdout.
#[cfg(windows)]
pub fn say_main(text: &str) {
    let out: Vec<u8> = tts(text).iter().flat_map(|x| x.to_le_bytes()).collect();
    let _ = std::io::stdout().write_all(&out);
}

/// Windows' Dutch voice at 16 kHz: silence at both ends cut off, as loud as fits.
#[cfg(windows)]
fn tts(text: &str) -> Vec<i16> {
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
        Err(e) => {
            eprintln!("{e}");
            return vec![];
        }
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
    let (Some(a), Some(b)) = (pcm.iter().position(|x| x.abs() > peak * 0.02), pcm.iter().rposition(|x| x.abs() > peak * 0.02)) else { return vec![] };
    pcm[a.saturating_sub(400)..(b + 1600).min(pcm.len())].iter().map(|x| (x * 30000.0 / peak) as i16).collect()
}
#[cfg(not(windows))]
pub fn say_main(_: &str) {}

fn is_name(w: &str) -> bool {
    matches!(w, "hakim" | "akim" | "hakims")
}
/// Words, with "haak in" and "haag in" (his name in bad sound) as his name.
fn call_words(t: &str) -> Vec<&str> {
    let mut v: Vec<&str> = vec![];
    for w in t.split_whitespace() {
        if w == "in" && matches!(v.last(), Some(&"haak" | &"haag")) {
            *v.last_mut().unwrap() = "hakim";
        } else {
            v.push(w);
        }
    }
    v
}
/// Where his name is called: at the start of a sentence ("Hakim ...", "he Hakim ..."), or after "he" further on. Talking about
/// somebody called Hakim does not count.
fn called_at(w: &[&str]) -> Option<usize> {
    (0..w.len()).find(|&i| is_name(w[i]) && (i == 0 || matches!(w[i - 1], "hé" | "he" | "hey" | "hee") || (i == 1 && matches!(w[0], "heeft" | "geef" | "geeft" | "g" | "een" | "en" | "eh" | "ha" | "het" | "ik" | "nee" | "ja" | "oké"))))
}
/// What follows his name, if he was called.
fn after_wake(text: &str) -> Option<String> {
    let w = call_words(text);
    called_at(&w).map(|i| w[i + 1..].join(" "))
}

/// One sentence, understood twice: freely, and with only the words the helper knows (that one survives bad sound).
fn heard(line: &str) {
    if line == "!" {
        return AWAKE.store(now_ms() + 6000, Ordering::Relaxed);
    }
    AWAKE.store(0, Ordering::Relaxed);
    let parts: Vec<&str> = line.split('\t').collect();
    let (free, known) = (parts[0], parts.get(1).copied().unwrap_or(""));
    let english = parts.get(2).copied().unwrap_or("").to_string();
    let known = known.replace("[unk]", " ");
    let mut tries: Vec<String> = [after_wake(free), after_wake(&known), after_wake(&english)].into_iter().flatten().collect();
    if tries.is_empty() {
        if !listening() {
            return;
        }
        tries = vec![free.to_string(), known, english];
    }
    tries.retain(|t| !t.trim().is_empty());
    if tries.is_empty() {
        if !free.is_empty() || line.contains("hakim") {
            window(6000);
        }
        return;
    }
    UNTIL.store(0, Ordering::Relaxed);
    match command(&tries) {
        Ok(m) => say(&m, &m),
        Err(e) => say(&e, e.split(" Ik hoorde:").next().unwrap()),
    }
}

/// Words for the second, strict listener: the commands plus the names of the user's buttons and programs.
fn words() -> String {
    const BASE: &str = "hé hakim open start het de op naar en zet volume geluid microfoon harder zachter hoger lager aan uit volgende vorige nummer liedje muziek pauze stop vergrendel pc computer screenshot bureaublad webcam wissel procent een twee drie vier vijf zes zeven acht negen tien vijftien twintig dertig veertig vijftig zestig zeventig tachtig negentig honderd klap blok die scoort hoe laat is welke dag vandaag datum wie wat ben je jij kan kun gaat bedankt dankjewel hallo plus min keer maal gedeeld door komma wortel van macht kwadraat hoeveel duizend miljoen elf twaalf dertien veertien zestien zeventien achttien negentien";
    let c = context();
    let mut v: Vec<String> = BASE.split(' ').map(String::from).collect();
    let mut add = |t: &str| v.extend(t.to_lowercase().split(|x: char| !x.is_alphabetic()).filter(|x| x.len() > 2).map(String::from));
    c.buttons.iter().for_each(|b| add(&b.0));
    for a in &c.apps {
        add(&a.name);
        a.heard.iter().for_each(|h| add(h));
    }
    v.sort();
    v.dedup();
    v.push("[unk]".into());
    // whole names too, so they win from loose words (Windows allows 32k per variable)
    let mut size: usize = v.iter().map(|x| x.len() + 3).sum();
    for h in c.apps.iter().flat_map(|a| &a.heard) {
        size += h.len() + 8;
        if size < 30_000 {
            v.push(h.clone());
        }
    }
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
                if n > 0 && listening() {
                    msg[0] |= 1; // a block always has an even length; the low bit tells the child that he was called already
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

#[cfg(windows)]
mod vosk {
    use super::Value;
    use std::ffi::{c_char, c_int, c_void, CStr, CString};
    type P = *mut c_void;
    type Text = unsafe extern "C" fn(P) -> *const c_char;
    pub struct Vosk {
        model: P,
        new: unsafe extern "C" fn(P, f32) -> P,
        new_words: unsafe extern "C" fn(P, f32, *const c_char) -> P,
        accept: unsafe extern "C" fn(P, *const c_char, c_int) -> c_int,
        reset: unsafe extern "C" fn(P),
        partial: Text,
        result: Text,
        last: Text,
    }
    unsafe impl Sync for Vosk {} // the model is read-only; every thread has its own listener
    pub struct Rec<'a>(P, &'a Vosk);
    impl Vosk {
        /// `sub`: the model folder next to lib ("model" = Dutch, "model-en" = English)
        pub fn load(sub: &str) -> Result<Vosk, String> {
            use windows::core::{HSTRING, PCSTR};
            use windows::Win32::System::LibraryLoader::{GetProcAddress, LoadLibraryExW, LOAD_WITH_ALTERED_SEARCH_PATH};
            let dir = std::fs::canonicalize(super::vosk_dir()).map_err(|e| e.to_string())?;
            let plain = |p: std::path::PathBuf| p.to_string_lossy().trim_start_matches(r"\\?\").to_string();
            unsafe {
                let lib = LoadLibraryExW(&HSTRING::from(plain(dir.join("lib").join("libvosk.dll"))), None, LOAD_WITH_ALTERED_SEARCH_PATH).map_err(|e| e.to_string())?;
                macro_rules! get {
                    ($n:literal) => {
                        std::mem::transmute(GetProcAddress(lib, PCSTR(concat!($n, "\0").as_ptr())).ok_or($n)?)
                    };
                }
                let log: unsafe extern "C" fn(c_int) = get!("vosk_set_log_level");
                log(-1);
                let model_new: unsafe extern "C" fn(*const c_char) -> P = get!("vosk_model_new");
                let model = model_new(CString::new(plain(dir.join(sub))).unwrap().as_ptr());
                if model.is_null() {
                    return Err("model laadt niet".into());
                }
                Ok(Vosk {
                    model,
                    new: get!("vosk_recognizer_new"),
                    new_words: get!("vosk_recognizer_new_grm"),
                    accept: get!("vosk_recognizer_accept_waveform"),
                    reset: get!("vosk_recognizer_reset"),
                    partial: get!("vosk_recognizer_partial_result"),
                    result: get!("vosk_recognizer_result"),
                    last: get!("vosk_recognizer_final_result"),
                })
            }
        }
        /// Understands everything, or only `words` (a JSON list).
        pub fn rec(&self, words: Option<&str>) -> Rec<'_> {
            let words = words.and_then(|w| CString::new(w).ok());
            Rec(unsafe { words.map_or_else(|| (self.new)(self.model, 16000.0), |w| (self.new_words)(self.model, 16000.0, w.as_ptr())) }, self)
        }
    }
    impl Rec<'_> {
        /// true = a sentence is complete, see `result`
        pub fn feed(&self, pcm: &[i16]) -> bool {
            unsafe { (self.1.accept)(self.0, pcm.as_ptr() as *const c_char, pcm.len() as c_int * 2) == 1 }
        }
        fn text(&self, f: Text, key: &str) -> String {
            let v: Value = serde_json::from_slice(unsafe { CStr::from_ptr(f(self.0)) }.to_bytes()).unwrap_or(Value::Null);
            v[key].as_str().unwrap_or("").to_string()
        }
        pub fn partial(&self) -> String {
            self.text(self.1.partial, "partial")
        }
        pub fn result(&self) -> String {
            self.text(self.1.result, "text")
        }
        pub fn last(&self) -> String {
            self.text(self.1.last, "text")
        }
        pub fn reset(&self) {
            unsafe { (self.1.reset)(self.0) }
        }
    }
}

/// The child process. Blocks (u16 length + 16 kHz mono PCM, length 0 = silence) on stdin. Asleep it only waits for his name: a
/// listener that knows nothing but "hakim" has to hear it and the full speech model has to agree, on the same few seconds.
/// Nothing else is written down. Then "!" (he was called) and the sentence, "free\tknown words", go to stdout.
#[cfg(windows)]
pub fn ears_main() -> Result<(), String> {
    let v = vosk::Vosk::load("model")?;
    // English words (program names) are heard by the English model; without it only the Dutch one listens
    let ve = vosk::Vosk::load("model-en").ok();
    let wake = v.rec(Some(r#"["hakim", "hé hakim", "[unk]"]"#));
    let free = v.rec(None);
    let words = std::env::var("HAKIM_WORDS").unwrap_or_else(|_| r#"["hakim", "open", "[unk]"]"#.into());
    let strict = v.rec(Some(&words));
    let strict_en = ve.as_ref().map(|e| e.rec(Some(&words)));
    let mut known_en = String::new();
    let is_call = |t: &str| called_at(&call_words(t)).is_some();
    let mut i = std::io::stdin().lock();
    let mut peak = 2500f32;
    let mut known = String::new();
    let mut heard: Vec<i16> = vec![]; // this sentence so far, only while asleep
    let (mut awake, mut maybe, mut called, mut blocks) = (false, false, false, 0u32);
    loop {
        let mut n = [0u8; 2];
        let end = i.read_exact(&mut n).is_err();
        let n = if end { 0 } else { u16::from_le_bytes(n) as usize };
        let mut b = vec![0u8; n & !1];
        let pause = end || b.is_empty() || i.read_exact(&mut b).is_err();
        // bring every voice to about the same level, near or far from the tablet
        let mut pcm: Vec<f32> = b.chunks_exact(2).map(|x| i16::from_le_bytes([x[0], x[1]]) as f32).collect();
        peak = pcm.iter().fold(peak * 0.998, |p, x| p.max(x.abs())).max(2500.0);
        pcm.iter_mut().for_each(|x| *x *= 20000.0 / peak);
        let pcm: Vec<i16> = pcm.iter().map(|x| *x as i16).collect();
        blocks += 1;
        let mut done: Option<String> = None; // a finished sentence
        let mut fed = false;
        if !awake && !pause && n & 1 == 1 {
            awake = true;
            heard.clear();
            free.reset();
            strict.reset();
            if let Some(s) = &strict_en {
                s.reset();
            }
        }
        if !awake {
            heard.extend(&pcm);
            let full = !pause && wake.feed(&pcm);
            let mut fresh = false;
            if !maybe && (full || pause || blocks % 4 == 0) {
                let t = if pause { wake.last() } else if full { wake.result() } else { wake.partial() };
                if t.contains("hakim") {
                    maybe = true;
                    fresh = true;
                    free.reset();
                }
            }
            if maybe {
                let sentence = free.feed(if fresh { &heard } else { &pcm });
                let t = if pause { free.last() } else if sentence { free.result() } else if fresh || blocks % 4 == 0 { free.partial() } else { String::new() };
                if is_call(&t) {
                    awake = true;
                    called = true;
                    fed = true;
                    println!("!"); // the tablet shows it at once
                    strict.reset();
                    if let Some(s) = &strict_en {
                        s.reset();
                        if s.feed(&heard) {
                            known_en = s.result();
                        }
                    }
                    if strict.feed(&heard) {
                        known = strict.result();
                    }
                    if pause || sentence {
                        done = Some(t);
                    }
                } else if sentence || pause {
                    if std::env::var_os("HAKIM_DEBUG").is_some() {
                        eprintln!("not called: {t}"); // only for tests by hand
                    }
                    maybe = false;
                }
            }
            if !awake && (pause || (full && !maybe)) || heard.len() > 16000 * 8 {
                heard.clear();
                if !awake {
                    maybe = false;
                    wake.reset();
                }
            }
        }
        if awake && !fed {
            if pause {
                done = Some(free.last());
            } else {
                if let Some(s) = &strict_en {
                    if s.feed(&pcm) {
                        known_en = known_en + " " + &s.result();
                    }
                }
                if strict.feed(&pcm) {
                    known = known + " " + &strict.result();
                }
                if free.feed(&pcm) {
                    done = Some(free.result());
                }
            }
        }
        if let Some(f) = done {
            known = known + " " + &strict.last();
            if let Some(s) = &strict_en {
                known_en = known_en + " " + &s.last();
            }
            if called || !(f.is_empty() && known.trim().is_empty() && known_en.trim().is_empty()) {
                println!("{f}\t{}\t{}", known.trim(), known_en.trim());
            }
            known.clear();
            known_en.clear();
            heard.clear();
            (awake, maybe, called) = (false, false, false);
            wake.reset();
        }
        if end {
            return Ok(());
        }
    }
}

/// The other child: names on stdin, for each "name\theard\theard" on stdout: what the speech model makes of it when Windows'
/// Dutch and (if there is one) English voice say it.
#[cfg(windows)]
pub fn learn_main() -> Result<(), String> {
    use base64::Engine;
    let mut names = String::new();
    std::io::stdin().read_to_string(&mut names).map_err(|e| e.to_string())?;
    let names: Vec<&str> = names.lines().filter(|l| !l.trim().is_empty()).collect();
    const PS: &str = "Add-Type -AssemblyName System.Speech; $s = New-Object System.Speech.Synthesis.SpeechSynthesizer; $v = $s.GetInstalledVoices() | Where-Object { $_.Enabled -and $_.VoiceInfo.Culture.Name -like 'en*' } | Select-Object -First 1; if ($v) { $s.SelectVoice($v.VoiceInfo.Name); $f = New-Object System.Speech.AudioFormat.SpeechAudioFormatInfo(16000, 'Sixteen', 'Mono'); foreach ($l in @($input)) { $m = New-Object IO.MemoryStream; $s.SetOutputToAudioStream($m, $f); $s.Speak([Text.Encoding]::UTF8.GetString([Convert]::FromBase64String($l))); [Convert]::ToBase64String($m.ToArray()) } }";
    let b64 = base64::engine::general_purpose::STANDARD;
    let mut ps = quiet(Command::new("powershell").args(["-NoProfile", "-NonInteractive", "-Command", PS])).stdin(Stdio::piped()).stdout(Stdio::piped()).stderr(Stdio::null()).spawn().map_err(|e| e.to_string())?;
    if let Some(mut i) = ps.stdin.take() {
        let _ = i.write_all(names.iter().map(|n| b64.encode(n) + "\r\n").collect::<String>().as_bytes());
    }
    let v = vosk::Vosk::load("model")?;
    let ve = vosk::Vosk::load("model-en").ok();
    let hear = |free: &vosk::Rec, pcm: &[i16]| {
        free.reset();
        let mut t = String::new();
        for c in pcm.chunks(4000).chain([&[0i16; 8000][..]]) {
            if free.feed(c) {
                t = t + " " + &free.result();
            }
        }
        t + " " + &free.last()
    };
    let part = names.len().div_ceil(4).max(1);
    let spread = |m: &vosk::Vosk, f: &(dyn Fn(&vosk::Rec, usize) -> String + Sync)| -> Vec<String> {
        let all: Vec<usize> = (0..names.len()).collect();
        std::thread::scope(|s| {
            let t: Vec<_> = all.chunks(part).map(|c| s.spawn(|| { let r = m.rec(None); c.iter().map(|i| f(&r, *i)).collect::<Vec<_>>() })).collect();
            t.into_iter().flat_map(|t| t.join().unwrap_or_default()).collect()
        })
    };
    let dutch = spread(&v, &|r, i| hear(r, &tts(&format!("Hakim, open {}", names[i]))));
    let o = ps.wait_with_output().map_err(|e| e.to_string())?;
    let sounds: Vec<Vec<i16>> = String::from_utf8_lossy(&o.stdout).lines().map(|l| b64.decode(l.trim()).unwrap_or_default().chunks_exact(2).map(|x| i16::from_le_bytes([x[0], x[1]])).collect()).collect();
    let english = match &ve {
        Some(e) => spread(e, &|r, i| sounds.get(i).map(|x| hear(r, x)).unwrap_or_default()),
        None => vec![String::new(); names.len()],
    };
    for (i, n) in names.iter().enumerate() {
        let mut l: Vec<String> = vec![];
        let nl = after_wake(&dutch[i]).unwrap_or_default();
        let en = english.get(i).map(|t| t.split_whitespace().collect::<Vec<_>>().join(" ")).filter(|t| !t.is_empty()).map(|t| format!("open {t}")).unwrap_or_default();
        for w in [nl, en] {
            if sound(&verbless(&w)).len() > 2 && !l.contains(&w) {
                l.push(w);
            }
        }
        println!("{n}\t{}", l.join("\t"));
    }
    Ok(())
}

#[cfg(not(windows))]
pub fn learn_main() -> Result<(), String> {
    Err("alleen op Windows".into())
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
        let l2 = |v: &[(&str, &str)]| v.iter().map(|(a, b)| App { name: a.to_string(), target: b.to_string(), heard: vec![] }).collect();
        Ctx {
            volume: 95,
            buttons: l(&[("Kladblok", "run:notepad.exe"), ("Verkenner", "run:explorer.exe"), ("Opslaan", "keys:ctrl+s"), ("Tijd op de pc", "ps:Get-Date"), ("Spotify", "run:spotify:")]),
            apps: l2(&[("Discord", "D"), ("Steam", "S"), ("Steam Support Center", "SS"), ("Google Chrome", "C"), ("Visual Studio Code", "V"), ("Rekenmachine", "R"), ("Blender", "B")]),
            ..Default::default()
        }
    }
    fn act(t: &str) -> String {
        understand(t, &ctx(), 0.7).map(|p| p.action + &p.value.map(|v| format!("={v}")).unwrap_or_default()).unwrap_or("-".into())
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
        let r = |c: &str| reply(&understand(c, &ctx(), 0.7).unwrap());
        assert_eq!(r("open steam"), "Oké, ik open Steam.");
        assert_eq!(r("volume op dertig"), "Het volume staat op 30 procent.");
        assert_eq!(r("geluid aan"), "Geluid was al aan.");
    }
    #[test]
    fn names() {
        let a = |n: &str, h: &[&str]| App { name: n.into(), target: n.into(), heard: h.iter().map(|x| x.to_string()).collect() };
        let c = Ctx { apps: vec![a("Forza Horizon 5", &[]), a("Forza Horizon 6", &[]), a("Hogwarts Legacy", &["hok warts lekker see"]), a("SteamVR", &[]), a("Steam", &[]), a("Puck", &["pak"]), a("Terminal", &["open ter minne deur"])], ..Default::default() };
        let o = |t: &str| understand(t, &c, 0.7).map(|p| p.action).unwrap_or("-".into());
        assert_eq!(o("open forza horizon"), "app:Forza Horizon 6");
        assert_eq!(o("open hok warts"), "app:Hogwarts Legacy");
        assert_eq!(o("open steam"), "app:Steam");
        assert_eq!(o("open pak"), "app:Puck");
        assert_eq!(o("open de deur"), "-");
        assert_eq!(o("hok warts"), "-"); // programs only after "open"
        assert_eq!(wanted("kan je even de open haard").as_deref(), None);
        assert_eq!(wanted("open even mijn spotify").as_deref(), Some("spotify"));
    }
    #[test]
    fn wake() {
        assert_eq!(after_wake("hé hakim open steam").as_deref(), Some("open steam"));
        assert_eq!(after_wake("heeft hakim").as_deref(), Some(""));
        assert_eq!(after_wake("hakim").as_deref(), Some(""));
        assert_eq!(after_wake("een haag in hoe laat is het").as_deref(), Some("hoe laat is het"));
        assert_eq!(after_wake("ja maar hé hakim open steam").as_deref(), Some("open steam"));
        for t in ["open steam", "ik was gisteren met hakim naar de stad", "hij komt open steam", "de moeder van hakim belt"] {
            assert_eq!(after_wake(t), None, "{t}");
        }
    }
}
