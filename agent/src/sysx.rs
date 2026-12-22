//! Small PC helpers for the tablet: run a command and report the outcome, a clipboard history, and switching
//! the default sound output (speakers / headphones / monitor ...).
use serde_json::{Map, Value};
use std::sync::Mutex;

static CLIP: Mutex<Vec<String>> = Mutex::new(Vec::new());
/// (id, name) of every active output device, and which one is the default.
static AOUT: Mutex<(Vec<(String, String)>, usize)> = Mutex::new((Vec::new(), 0));
/// Counter and one-line text of the last command that ran, so the tablet can show it once.
static CMD: Mutex<(u64, String)> = Mutex::new((0, String::new()));

const MAX_CLIP: usize = 20;

pub fn start() {
    #[cfg(windows)]
    {
        std::thread::spawn(win::clipboard_loop);
        std::thread::spawn(win::output_loop);
    }
}

pub fn values(m: &mut Map<String, Value>) {
    let clip = CLIP.lock().unwrap();
    m.insert("clip.n".into(), clip.len().into());
    for (i, c) in clip.iter().enumerate() {
        m.insert(format!("clip.{i}"), c.clone().into());
    }
    drop(clip);
    let a = AOUT.lock().unwrap();
    m.insert("aout.n".into(), a.0.len().into());
    m.insert("aout.def".into(), a.1.into());
    for (i, (_, name)) in a.0.iter().enumerate() {
        m.insert(format!("aout.{i}"), name.clone().into());
    }
    drop(a);
    let c = CMD.lock().unwrap();
    m.insert("hakim".into(), crate::hakim::state().into());
    m.insert("share".into(), (crate::share::wanted() as u8).into());
    m.insert("cmd.seq".into(), c.0.into());
    m.insert("cmd.msg".into(), c.1.clone().into());
}

/// Actions of these widgets are allowed whenever the profile contains the widget (the index is a value).
pub fn is_widget_action(a: &str) -> bool {
    matches!(a, "clip.copy" | "clip.clear" | "aout.set")
}
pub fn widget_for(a: &str) -> &'static str {
    if a.starts_with("clip.") { "clipboard" } else { "audioout" }
}

/// Returns None when the action is not one of ours.
pub fn handle(action: &str, value: Option<f64>) -> Option<Result<(), String>> {
    let idx = value.map(|v| v.max(0.0) as usize);
    match action {
        "clip.clear" => {
            CLIP.lock().unwrap().clear();
            Some(Ok(()))
        }
        "clip.copy" => {
            let text = idx.and_then(|i| CLIP.lock().unwrap().get(i).cloned());
            Some(match text {
                Some(t) => set_clipboard(&t),
                None => Ok(()),
            })
        }
        "aout.set" => Some(idx.map(set_output).unwrap_or(Ok(()))),
        "aout.next" => {
            let n = AOUT.lock().unwrap();
            let next = if n.0.is_empty() { 0 } else { (n.1 + 1) % n.0.len() };
            drop(n);
            Some(set_output(next))
        }
        "share.open" => Some(open_share()),
        "webcam.toggle" => Some(crate::webcam::toggle()),
        a if a.starts_with("cmd:") => Some(run_command(&a[4..], false)),
        a if a.starts_with("ps:") => Some(run_command(&a[3..], true)),
        _ => None,
    }
}

/// Opens the tablet picture in its own app window (Edge ships with Windows) that Discord can share.
fn open_share() -> Result<(), String> {
    let url = format!("http://127.0.0.1:{}/tablet", std::env::var("TABDECK_STUDIO_PORT").unwrap_or("8788".into()));
    crate::share::touch();
    #[cfg(windows)]
    {
        use std::os::windows::process::CommandExt;
        let r = std::process::Command::new("cmd").args(["/C", "start", "", "msedge", &format!("--app={url}"), "--window-size=1280,800"]).creation_flags(0x0800_0000).spawn();
        if r.is_err() {
            return crate::input::run(&url);
        }
        Ok(())
    }
    #[cfg(not(windows))]
    {
        crate::input::run(&url)
    }
}

