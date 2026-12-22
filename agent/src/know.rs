//! What Hakim knows: sums (offline) and questions. Questions go to Wikipedia, Wikidata and Open-Meteo, only the words that were
//! asked and only at that moment; no account or key. What has no short answer is opened as a search in the user's browser.
use serde_json::Value;
use std::process::{Command, Stdio};
use std::sync::Mutex;

// ------------------------------------------------------------------------------------------------ sums

/// "honderdvijfentwintig", "driehonderd", "tweeduizend", "12"
fn number(w: &str) -> Option<f64> {
    const ONE: [&str; 20] = ["nul", "een", "twee", "drie", "vier", "vijf", "zes", "zeven", "acht", "negen", "tien", "elf", "twaalf", "dertien", "veertien", "vijftien", "zestien", "zeventien", "achttien", "negentien"];
    const TEN: [&str; 8] = ["twintig", "dertig", "veertig", "vijftig", "zestig", "zeventig", "tachtig", "negentig"];
    if w.starts_with(|c: char| c.is_ascii_digit()) {
        return w.replace(',', ".").parse().ok();
    }
    for (name, size) in [("miljard", 1e9), ("miljoen", 1e6), ("duizend", 1e3), ("honderd", 1e2)] {
        if let Some((a, b)) = w.split_once(name) {
            let a = if a.is_empty() { 1.0 } else { number(a)? };
            let b = if b.is_empty() { 0.0 } else { number(b).or_else(|| number(b.strip_prefix("en")?))? };
            return (b < size).then_some(a * size + b);
        }
    }
    if let Some(i) = ONE.iter().position(|x| *x == w) {
        return Some(i as f64);
    }
    TEN.iter().enumerate().find_map(|(t, ten)| {
        let rest = w.strip_suffix(ten)?;
        let base = 20.0 + 10.0 * t as f64;
        if rest.is_empty() {
            return Some(base);
        }
        ONE[1..10].iter().position(|x| Some(*x) == rest.strip_suffix("en")).map(|i| base + i as f64 + 1.0)
    })
}

#[derive(Clone, Copy, PartialEq, Debug)]
enum T {
    Num(f64),
    Op(char), // + - * / ^
    Pct,
    Root,
    Square(f64),
}

fn tokens(text: &str) -> Option<Vec<T>> {
    let low = text.to_lowercase().replace(['é', 'ë'], "e").replace(['?', '!'], " ").replace("+", " plus ").replace('*', " keer ").replace('/', " gedeeld ").replace('%', " procent ").replace(" - ", " min ").replace('^', " macht ");
    let w: Vec<&str> = low.split_whitespace().collect();
    let mut out = vec![];
    let mut i = 0;
    while i < w.len() {
        // the longest run of words that is one number ("vijf en twintig", "honderd de vierenveertig")
        let mut found = None;
        for j in (i + 1..=(i + 8).min(w.len())).rev() {
            if j - i > 1 && matches!(w[j - 1], "de" | "en") {
                continue;
            }
            let one: String = w[i..j].iter().filter(|x| **x != "de").copied().collect();
            if let Some(n) = number(&one).filter(|_| !matches!(w[i], "de" | "en")) {
                found = Some((n, j));
                break;
            }
        }
        if let Some((mut n, mut j)) = found {
            if w.get(j) == Some(&"komma") || w.get(j) == Some(&"punt") {
                let mut digits = String::new();
                j += 1;
                while let Some(d) = w.get(j).and_then(|x| number(x)) {
                    digits += &format!("{d}");
                    j += 1;
                }
                n += format!("0.{digits}").parse::<f64>().ok().filter(|_| !digits.is_empty())?;
            }
            if w[j..].starts_with(&["en", "een", "half"]) {
                n += 0.5;
                j += 3;
            }
            out.push(T::Num(n));
            i = j;
            continue;
        }
        match w[i] {
            "anderhalf" | "anderhalve" => out.push(T::Num(1.5)),
            "half" | "helft" => out.push(T::Num(0.5)),
            "plus" => out.push(T::Op('+')),
            "min" | "minus" => out.push(T::Op('-')),
            "keer" | "maal" | "x" | "vermenigvuldigd" => out.push(T::Op('*')),
            "gedeeld" | "delen" | "gedeelte" => out.push(T::Op('/')),
            "macht" => {
                // "tot de derde macht" / "tot de macht drie"
                out.push(T::Op('^'));
            }
            "derde" => out.push(T::Square(3.0)),
            "kwadraat" => out.push(T::Square(2.0)),
            "wortel" => out.push(T::Root),
            "procent" => out.push(T::Pct),
            "en" if matches!(out.last(), Some(T::Num(_))) && i + 1 < w.len() => out.push(T::Op('+')),
            "hoeveel" | "wat" | "is" | "wordt" | "bereken" | "berekend" | "berekenen" | "reken" | "uit" | "eens" | "even" | "de" | "het" | "van" | "in" | "tot" | "met" | "door" | "en" | "dat" | "dan" | "som" | "ook" | "nou" | "nu" | "eigenlijk" | "precies" => {}
            _ => return None,
        }
        i += 1;
    }
    // "derde macht" gives Square(3) and '^'
    let mut k = 0;
    while k + 1 < out.len() {
        if matches!(out[k], T::Square(_)) && out[k + 1] == T::Op('^') {
            out.remove(k + 1);
        }
        k += 1;
    }
    Some(out)
}

