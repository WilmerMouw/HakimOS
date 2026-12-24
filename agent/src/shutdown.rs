//! Switches the tablet off when the PC shuts down or restarts (Windows only).
//! A hidden window gets WM_ENDSESSION and runs `adb shell reboot -p` once, quickly.

#[cfg(windows)]
pub fn watch() {
    use windows::core::w;
    use windows::Win32::Foundation::{HWND, LPARAM, LRESULT, WPARAM};
    use windows::Win32::System::LibraryLoader::GetModuleHandleW;
    use windows::Win32::System::Threading::SetProcessShutdownParameters;
    use windows::Win32::UI::WindowsAndMessaging::*;

    unsafe extern "system" fn proc(h: HWND, m: u32, w: WPARAM, l: LPARAM) -> LRESULT {
        if m == WM_ENDSESSION && w.0 != 0 {
            power_off_tablet();
        }
        DefWindowProcW(h, m, w, l)
    }
    fn power_off_tablet() {
        use std::os::windows::process::CommandExt;
        let name = "adb.exe";
        let bundled = std::env::current_exe().ok().and_then(|p| Some(p.parent()?.join("platform-tools").join(name)));
        let adb = bundled.filter(|p| p.exists()).unwrap_or(name.into());
        let Some(serial) = crate::tablet_serial(&adb) else { return };
        let _ = std::process::Command::new(adb).args(["-s", serial.as_str(), "shell", "sync; reboot -p"]).creation_flags(0x0800_0000).status();
    }
    std::thread::spawn(|| unsafe {
        let _ = SetProcessShutdownParameters(0x3ff, 0); // be told early, before the USB stack goes away
        let Ok(inst) = GetModuleHandleW(None) else { return };
        let wc = WNDCLASSW { lpfnWndProc: Some(proc), hInstance: inst.into(), lpszClassName: w!("HakimOSShutdown"), ..Default::default() };
        RegisterClassW(&wc);
        if CreateWindowExW(WINDOW_EX_STYLE(0), w!("HakimOSShutdown"), w!(""), WS_OVERLAPPED, 0, 0, 0, 0, None, None, inst, None).is_err() {
            return;
        }
        let mut msg = MSG::default();
        while GetMessageW(&mut msg, None, 0, 0).as_bool() {
            let _ = DispatchMessageW(&msg);
        }
    });
}

#[cfg(not(windows))]
pub fn watch() {}
