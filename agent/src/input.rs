#[cfg(windows)]
pub fn keys(combo: &str) -> Result<(), String> {
    use windows::Win32::UI::Input::KeyboardAndMouse::*;
    let mut codes = vec![];
    for k in combo.split('+') {
        codes.push(match k {
            "ctrl" => VK_CONTROL,
            "shift" => VK_SHIFT,
            "alt" => VK_MENU,
            "win" => VK_LWIN,
            "tab" => VK_TAB,
            "enter" => VK_RETURN,
            "esc" => VK_ESCAPE,
            "space" => VK_SPACE,
            "media_play" => VK_MEDIA_PLAY_PAUSE,
            "media_next" => VK_MEDIA_NEXT_TRACK,
            "media_prev" => VK_MEDIA_PREV_TRACK,
            "media_stop" => VK_MEDIA_STOP,
            k if k.len() == 1 && k.as_bytes()[0].is_ascii_alphanumeric() => {
                VIRTUAL_KEY(k.as_bytes()[0].to_ascii_uppercase() as u16)
            }
            k => match k.strip_prefix('f').and_then(|n| n.parse::<u16>().ok()) {
                Some(n @ 1..=24) => VIRTUAL_KEY(VK_F1.0 + n - 1),
                _ => return Err(format!("unknown key {k:?}")),
            },
        });
    }
    let ev = |vk: VIRTUAL_KEY, up: bool| INPUT {
        r#type: INPUT_KEYBOARD,
        Anonymous: INPUT_0 {
            ki: KEYBDINPUT {
                wVk: vk,
                dwFlags: if up { KEYEVENTF_KEYUP } else { KEYBD_EVENT_FLAGS(0) },
                ..Default::default()
            },
        },
    };
    let mut inputs: Vec<INPUT> = codes.iter().map(|&k| ev(k, false)).collect();
    inputs.extend(codes.iter().rev().map(|&k| ev(k, true)));
    let n = unsafe { SendInput(&inputs, std::mem::size_of::<INPUT>() as i32) };
    if n as usize == inputs.len() { Ok(()) } else { Err("SendInput was blocked".into()) }
}

/// File name (lower case) of the program that has the focused window.
#[cfg(windows)]
pub fn foreground_exe() -> Option<String> {
    use windows::core::PWSTR;
    use windows::Win32::Foundation::CloseHandle;
    use windows::Win32::System::Threading::{OpenProcess, QueryFullProcessImageNameW, PROCESS_NAME_FORMAT, PROCESS_QUERY_LIMITED_INFORMATION};
    use windows::Win32::UI::WindowsAndMessaging::{GetForegroundWindow, GetWindowThreadProcessId};
    unsafe {
        let h = GetForegroundWindow();
        if h.0.is_null() {
            return None;
        }
        let mut pid = 0u32;
        GetWindowThreadProcessId(h, Some(&mut pid));
        let p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, false, pid).ok()?;
        let mut buf = [0u16; 520];
        let mut n = buf.len() as u32;
        let r = QueryFullProcessImageNameW(p, PROCESS_NAME_FORMAT(0), PWSTR(buf.as_mut_ptr()), &mut n);
        let _ = CloseHandle(p);
        r.ok()?;
        String::from_utf16_lossy(&buf[..n as usize]).rsplit('\\').next().map(|x| x.to_lowercase())
    }
}
#[cfg(not(windows))]
pub fn foreground_exe() -> Option<String> {
    None
}

#[cfg(windows)]
pub fn lock() -> Result<(), String> {
    unsafe { windows::Win32::System::Shutdown::LockWorkStation().map_err(|e| e.to_string()) }
}

#[cfg(windows)]
pub fn run(target: &str) -> Result<(), String> {
    std::process::Command::new("cmd").args(["/C", "start", "", target]).spawn().map(|_| ()).map_err(|e| e.to_string())
}

/// Key combinations on Linux go through `xdotool` (X11; on Wayland it needs XWayland windows or `ydotool`).
#[cfg(target_os = "linux")]
pub fn keys(combo: &str) -> Result<(), String> {
    let mut names = vec![];
    for k in combo.split('+') {
        names.push(match k {
            "ctrl" => "ctrl".to_string(),
            "shift" => "shift".to_string(),
            "alt" => "alt".to_string(),
            "win" => "super".to_string(),
            "tab" => "Tab".to_string(),
            "enter" => "Return".to_string(),
            "esc" => "Escape".to_string(),
            "space" => "space".to_string(),
            "media_play" => "XF86AudioPlay".to_string(),
            "media_next" => "XF86AudioNext".to_string(),
            "media_prev" => "XF86AudioPrev".to_string(),
            "media_stop" => "XF86AudioStop".to_string(),
            k if k.len() == 1 && k.as_bytes()[0].is_ascii_alphanumeric() => k.to_string(),
            k if k.strip_prefix('f').and_then(|n| n.parse::<u16>().ok()).is_some_and(|n| (1..=24).contains(&n)) => k.to_uppercase(),
            k => return Err(format!("unknown key {k:?}")),
        });
    }
    let st = std::process::Command::new("xdotool").arg("key").arg(names.join("+")).status().map_err(|e| format!("xdotool is not installed: {e}"))?;
    if st.success() { Ok(()) } else { Err("xdotool failed".into()) }
}
#[cfg(target_os = "linux")]
pub fn lock() -> Result<(), String> {
    std::process::Command::new("loginctl").arg("lock-session").spawn().map(|_| ()).map_err(|e| e.to_string())
}
#[cfg(target_os = "linux")]
pub fn run(target: &str) -> Result<(), String> {
    std::process::Command::new("xdg-open").arg(target).spawn().map(|_| ()).map_err(|e| e.to_string())
}