struct Sum(Vec<T>, usize);
impl Sum {
    fn peek(&self) -> Option<T> {
        self.0.get(self.1).copied()
    }
    fn next(&mut self) -> Option<T> {
        self.1 += 1;
        self.0.get(self.1 - 1).copied()
    }
    fn atom(&mut self) -> Option<f64> {
        let mut v = match self.next()? {
            T::Num(n) => n,
            T::Op('-') => -self.atom()?,
            T::Root => self.atom()?.sqrt(),
            _ => return None,
        };
        while let Some(T::Square(p)) = self.peek() {
            self.1 += 1;
            v = v.powf(p);
        }
        if self.peek() == Some(T::Op('^')) {
            self.1 += 1;
            v = v.powf(self.atom()?);
        }
        if self.peek() == Some(T::Pct) && matches!(self.0.get(self.1 + 1), Some(T::Num(_) | T::Root)) {
            self.1 += 1; // 20 procent van 150
            v = v / 100.0 * self.atom()?;
        }
        Some(v)
    }
    fn term(&mut self) -> Option<f64> {
        let mut v = self.atom()?;
        while let Some(T::Op(o @ ('*' | '/'))) = self.peek() {
            self.1 += 1;
            let b = self.atom()?;
            v = if o == '*' { v * b } else { v / b };
        }
        Some(v)
    }
    fn all(&mut self) -> Option<f64> {
        let mut v = self.term()?;
        while let Some(t) = self.next() {
            let T::Op(o @ ('+' | '-')) = t else { return None };
            let mut b = self.term()?;
            if self.peek() == Some(T::Pct) {
                self.1 += 1; // 100 plus 15 procent
                b = v * b / 100.0;
            }
            v = if o == '+' { v + b } else { v - b };
        }
        Some(v)
    }
}

/// 1234567.5 -> "1.234.567,5"
pub fn dutch(n: f64, digits: usize) -> String {
    let s = format!("{:.*}", digits, n.abs());
    let (whole, frac) = s.split_once('.').unwrap_or((&s, ""));
    let mut out = String::new();
    for (i, c) in whole.chars().enumerate() {
        if i > 0 && whole.len() > 4 && (whole.len() - i) % 3 == 0 {
            out.push('.');
        }
        out.push(c);
    }
    let frac = frac.trim_end_matches('0');
    if !frac.is_empty() {
        out = out + "," + frac;
    }
    if n < 0.0 && out != "0" { format!("-{out}") } else { out }
}

/// The answer to a sum, or None when it is not one. "keer twee" goes on with the last answer.
pub fn sum(text: &str) -> Option<String> {
    static LAST: Mutex<Option<f64>> = Mutex::new(None);
    let mut t = tokens(text)?;
    if t.len() < 2 || !t.iter().any(|x| matches!(x, T::Num(_))) {
        return None;
    }
    let v = if let [T::Pct, T::Num(a), T::Num(b)] = t[..] {
        let p = a / b * 100.0; // hoeveel procent is 20 van 80
        *LAST.lock().unwrap() = Some(p);
        return Some(format!("Dat is {} procent.", dutch(p, 2)));
    } else {
        if matches!(t[0], T::Op(_)) {
            let l = (*LAST.lock().unwrap())?;
            t.insert(0, T::Num(l));
        }
        Sum(t, 0).all()?
    };
    if v.is_nan() || v.is_infinite() {
        return Some("Dat kan niet, daar komt geen getal uit.".into());
    }
    *LAST.lock().unwrap() = Some(v);
    if v.abs() >= 1e15 {
        let e = v.abs().log10().floor();
        return Some(format!("Dat is ongeveer {} keer 10 tot de macht {e}.", dutch(v / 10f64.powf(e), 2)));
    }
    let round = (v * 1e4).round() / 1e4;
    if (v - round).abs() < 1e-9 * v.abs().max(1.0) {
        Some(format!("Dat is {}.", dutch(v, 4)))
    } else {
        Some(format!("Dat is ongeveer {}.", dutch(v, if v.abs() < 0.01 { 6 } else { 3 })))
    }
}