fn set_output(i: usize) -> Result<(), String> {
    let id = AOUT.lock().unwrap().0.get(i).map(|d| d.0.clone());
    match id {
        #[cfg(windows)]
        Some(id) => {
            win::set_default_output(&id)?;
            AOUT.lock().unwrap().1 = i;
            Ok(())
        }
        _ => Ok(()),
    }
}

fn set_clipboard(text: &str) -> Result<(), String> {
    #[cfg(windows)]
    {
        win::set_clipboard(text)
    }
    #[cfg(not(windows))]
    {
        let _ = text;
        Err("klembord is alleen voor Windows".into())
    }
}

pub fn finish(msg: String) {
    let one: String = msg.chars().map(|c| if c.is_control() { ' ' } else { c }).collect();
    let mut one = one.trim().to_string();
    if one.chars().count() > 110 {
        one = one.chars().take(110).collect::<String>() + "...";
    }
    let mut c = CMD.lock().unwrap();
    c.0 += 1;
    c.1 = one;
}

/// Runs a command in the background (no window) and reports "ok" or the error with the last line of output.
fn run_command(text: &str, powershell: bool) -> Result<(), String> {
    use std::process::{Command, Stdio};
    let text = text.trim().to_string();
    if text.is_empty() {
        return Err("leeg commando".into());
    }
    std::thread::spawn(move || {
        let mut c = if powershell {
            let mut c = Command::new(if cfg!(windows) { "powershell" } else { "pwsh" });
            c.args(["-NoProfile", "-NonInteractive", "-ExecutionPolicy", "Bypass", "-Command", &text]);
            c
        } else {
            #[cfg(windows)]
            let mut c = Command::new("cmd");
            #[cfg(windows)]
            c.args(["/C", &text]);
            #[cfg(not(windows))]
            let mut c = Command::new("sh");
            #[cfg(not(windows))]
            c.args(["-c", &text]);
            c
        };
        c.stdin(Stdio::null()).stdout(Stdio::piped()).stderr(Stdio::piped());
        #[cfg(windows)]
        {
            use std::os::windows::process::CommandExt;
            c.creation_flags(0x0800_0000); // CREATE_NO_WINDOW
        }
        let child = match c.spawn() {
            Ok(ch) => ch,
            Err(e) => return finish(format!("Fout: {e}")),
        };
        let pid = child.id();
        let (tx, rx) = std::sync::mpsc::channel();
        std::thread::spawn(move || {
            let _ = tx.send(child.wait_with_output());
        });
        match rx.recv_timeout(std::time::Duration::from_secs(25)) {
            Ok(Ok(out)) => {
                let mut all = String::from_utf8_lossy(&out.stdout).to_string();
                all.push('\n');
                all.push_str(&String::from_utf8_lossy(&out.stderr));
                let last = all.lines().map(str::trim).filter(|l| !l.is_empty()).last().unwrap_or("").to_string();
                if out.status.success() {
                    finish(if last.is_empty() { "Klaar".into() } else { format!("Klaar: {last}") });
                } else {
                    finish(format!("Fout (code {}): {last}", out.status.code().unwrap_or(-1)));
                }
            }
            Ok(Err(e)) => finish(format!("Fout: {e}")),
            Err(_) => {
                let _ = Command::new("taskkill").args(["/F", "/T", "/PID", &pid.to_string()]).output();
                finish("Gestopt: duurde langer dan 25 seconden".into());
            }
        }
    });
    Ok(())
}

