#[derive(Clone, PartialEq, Debug)]
pub struct App {
    pub name: String,
    pub volume: u32,
}

#[cfg(windows)]
mod imp {
    use super::App;
    use windows::core::{Interface, PWSTR};
    use windows::Win32::Foundation::CloseHandle;
    use windows::Win32::Media::Audio::Endpoints::{IAudioEndpointVolume, IAudioMeterInformation};
    use windows::Win32::Media::Audio::*;
    use windows::Win32::System::Com::{CoCreateInstance, CoInitializeEx, CLSCTX_ALL, COINIT_MULTITHREADED};
    use windows::Win32::System::Threading::{
        OpenProcess, QueryFullProcessImageNameW, PROCESS_NAME_WIN32, PROCESS_QUERY_LIMITED_INFORMATION,
    };

    fn s(e: windows::core::Error) -> String {
        e.to_string()
    }
    // Devices are looked up per call, so a change of default device is followed.
    fn device(flow: EDataFlow) -> Result<IMMDevice, String> {
        unsafe {
            let _ = CoInitializeEx(None, COINIT_MULTITHREADED);
            let e: IMMDeviceEnumerator = CoCreateInstance(&MMDeviceEnumerator, None, CLSCTX_ALL).map_err(s)?;
            e.GetDefaultAudioEndpoint(flow, eConsole).map_err(s)
        }
    }
    fn endpoint(mic: bool) -> Result<IAudioEndpointVolume, String> {
        let d = device(if mic { eCapture } else { eRender })?;
        unsafe { d.Activate(CLSCTX_ALL, None).map_err(s) }
    }
    pub fn get(mic: bool) -> Result<(u32, bool), String> {
        let v = endpoint(mic)?;
        unsafe {
            let level = v.GetMasterVolumeLevelScalar().map_err(s)?;
            Ok(((level * 100.0).round() as u32, v.GetMute().map_err(s)?.as_bool()))
        }
    }
    pub fn set(mic: bool, percent: u32) -> Result<(), String> {
        let v = endpoint(mic)?;
        unsafe { v.SetMasterVolumeLevelScalar(percent.min(100) as f32 / 100.0, std::ptr::null()).map_err(s) }
    }
    pub fn toggle_mute(mic: bool) -> Result<(), String> {
        let v = endpoint(mic)?;
        unsafe {
            let m = v.GetMute().map_err(s)?.as_bool();
            if mic {
                // Programs like Discord may listen to another microphone than the default one, so every active
                // microphone gets the same mute state.
                let _ = device(eCapture);
                if let Ok(e) = CoCreateInstance::<_, IMMDeviceEnumerator>(&MMDeviceEnumerator, None, CLSCTX_ALL) {
                    if let Ok(list) = e.EnumAudioEndpoints(eCapture, DEVICE_STATE_ACTIVE) {
                        for i in 0..list.GetCount().unwrap_or(0) {
                            if let Ok(ev) = list.Item(i).and_then(|d| d.Activate::<IAudioEndpointVolume>(CLSCTX_ALL, None)) {
                                let _ = ev.SetMute(!m, std::ptr::null());
                            }
                        }
                    }
                }
            }
            v.SetMute(!m, std::ptr::null()).map_err(s)
        }
    }