// ------------------------------------------------------------------------------------------------ questions

#[derive(Debug, PartialEq, Clone)]
pub enum Ask {
    /// open a search in the browser; true = YouTube
    Browse(String, bool),
    /// days from now, place
    Weather(usize, Option<String>),
    /// what, about whom or what
    Fact(&'static str, String),
    About(String),
}

const DROP: [&str; 14] = ["de", "het", "een", "eigenlijk", "precies", "ook", "nou", "nu", "dan", "eens", "even", "mij", "me", "alsjeblieft"];

/// Is this something to look up, and what exactly?
pub fn question(text: &str) -> Option<Ask> {
    let low = text.to_lowercase().replace(['?', '!', '.', ','], " ").replace('-', " ");
    let mut w: Vec<&str> = low.split_whitespace().collect();
    while w.first().is_some_and(|x| matches!(*x, "en" | "kun" | "kan" | "wil" | "je" | "jij" | "weet" | "zeg" | "even" | "eens" | "mij" | "me" | "voor")) && w.len() > 1 {
        w.remove(0);
    }
    let first = *w.first()?;
    let has = |x: &str| w.contains(&x);
    let trim = |v: &[&str]| -> String {
        let mut v = v.to_vec();
        while v.first().is_some_and(|x| DROP.contains(x)) {
            v.remove(0);
        }
        while v.last().is_some_and(|x| DROP.contains(x)) {
            v.pop();
        }
        v.join(" ")
    };
    if matches!(first, "zoek" | "zoeken" | "zoekt" | "google" | "googel" | "opzoeken") {
        let tube = has("youtube");
        let mut r: Vec<&str> = w[1..].iter().filter(|x| !matches!(**x, "internet" | "google" | "youtube" | "web")).copied().collect();
        while r.first().is_some_and(|x| matches!(*x, "op" | "in" | "het" | "naar" | "voor" | "mij" | "me" | "even" | "eens" | "de" | "een" | "iets" | "over")) {
            r.remove(0);
        }
        while r.last().is_some_and(|x| matches!(*x, "op" | "voor" | "mij" | "me")) {
            r.pop();
        }
        return (!r.is_empty()).then(|| Ask::Browse(r.join(" "), tube));
    }
    let it = has("het");
    let weather = has("weerbericht") || has("weersverwachting") || (has("weer") && matches!(first, "wat" | "hoe" | "welk" | "is" | "wordt")) || (it && w.iter().any(|x| matches!(*x, "regent" | "regenen" | "sneeuwt" | "sneeuwen" | "onweren" | "waait"))) || (it && matches!(first, "hoe" | "hoeveel" | "wordt" | "is") && w.iter().any(|x| matches!(*x, "warm" | "koud" | "graden")));
    if weather {
        let day = if has("overmorgen") { 2 } else if has("morgen") { 1 } else { 0 };
        let place = w.iter().rposition(|x| *x == "in").map(|i| w[i + 1..].iter().filter(|x| !matches!(**x, "morgen" | "overmorgen" | "vandaag" | "nu")).copied().collect::<Vec<_>>().join(" ")).filter(|p| !p.is_empty());
        return Some(Ask::Weather(day, place));
    }
    if !matches!(first, "wie" | "wat" | "waar" | "wanneer" | "welke" | "welk" | "hoeveel" | "hoe" | "waarom" | "vertel" | "is" | "hoelang") || w.len() < 3 {
        return None;
    }
    const FACTS: [(&str, &[&str]); 16] = [
        ("hoofdstad", &["hoofdstad"]),
        ("inwoners", &["inwoners", "bevolking", "mensen"]),
        ("oppervlakte", &["oppervlakte", "groot"]),
        ("hoog", &["hoog", "hoogte"]),
        ("lang", &["lang", "lengte"]),
        ("zwaar", &["zwaar", "weegt"]),
        ("president", &["president"]),
        ("premier", &["premier", "minister"]),
        ("burgemeester", &["burgemeester"]),
        ("koning", &["staatshoofd"]),
        ("geboren", &["geboren", "jarig"]),
        ("overleden", &["overleden", "gestorven", "dood"]),
        ("oud", &["oud"]),
        ("munt", &["munt", "munteenheid", "valuta"]),
        ("opgericht", &["opgericht"]),
        ("uitgevonden", &["uitgevonden", "bedacht"]),
    ];
    for (what, keys) in FACTS {
        if w.iter().any(|x| keys.contains(x)) {
            if what == "inwoners" && has("mensen") && !has("wonen") {
                continue;
            }
            let about: Vec<&str> = w.iter().filter(|x| !keys.contains(x) && !matches!(**x, "wie" | "wat" | "waar" | "wanneer" | "welke" | "hoeveel" | "hoe" | "is" | "was" | "zijn" | "heeft" | "hebben" | "wonen" | "er" | "in" | "van" | "voor" | "hoelang" | "werd" | "die" | "dat" | "minister")).copied().collect();
            let about = trim(&about);
            if !about.is_empty() {
                return Some(Ask::Fact(what, about));
            }
        }
    }
    let rest = match (first, w[1]) {
        ("wie" | "wat", "is" | "was" | "zijn" | "waren" | "betekent") => &w[2..],
        ("waar", "ligt" | "liggen") => &w[2..],
        ("vertel", _) => &w[w.iter().position(|x| *x == "over").map(|i| i + 1).unwrap_or(w.len())..],
        _ => &[][..],
    };
    let about = trim(rest);
    if !about.is_empty() && about.split(' ').count() <= 5 {
        return Some(Ask::About(about));
    }
    Some(Ask::Browse(w.join(" "), false))
}

fn encode(s: &str) -> String {
    s.bytes().map(|b| if b.is_ascii_alphanumeric() || b"-_.~".contains(&b) { (b as char).to_string() } else { format!("%{b:02X}") }).collect()
}

/// curl comes with Windows and nearly every Linux, so no network library is needed in the agent.
fn get(url: &str, args: &[(&str, &str)]) -> Result<Value, String> {
    let q: Vec<String> = args.iter().map(|(k, v)| format!("{k}={}", encode(v))).collect();
    let url = if q.is_empty() { url.to_string() } else { format!("{url}?{}", q.join("&")) };
    let curl = std::env::var("SystemRoot").map(|r| format!("{r}\\System32\\curl.exe")).unwrap_or("curl".into());
    for again in [true, false] {
        let o = crate::hakim::quiet(Command::new(&curl).args(["-sS", "--compressed", "--proto", "=https", "--location", "--max-time", "7", "-A", "voice-helper/1.0", "-w", "\n%{http_code}", &url])).stdin(Stdio::null()).output().map_err(|e| e.to_string())?;
        let out = String::from_utf8_lossy(&o.stdout);
        let (body, code) = out.rsplit_once('\n').unwrap_or(("", ""));
        match code {
            "200" => return serde_json::from_str(body).map_err(|_| "Sorry, ik kreeg geen goed antwoord van internet.".into()),
            "404" => return Ok(Value::Null),
            "429" | "503" if again => std::thread::sleep(std::time::Duration::from_secs(4)), // too busy: once more, not faster
            "" | "000" => return Err("Sorry, ik kan het nu niet opzoeken. Is er internet?".into()),
            _ => break,
        }
    }
    Err("De website is even te druk. Vraag het over een minuutje nog eens.".into())
}

/// Year, month, day of a day number since 1970.
fn civil(days: i64) -> (i64, i64, i64) {
    let z = days + 719468;
    let era = z.div_euclid(146097);
    let doe = z.rem_euclid(146097);
    let yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    let doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    let mp = (5 * doy + 2) / 153;
    let m = if mp < 10 { mp + 3 } else { mp - 9 };
    (yoe + era * 400 + (m <= 2) as i64, m, doy - (153 * mp + 2) / 5 + 1)
}
const MONTH: [&str; 12] = ["januari", "februari", "maart", "april", "mei", "juni", "juli", "augustus", "september", "oktober", "november", "december"];

struct Page {
    title: String,
    text: String,
    item: String,
}

fn page(about: &str) -> Result<Option<Page>, String> {
    let name = match about {
        "amerika" | "vs" | "de vs" => "Verenigde Staten",
        "engeland" => "Verenigd Koninkrijk",
        x => x,
    };
    const API: &str = "https://nl.wikipedia.org/w/api.php";
    // a page called that, else what Wikipedia's own search finds
    let v = get(API, &[("action", "opensearch"), ("format", "json"), ("limit", "4"), ("redirects", "resolve"), ("search", name)])?;
    let same = |t: &str| t.to_lowercase().replace('-', " ") == name.to_lowercase();
    let mut titles: Vec<String> = v[1].as_array().map(|a| a.iter().filter_map(|t| t.as_str().map(String::from)).collect()).unwrap_or_default();
    titles.sort_by_key(|t| !same(t));
    let mut looked = !titles.is_empty();
    loop {
        if !looked || titles.is_empty() {
            let v = get(API, &[("action", "query"), ("format", "json"), ("list", "search"), ("srlimit", "2"), ("srprop", ""), ("srsearch", name)])?;
            titles = v["query"]["search"].as_array().map(|a| a.iter().filter_map(|t| t["title"].as_str().map(String::from)).collect()).unwrap_or_default();
            looked = false;
        }
        for t in titles.iter().take(2) {
            let p = get(&format!("https://nl.wikipedia.org/api/rest_v1/page/summary/{}", encode(&t.replace(' ', "_"))), &[])?;
            if p["type"] != "disambiguation" {
                let title = p["title"].as_str().unwrap_or(t);
                return Ok(Some(Page { title: title.split(" (").next().unwrap().to_string(), text: p["extract"].as_str().unwrap_or("").to_string(), item: p["wikibase_item"].as_str().unwrap_or("").to_string() }));
            }
        }
        if !looked {
            return Ok(None);
        }
        looked = false; // only pages that say "X can mean": search
    }
}

/// The first sentence or two, without what is between brackets, short enough to listen to.
fn short(text: &str) -> String {
    let mut out = String::new();
    let mut deep = 0;
    for c in text.chars() {
        match c {
            '(' | '[' => deep += 1,
            ')' | ']' => deep = (deep - 1).max(0),
            c if deep == 0 => out.push(if c.is_whitespace() { ' ' } else { c }),
            _ => {}
        }
    }
    let out = out.split_whitespace().collect::<Vec<_>>().join(" ").replace(" ,", ",").replace(" .", ".");
    let mut end = 0;
    for (i, _) in out.match_indices(". ").chain(out.ends_with('.').then(|| (out.len() - 1, "."))) {
        // not the dot of an abbreviation or an initial
        let word = out[..i].rsplit(' ').next().unwrap_or("");
        if word.chars().count() < 3 || word.contains('.') {
            continue;
        }
        if end > 0 && i > 230 {
            break;
        }
        end = i + 1;
        if end > 110 {
            break;
        }
    }
    if end == 0 || end > 290 {
        let cut: String = out.chars().take(230).collect();
        let at = cut.rfind(", ").or(cut.rfind(' ')).filter(|_| out.chars().count() > 230).unwrap_or(cut.len());
        return format!("{}.", cut[..at].trim_end_matches(['.', ',']));
    }
    out[..end].to_string()
}

/// The current value of a Wikidata property.
fn claim(item: &str, prop: &str) -> Result<Option<Value>, String> {
    let v = get("https://www.wikidata.org/w/api.php", &[("action", "wbgetclaims"), ("format", "json"), ("entity", item), ("property", prop)])?;
    let mut c: Vec<&Value> = v["claims"][prop].as_array().map(|a| a.iter().filter(|c| c["rank"] != "deprecated" && c["mainsnak"]["snaktype"] == "value").collect()).unwrap_or_default();
    let day = |c: &Value, q: &str| c["qualifiers"][q][0]["datavalue"]["value"]["time"].as_str().unwrap_or("").to_string();
    // the preferred one, then one that has not ended, then the newest
    c.sort_by_key(|c| (c["rank"] == "preferred", c["qualifiers"]["P582"].is_null(), day(c, "P585").max(day(c, "P580"))));
    Ok(c.last().map(|c| c["mainsnak"]["datavalue"]["value"].clone()))
}
fn label(id: &str) -> Result<String, String> {
    let v = get("https://www.wikidata.org/w/api.php", &[("action", "wbgetentities"), ("format", "json"), ("ids", id), ("props", "labels"), ("languages", "nl|en|mul")])?;
    let l = &v["entities"][id]["labels"];
    ["nl", "mul", "en"].iter().find_map(|k| l[*k]["value"].as_str()).map(String::from).ok_or("Sorry, dat weet ik niet.".into())
}
fn amount(v: &Value) -> Result<(f64, String), String> {
    let n = v["amount"].as_str().and_then(|a| a.trim_start_matches('+').parse().ok()).ok_or("Sorry, dat weet ik niet.")?;
    let unit = v["unit"].as_str().unwrap_or("1").rsplit('/').next().unwrap_or("").to_string();
    Ok((n, match unit.as_str() {
        "1" => String::new(),
        "Q11573" => "meter".into(),
        "Q828224" => "kilometer".into(),
        "Q174728" => "centimeter".into(),
        "Q712226" => "vierkante kilometer".into(),
        "Q25343" => "vierkante meter".into(),
        "Q11570" => "kilo".into(),
        u => label(u)?,
    }))
}
/// (year, month, day), month and day 0 when unknown
fn date(v: &Value) -> Option<(i64, i64, i64)> {
    let t = v["time"].as_str()?;
    let sign = if t.starts_with('-') { -1 } else { 1 };
    let p: Vec<i64> = t[1..].split(['-', 'T']).take(3).filter_map(|x| x.parse().ok()).collect();
    let exact = v["precision"].as_i64().unwrap_or(0);
    if p.len() < 3 || exact < 9 {
        return None;
    }
    Some((sign * p[0], if exact >= 10 { p[1] } else { 0 }, if exact >= 11 { p[2] } else { 0 }))
}
fn say_date((y, m, d): (i64, i64, i64)) -> String {
    let y = if y < 0 { format!("{} voor Christus", -y) } else { y.to_string() };
    match (m, d) {
        (0, _) => format!("in {y}"),
        (m, 0) => format!("in {} {y}", MONTH[m as usize - 1]),
        (m, d) => format!("op {d} {} {y}", MONTH[m as usize - 1]),
    }
}
fn years(a: (i64, i64, i64), b: (i64, i64, i64)) -> i64 {
    b.0 - a.0 - ((b.1, b.2) < (a.1, a.2)) as i64
}

fn fact(what: &str, p: &Page, now: i64) -> Result<Option<String>, String> {
    let t = &["De", "Het"].iter().map(|a| format!("{a} {}", p.title)).find(|x| p.text.starts_with(x.as_str())).unwrap_or(p.title.clone());
    if p.item.is_empty() {
        return Ok(None);
    }
    let get1 = |props: &[&str]| -> Result<Option<Value>, String> {
        for x in props {
            if let Some(v) = claim(&p.item, x)? {
                return Ok(Some(v));
            }
        }
        Ok(None)
    };
    let measure = |props: &[&str], how: &str| -> Result<Option<String>, String> {
        let Some(v) = get1(props)? else { return Ok(None) };
        let (n, u) = amount(&v)?;
        Ok(Some(format!("{t} is {} {u} {how}.", dutch(n, 2))))
    };
    let named = |props: &[&str], how: &str| -> Result<Option<String>, String> {
        let Some(id) = get1(props)?.and_then(|v| v["id"].as_str().map(String::from)) else { return Ok(None) };
        let of = if how.starts_with("{t}") { t.clone() } else { t.replacen("De ", "de ", 1).replacen("Het ", "het ", 1) };
        Ok(Some(how.replace("{v}", &label(&id)?).replace("{t}", &of)))
    };
    let dated = |prop: &str, how: &str| -> Result<Option<String>, String> { Ok(claim(&p.item, prop)?.as_ref().and_then(date).map(|d| format!("{t} is {how} {}.", say_date(d)))) };
    match what {
        "hoofdstad" => named(&["P36"], "De hoofdstad van {t} is {v}."),
        "munt" => named(&["P38"], "De munt van {t} is de {v}."),
        "president" => named(&["P35"], "De president van {t} is {v}."),
        "koning" => named(&["P35"], "Het staatshoofd van {t} is {v}."),
        "premier" => named(&["P6"], "De premier van {t} is {v}."),
        "burgemeester" => named(&["P6"], "De burgemeester van {t} is {v}."),
        "uitgevonden" => named(&["P61", "P50"], "{t}: bedacht door {v}."),
        "inwoners" => Ok(get1(&["P1082"])?.map(|v| amount(&v)).transpose()?.map(|(n, _)| format!("{t} heeft {} inwoners.", dutch(n, 0)))),
        "oppervlakte" => measure(&["P2046"], "groot"),
        "hoog" => measure(&["P2048", "P2044"], "hoog"),
        "lang" => measure(&["P2043", "P2048"], "lang"),
        "zwaar" => measure(&["P2067"], "zwaar"),
        "geboren" => dated("P569", "geboren"),
        "overleden" => dated("P570", "overleden"),
        "opgericht" => dated("P571", "opgericht"),
        "oud" => {
            let Some(b) = claim(&p.item, "P569")?.as_ref().and_then(date) else { return Ok(claim(&p.item, "P571")?.as_ref().and_then(date).map(|d| format!("{t} is ongeveer {} jaar oud.", civil(now.div_euclid(86400)).0 - d.0))) };
            Ok(Some(match claim(&p.item, "P570")?.as_ref().and_then(date) {
                Some(d) => format!("{t} is overleden {} en werd {} jaar.", say_date(d), years(b, d)),
                None => format!("{t} is {} jaar.", years(b, civil(now.div_euclid(86400)))),
            }))
        }
        _ => Ok(None),
    }
}

fn weather(day: usize, place: Option<String>) -> Result<String, String> {
    // the town of the weather widget is the user's own
    let home = || std::fs::read(crate::ext::dir().join("weather").join("settings.json")).ok().and_then(|b| serde_json::from_slice::<Value>(&b).ok()).and_then(|v| v["city"].as_str().map(String::from)).filter(|c| !c.is_empty());
    let Some(place) = place.or_else(home) else { return Err("Van welke plaats? Zeg bijvoorbeeld: wat voor weer is het in Utrecht.".into()) };
    let g = get("https://geocoding-api.open-meteo.com/v1/search", &[("name", &place), ("count", "1"), ("language", "nl")])?;
    let g = &g["results"][0];
    let (Some(la), Some(lo)) = (g["latitude"].as_f64(), g["longitude"].as_f64()) else { return Err(format!("Sorry, de plaats {place} ken ik niet.")) };
    let v = get("https://api.open-meteo.com/v1/forecast", &[("latitude", &la.to_string()), ("longitude", &lo.to_string()), ("current", "temperature_2m,weather_code"), ("daily", "weather_code,temperature_2m_max,temperature_2m_min,precipitation_probability_max"), ("timezone", "auto"), ("forecast_days", "3")])?;
    let name = g["name"].as_str().unwrap_or(&place);
    let sky = |c: &Value| match c.as_i64().unwrap_or(-1) {
        0 => "helder", 1 | 2 => "half bewolkt", 3 => "bewolkt", 45 | 48 => "mistig", 51..=57 => "motregen", 61..=67 | 80..=82 => "regen", 71..=77 | 85 | 86 => "sneeuw", 95..=99 => "onweer", _ => "wisselend",
    };
    let d = &v["daily"];
    let deg = |v: &Value| dutch(v.as_f64().unwrap_or(0.0).round(), 0);
    let rain = d["precipitation_probability_max"][day].as_i64().map(|r| format!(" De kans op regen is {r} procent.")).unwrap_or_default();
    Ok(if day == 0 {
        format!("In {name} is het nu {} graden, {}. Vandaag wordt het {} graden.{rain}", deg(&v["current"]["temperature_2m"]), sky(&v["current"]["weather_code"]), deg(&d["temperature_2m_max"][0]))
    } else {
        format!("{} wordt het in {name} {} tot {} graden, {}.{rain}", if day == 1 { "Morgen" } else { "Overmorgen" }, deg(&d["temperature_2m_min"][day]), deg(&d["temperature_2m_max"][day]), sky(&d["weather_code"][day]))
    })
}

/// Answers a question; `open` opens a page in the user's browser.
pub fn answer(q: &Ask, now: i64, open: impl Fn(&str) -> Result<(), String>) -> Result<String, String> {
    let browse = |t: &str| open(&format!("https://www.google.com/search?q={}", encode(t)));
    match q {
        Ask::Browse(t, tube) => {
            if *tube {
                open(&format!("https://www.youtube.com/results?search_query={}", encode(t)))?;
            } else {
                browse(t)?;
            }
            Ok(format!("Ik heb het opgezocht op je pc: {t}."))
        }
        Ask::Weather(d, p) => weather(*d, p.clone()),
        Ask::Fact(what, about) => {
            if let Some(p) = page(about)? {
                if let Some(a) = fact(what, &p, now)? {
                    return Ok(a);
                }
            }
            let t = match *what {
                "uitgevonden" => format!("wie heeft {about} uitgevonden"),
                "geboren" | "overleden" | "opgericht" => format!("wanneer {about} {what}"),
                _ => format!("{what} {about}"),
            };
            browse(&t)?;
            Ok(format!("Dat weet ik niet zeker. Ik heb het opgezocht op je pc: {t}."))
        }
        Ask::About(about) => match page(about)?.filter(|p| !p.text.trim().is_empty()) {
            Some(p) => Ok(short(&p.text)),
            None => {
                browse(about)?;
                Ok(format!("Daar vond ik geen kort antwoord op. Ik heb het opgezocht op je pc: {about}."))
            }
        },
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn sums() {
        for (t, a) in [
            ("hoeveel is vijfentwintig keer vier", "100"), ("hoeveel is vijf en twintig keer vier", "100"), ("wat is honderdtwintig gedeeld door acht", "15"),
            ("hoeveel is twintig procent van honderdvijftig", "30"), ("wat is de wortel van honderd de vierenveertig", "12"), ("drie komma vijf plus zeven", "10,5"),
            ("berekend duizend min driehonderd vijfenzestig", "635"), ("twaalf in het kwadraat", "144"), ("twee tot de macht tien", "1024"), ("twee tot de derde macht", "8"),
            ("wat is zeven maal acht plus drie", "59"), ("drie plus zeven maal acht", "59"), ("honderd plus vijftien procent", "115"), ("tien min twintig", "-10"),
            ("twee miljoen gedeeld door vier", "500.000"), ("drie en een half keer twee", "7"), ("12 * 12", "144"), ("1,5 + 2", "3,5"), ("nul komma nul vijf keer honderd", "5"),
            ("vijf en drie", "8"), ("tweeduizend zesentwintig min negentienhonderd", "126"),
        ] {
            assert_eq!(sum(t).as_deref(), Some(format!("Dat is {a}.").as_str()), "{t}");
        }
        assert_eq!(sum("tien gedeeld door drie").as_deref(), Some("Dat is ongeveer 3,333."));
        assert_eq!(sum("hoeveel procent is twintig van tachtig").as_deref(), Some("Dat is 25 procent."));
        assert!(sum("vijf gedeeld door nul").unwrap().starts_with("Dat kan niet"));
        for t in ["volume op dertig", "open portal twee", "wat is een zwart gat", "zet het geluid harder", "forza horizon zes", "", "hoeveel inwoners heeft nederland", "dertig procent"] {
            assert_eq!(sum(t), None, "{t}");
        }
    }
    #[test]
    fn questions() {
        let f = |w, a: &str| Some(Ask::Fact(w, a.into()));
        let ab = |a: &str| Some(Ask::About(a.into()));
        for (t, a) in [
            ("wat is de hoofdstad van frankrijk", f("hoofdstad", "frankrijk")), ("hoe hoog is de eiffeltoren", f("hoog", "eiffeltoren")), ("hoeveel inwoners heeft nederland", f("inwoners", "nederland")),
            ("hoeveel mensen wonen er in utrecht", f("inwoners", "utrecht")), ("hoe oud is koning willem alexander", f("oud", "koning willem alexander")), ("wanneer is albert einstein geboren", f("geboren", "albert einstein")),
            ("wie is de president van amerika", f("president", "amerika")), ("wie is max verstappen", ab("max verstappen")), ("wat is een zwart gat", ab("zwart gat")), ("vertel eens iets over de maan", ab("maan")),
            ("wat voor weer wordt het morgen", Some(Ask::Weather(1, None))), ("hoe warm is het in amsterdam", Some(Ask::Weather(0, Some("amsterdam".into())))), ("regent het morgen", Some(Ask::Weather(1, None))),
            ("zoek op internet naar goedkope laptops", Some(Ask::Browse("goedkope laptops".into(), false))), ("zoek pannenkoeken recept op", Some(Ask::Browse("pannenkoeken recept".into(), false))),
            ("zoek op youtube naar grappige katten", Some(Ask::Browse("grappige katten".into(), true))), ("waarom is de lucht blauw", Some(Ask::Browse("waarom is de lucht blauw".into(), false))),
            ("volgende nummer", None), ("open steam", None), ("zet het geluid harder", None), ("webcam aan", None), ("volume op dertig", None),
        ] {
            assert_eq!(question(t), a, "{t}");
        }
    }
    #[test]
    fn texts() {
        assert_eq!(short("De Eiffeltoren (Frans: la tour (x) Eiffel) is een monument in Parijs. Hij is 330 m. hoog."), "De Eiffeltoren is een monument in Parijs. Hij is 330 m. hoog.");
        assert_eq!(civil(20809), (2026, 12, 22));
        assert_eq!(years((1967, 4, 27), (2026, 4, 26)), 58);
        assert_eq!(dutch(17_900_000.0, 0), "17.900.000");
        assert_eq!(encode("a b&c=é"), "a%20b%26c%3D%C3%A9");
    }
}
