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

#[cfg(windows)]
pub fn lock() -> Result<(), String> {
    unsafe { windows::Win32::System::Shutdown::LockWorkStation().map_err(|e| e.to_string()) }
}

#[cfg(windows)]
pub fn run(target: &str) -> Result<(), String> {
    std::process::Command::new("cmd").args(["/C", "start", "", target]).spawn().map(|_| ()).map_err(|e| e.to_string())
}

#[cfg(target_os = "linux")]
pub fn keys(_: &str) -> Result<(), String> {
    Err("key actions are not implemented on Linux yet".into())
}
#[cfg(target_os = "linux")]
pub fn lock() -> Result<(), String> {
    std::process::Command::new("loginctl").arg("lock-session").spawn().map(|_| ()).map_err(|e| e.to_string())
}
#[cfg(target_os = "linux")]
pub fn run(target: &str) -> Result<(), String> {
    std::process::Command::new("xdg-open").arg(target).spawn().map(|_| ()).map_err(|e| e.to_string())
}