#[cfg(windows)]
#[allow(non_snake_case)]
mod win {
    use super::*;
    use std::ffi::c_void;
    use windows::core::{interface, IUnknown, IUnknown_Vtbl, GUID, HRESULT, PCWSTR};
    use windows::Win32::Foundation::{HANDLE, HGLOBAL, HWND};
    use windows::Win32::Media::Audio::*;
        use windows::Win32::System::Com::{CoCreateInstance, CoInitializeEx, CoTaskMemFree, CLSCTX_ALL, COINIT_MULTITHREADED, STGM_READ};
    use windows::Win32::System::DataExchange::*;
    use windows::Win32::System::Memory::{GlobalAlloc, GlobalLock, GlobalUnlock, GMEM_MOVEABLE};
    use windows::Win32::UI::Shell::PropertiesSystem::PROPERTYKEY;

    const CF_UNICODETEXT: u32 = 13;

    #[interface("f8679f50-850a-41cf-9c72-430f290290c8")]
    unsafe trait IPolicyConfig: IUnknown {
        fn GetMixFormat(&self, a: PCWSTR, b: *mut c_void) -> HRESULT;
        fn GetDeviceFormat(&self, a: PCWSTR, b: i32, c: *mut c_void) -> HRESULT;
        fn ResetDeviceFormat(&self, a: PCWSTR) -> HRESULT;
        fn SetDeviceFormat(&self, a: PCWSTR, b: *mut c_void, c: *mut c_void) -> HRESULT;
        fn GetProcessingPeriod(&self, a: PCWSTR, b: i32, c: *mut i64, d: *mut i64) -> HRESULT;
        fn SetProcessingPeriod(&self, a: PCWSTR, b: *mut i64) -> HRESULT;
        fn GetShareMode(&self, a: PCWSTR, b: *mut c_void) -> HRESULT;
        fn SetShareMode(&self, a: PCWSTR, b: *mut c_void) -> HRESULT;
        fn GetPropertyValue(&self, a: PCWSTR, b: i32, c: *const c_void, d: *mut c_void) -> HRESULT;
        fn SetPropertyValue(&self, a: PCWSTR, b: i32, c: *const c_void, d: *mut c_void) -> HRESULT;
        fn SetDefaultEndpoint(&self, a: PCWSTR, role: i32) -> HRESULT;
        fn SetEndpointVisibility(&self, a: PCWSTR, b: i32) -> HRESULT;
    }

    // ---------- sound output ----------
    const PKEY_FRIENDLY: PROPERTYKEY = PROPERTYKEY { fmtid: GUID::from_u128(0xa45c254e_df1c_4efd_8020_67d146a850e0), pid: 14 };

    fn enumerator() -> Result<IMMDeviceEnumerator, String> {
        unsafe {
            let _ = CoInitializeEx(None, COINIT_MULTITHREADED);
            CoCreateInstance(&MMDeviceEnumerator, None, CLSCTX_ALL).map_err(|e| e.to_string())
        }
    }