    fn process_name(pid: u32) -> Option<String> {
        unsafe {
            let h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, false, pid).ok()?;
            let mut buf = [0u16; 520];
            let mut len = buf.len() as u32;
            let r = QueryFullProcessImageNameW(h, PROCESS_NAME_WIN32, PWSTR(buf.as_mut_ptr()), &mut len);
            let _ = CloseHandle(h);
            r.ok()?;
            let path = String::from_utf16_lossy(&buf[..len as usize]);
            Some(std::path::Path::new(&path).file_stem()?.to_string_lossy().into_owned())
        }
    }
    fn sessions() -> Result<Vec<(String, ISimpleAudioVolume)>, String> {
        Ok(sessions_ex()?.into_iter().map(|(n, v, _)| (n, v)).collect())
    }
    /// Every audio session with its name, volume control and whether it is playing right now.
    fn sessions_ex() -> Result<Vec<(String, ISimpleAudioVolume, bool)>, String> {
        let d = device(eRender)?;
        let mut out = vec![];
        unsafe {
            let m: IAudioSessionManager2 = d.Activate(CLSCTX_ALL, None).map_err(s)?;
            let list = m.GetSessionEnumerator().map_err(s)?;
            for i in 0..list.GetCount().map_err(s)? {
                let Ok(c) = list.GetSession(i) else { continue };
                let Ok(c2) = c.cast::<IAudioSessionControl2>() else { continue };
                let pid = c2.GetProcessId().unwrap_or(0);
                if pid == 0 || c2.GetState().map(|x| x == AudioSessionStateExpired).unwrap_or(true) {
                    continue;
                }
                let (Some(name), Ok(v)) = (process_name(pid), c.cast::<ISimpleAudioVolume>()) else { continue };
                let active = c2.GetState().map(|x| x == AudioSessionStateActive).unwrap_or(false);
                out.push((name, v, active));
            }
        }
        Ok(out)
    }
    /// Programs that run quietly in the background and should never take a slider.
    const BACKGROUND: &[&str] = &["msedgewebview2", "ovrserver_x64", "ovrservice", "claude", "steamwebhelper", "searchhost", "widgets", "runtimebroker", "audiodg", "svchost", "systemsettings", "textinputhost", "shellexperiencehost", "startmenuexperiencehost", "nvcontainer", "discordsystemhelper"];
    static LAST_ACTIVE: std::sync::Mutex<Option<std::collections::HashMap<String, std::time::Instant>>> = std::sync::Mutex::new(None);

    /// Programs that are making sound now (or did in the last 90 seconds), without the background programs and
    /// without the ones the user chose to ignore in Studio.
    pub fn apps(ignore: &[String]) -> Result<Vec<App>, String> {
        let mut out: Vec<App> = vec![];
        let now = std::time::Instant::now();
        let mut guard = LAST_ACTIVE.lock().unwrap();
        let seen = guard.get_or_insert_with(Default::default);
        for (name, v, active) in sessions_ex()? {
            let key = name.to_lowercase();
            if BACKGROUND.contains(&key.as_str()) || ignore.iter().any(|i| *i == key) {
                continue;
            }
            if active {
                seen.insert(key.clone(), now);
            }
            if !seen.get(&key).is_some_and(|t| now.duration_since(*t).as_secs() < 90) {
                continue;
            }
            if out.iter().any(|a| a.name == name) {
                continue;
            }
            let level = unsafe { v.GetMasterVolume().map_err(s)? };
            out.push(App { name, volume: (level * 100.0).round() as u32 });
        }
        Ok(out)
    }
    // A capture endpoint's meter freezes at its last value while nothing is recording.
    fn mic_in_use() -> bool {
        let Ok(d) = device(eCapture) else { return false };
        unsafe {
            let Ok(m) = d.Activate::<IAudioSessionManager2>(CLSCTX_ALL, None) else { return false };
            let Ok(list) = m.GetSessionEnumerator() else { return false };
            (0..list.GetCount().unwrap_or(0))
                .any(|i| list.GetSession(i).and_then(|c| c.GetState()).map(|x| x == AudioSessionStateActive).unwrap_or(false))
        }
    }

    /// Peak meters for master, microphone and each program. Rebuild now and then:
    /// devices and programs come and go.
    pub struct Meters {
        list: Vec<(String, IAudioMeterInformation)>,
    }
    impl Meters {
        pub fn new() -> Meters {
            let mut list = vec![];
            unsafe {
                for (key, flow) in [("volume", eRender), ("mic", eCapture)] {
                    if flow == eCapture && !mic_in_use() {
                        continue;
                    }
                    if let Ok(m) = device(flow).and_then(|d| d.Activate::<IAudioMeterInformation>(CLSCTX_ALL, None).map_err(s)) {
                        list.push((key.to_string(), m));
                    }
                }
            }
            for (name, v) in sessions().unwrap_or_default() {
                if let Ok(m) = v.cast::<IAudioMeterInformation>() {
                    list.push((name, m));
                }
            }
            Meters { list }
        }
        /// Loudest peak per key ("volume", "mic" or a program name), 0..100 on a dB scale.
        pub fn read(&self) -> Vec<(String, u32)> {
            let mut out: Vec<(String, u32)> = vec![];
            for (key, m) in &self.list {
                let peak = unsafe { m.GetPeakValue().unwrap_or(0.0) };
                let level = if peak <= 0.004 { 0 } else { ((20.0 * peak.log10() + 48.0) / 48.0 * 100.0).clamp(0.0, 100.0).round() as u32 };
                match out.iter_mut().find(|(k, _)| k == key) {
                    Some(e) => e.1 = e.1.max(level),
                    None => out.push((key.clone(), level)),
                }
            }
            out
        }
    }

    pub fn set_app(name: &str, percent: u32) -> Result<(), String> {
        for (n, v) in sessions()? {
            if n == name {
                unsafe { v.SetMasterVolume(percent.min(100) as f32 / 100.0, std::ptr::null()).map_err(s)? };
            }
        }
        Ok(())
    }
}

#[cfg(target_os = "linux")]
mod imp {
    // PipeWire via wpctl. Not yet tested on a real Linux host; per-app volume is not implemented.
    use super::App;
    use std::process::Command;
    fn node(mic: bool) -> &'static str {
        if mic { "@DEFAULT_AUDIO_SOURCE@" } else { "@DEFAULT_AUDIO_SINK@" }
    }
    fn run(args: &[&str]) -> Result<String, String> {
        let o = Command::new("wpctl").args(args).output().map_err(|e| e.to_string())?;
        if !o.status.success() {
            return Err(String::from_utf8_lossy(&o.stderr).into());
        }
        Ok(String::from_utf8_lossy(&o.stdout).into())
    }
    pub fn get(mic: bool) -> Result<(u32, bool), String> {
        let s = run(&["get-volume", node(mic)])?;
        let v: f32 = s.split_whitespace().nth(1).and_then(|x| x.parse().ok()).ok_or("bad wpctl output")?;
        Ok(((v * 100.0).round() as u32, s.contains("MUTED")))
    }
    pub fn set(mic: bool, percent: u32) -> Result<(), String> {
        run(&["set-volume", node(mic), &format!("{}%", percent.min(100))]).map(|_| ())
    }
    pub fn toggle_mute(mic: bool) -> Result<(), String> {
        run(&["set-mute", node(mic), "toggle"]).map(|_| ())
    }
    pub fn apps(_ignore: &[String]) -> Result<Vec<App>, String> {
        Ok(vec![])
    }
    pub struct Meters;
    impl Meters {
        pub fn new() -> Meters {
            Meters
        }
        pub fn read(&self) -> Vec<(String, u32)> {
            vec![]
        }
    }
    pub fn set_app(_: &str, _: u32) -> Result<(), String> {
        Err("per-app volume is not implemented on Linux yet".into())
    }
}

pub use imp::*;