    fn list_outputs() -> Result<(Vec<(String, String)>, usize), String> {
        unsafe {
            let e = enumerator()?;
            let coll = e.EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE).map_err(|e| e.to_string())?;
            let def_id = e
                .GetDefaultAudioEndpoint(eRender, eConsole)
                .ok()
                .and_then(|d| d.GetId().ok())
                .map(|p| {
                    let s = p.to_string().unwrap_or_default();
                    CoTaskMemFree(Some(p.0 as *const c_void));
                    s
                })
                .unwrap_or_default();
            let mut out = Vec::new();
            let mut def = 0;
            for i in 0..coll.GetCount().map_err(|e| e.to_string())? {
                let d = coll.Item(i).map_err(|e| e.to_string())?;
                let id = d.GetId().map_err(|e| e.to_string())?;
                let ids = id.to_string().unwrap_or_default();
                CoTaskMemFree(Some(id.0 as *const c_void));
                let mut name = String::new();
                if let Ok(store) = d.OpenPropertyStore(STGM_READ) {
                    if let Ok(pv) = store.GetValue(&PKEY_FRIENDLY) {
                        name = pv.to_string();
                    }
                }
                if ids == def_id {
                    def = out.len();
                }
                out.push((ids, name));
            }
            Ok((out, def))
        }
    }

    pub fn output_loop() {
        loop {
            if let Ok(l) = list_outputs() {
                *AOUT.lock().unwrap() = l;
            }
            std::thread::sleep(std::time::Duration::from_secs(2));
        }
    }

    pub fn set_default_output(id: &str) -> Result<(), String> {
        unsafe {
            let _ = CoInitializeEx(None, COINIT_MULTITHREADED);
            let pc: IPolicyConfig =
                CoCreateInstance(&GUID::from_u128(0x870af99c_171d_4f9e_af0d_e63df40c2bc9), None, CLSCTX_ALL).map_err(|e| e.to_string())?;
            let wide: Vec<u16> = id.encode_utf16().chain(std::iter::once(0)).collect();
            for role in [0, 1, 2] {
                let hr = pc.SetDefaultEndpoint(PCWSTR(wide.as_ptr()), role);
                if hr.is_err() {
                    return Err(format!("geluidsuitgang wisselen mislukt ({hr:?})"));
                }
            }
            Ok(())
        }
    }

    // ---------- clipboard ----------
    fn read_clipboard() -> Option<String> {
        unsafe {
            for _ in 0..5 {
                if OpenClipboard(HWND::default()).is_ok() {
                    let mut text = None;
                    let secret = RegisterClipboardFormatW(windows::core::w!("ExcludeClipboardContentFromMonitorProcessing"));
                    if IsClipboardFormatAvailable(CF_UNICODETEXT).is_ok() && IsClipboardFormatAvailable(secret).is_err() {
                        if let Ok(h) = GetClipboardData(CF_UNICODETEXT) {
                            let g = HGLOBAL(h.0);
                            let p = GlobalLock(g) as *const u16;
                            if !p.is_null() {
                                let mut n = 0;
                                while *p.add(n) != 0 && n < 4000 {
                                    n += 1;
                                }
                                text = Some(String::from_utf16_lossy(std::slice::from_raw_parts(p, n)));
                                let _ = GlobalUnlock(g);
                            }
                        }
                    }
                    let _ = CloseClipboard();
                    return text;
                }
                std::thread::sleep(std::time::Duration::from_millis(40));
            }
            None
        }
    }

    pub fn set_clipboard(text: &str) -> Result<(), String> {
        unsafe {
            let wide: Vec<u16> = text.encode_utf16().chain(std::iter::once(0)).collect();
            let mem = GlobalAlloc(GMEM_MOVEABLE, wide.len() * 2).map_err(|e| e.to_string())?;
            let p = GlobalLock(mem) as *mut u16;
            if p.is_null() {
                return Err("geheugen vergrendelen mislukt".into());
            }
            std::ptr::copy_nonoverlapping(wide.as_ptr(), p, wide.len());
            let _ = GlobalUnlock(mem);
            for _ in 0..5 {
                if OpenClipboard(HWND::default()).is_ok() {
                    let _ = EmptyClipboard();
                    let r = SetClipboardData(CF_UNICODETEXT, HANDLE(mem.0));
                    let _ = CloseClipboard();
                    return r.map(|_| ()).map_err(|e| e.to_string());
                }
                std::thread::sleep(std::time::Duration::from_millis(40));
            }
            Err("klembord is bezet".into())
        }
    }

    pub fn clipboard_loop() {
        let mut last = unsafe { GetClipboardSequenceNumber() };
        // start with whatever is on the clipboard now
        if let Some(t) = read_clipboard() {
            push(t);
        }
        loop {
            std::thread::sleep(std::time::Duration::from_millis(400));
            let now = unsafe { GetClipboardSequenceNumber() };
            if now != last {
                last = now;
                if let Some(t) = read_clipboard() {
                    push(t);
                }
            }
        }
    }

    fn push(t: String) {
        if t.trim().is_empty() {
            return;
        }
        let mut c = CLIP.lock().unwrap();
        c.retain(|x| x != &t);
        c.insert(0, t);
        c.truncate(MAX_CLIP);
    }
}
