//! Drawing on top of every window: a transparent, click-through, always-on-top window.
//! The tablet sends finger events; one finger draws, two only show a cursor, three clear.
//! The window is only shown while there is something to see, so it costs nothing otherwise.
use std::sync::{mpsc, Mutex, OnceLock};

pub enum Ev {
    Stroke { x: f32, y: f32, color: u32, size: i32 },
    Lift,
    Cursor { x: f32, y: f32, color: u32 },
    Clear,
}

static TX: OnceLock<Mutex<mpsc::Sender<Ev>>> = OnceLock::new();

pub fn send(e: Ev) {
    let tx = TX.get_or_init(|| {
        let (t, r) = mpsc::channel();
        std::thread::spawn(move || run(r));
        Mutex::new(t)
    });
    let _ = tx.lock().unwrap().send(e);
}

/// Handles one {"type":"draw", ...} message from the tablet.
pub fn handle(v: &serde_json::Value) {
    let n = v["n"].as_i64().unwrap_or(0);
    let (x, y) = (v["x"].as_f64().unwrap_or(0.0) as f32, v["y"].as_f64().unwrap_or(0.0) as f32);
    let color = v["c"].as_str().and_then(|c| u32::from_str_radix(c.trim_start_matches('#'), 16).ok()).unwrap_or(0xff3b30) & 0xffffff;
    let size = v["s"].as_i64().unwrap_or(6).clamp(2, 40) as i32;
    match n {
        1 => send(Ev::Stroke { x: x.clamp(0.0, 1.0), y: y.clamp(0.0, 1.0), color, size }),
        2 => {
            send(Ev::Lift);
            send(Ev::Cursor { x: x.clamp(0.0, 1.0), y: y.clamp(0.0, 1.0), color })
        }
        n if n >= 3 => send(Ev::Clear),
        _ => send(Ev::Lift),
    }
}

#[cfg(not(windows))]
fn run(rx: mpsc::Receiver<Ev>) {
    for _ in rx {}
}

#[cfg(windows)]
fn run(rx: mpsc::Receiver<Ev>) {
    use std::time::{Duration, Instant};
    use windows::core::w;
    use windows::Win32::Foundation::{HANDLE, HWND, LPARAM, LRESULT, POINT, SIZE, WPARAM, COLORREF};
    use windows::Win32::Graphics::Gdi::*;
    use windows::Win32::System::LibraryLoader::GetModuleHandleW;
    use windows::Win32::UI::WindowsAndMessaging::*;

    unsafe extern "system" fn wndproc(h: HWND, m: u32, w: WPARAM, l: LPARAM) -> LRESULT {
        DefWindowProcW(h, m, w, l)
    }

    unsafe {
        let (sw, sh) = (GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN));
        let inst = GetModuleHandleW(None).unwrap();
        let wc = WNDCLASSW { lpfnWndProc: Some(wndproc), hInstance: inst.into(), lpszClassName: w!("HakimOSOverlay"), ..Default::default() };
        RegisterClassW(&wc);
        let hwnd = CreateWindowExW(
            WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
            w!("HakimOSOverlay"), w!(""), WS_POPUP, 0, 0, sw, sh, None, None, inst, None,
        );
        let Ok(hwnd) = hwnd else { return };
        let screen = GetDC(None);
        let mem = CreateCompatibleDC(screen);
        let bi = BITMAPINFO {
            bmiHeader: BITMAPINFOHEADER { biSize: std::mem::size_of::<BITMAPINFOHEADER>() as u32, biWidth: sw, biHeight: -sh, biPlanes: 1, biBitCount: 32, biCompression: BI_RGB.0, ..Default::default() },
            ..Default::default()
        };
        let mut bits: *mut std::ffi::c_void = std::ptr::null_mut();
        let Ok(dib) = CreateDIBSection(mem, &bi, DIB_RGB_COLORS, &mut bits, HANDLE::default(), 0) else { return };
        SelectObject(mem, dib);
        let n = (sw * sh) as usize;
        let frame = std::slice::from_raw_parts_mut(bits as *mut u32, n);
        let mut canvas = vec![0u32; n];
        let (mut last, mut cursor): (Option<(i32, i32)>, Option<(i32, i32, u32, Instant)>) = (None, None);
        let (mut dirty, mut shown, mut drawn) = (false, false, false);
        let mut last_update = Instant::now();

        let disc = |buf: &mut [u32], cx: i32, cy: i32, r: i32, color: u32, ring: bool| {
            for y in (cy - r).max(0)..=(cy + r).min(sh - 1) {
                for x in (cx - r).max(0)..=(cx + r).min(sw - 1) {
                    let d = (x - cx) * (x - cx) + (y - cy) * (y - cy);
                    if d <= r * r && (!ring || d >= (r - 3) * (r - 3)) {
                        buf[(y * sw + x) as usize] = 0xff00_0000 | color;
                    }
                }
            }
        };

        loop {
            match rx.recv_timeout(Duration::from_millis(16)) {
                Ok(Ev::Stroke { x, y, color, size }) => {
                    let (px, py) = ((x * (sw - 1) as f32) as i32, (y * (sh - 1) as f32) as i32);
                    let from = last.unwrap_or((px, py));
                    let steps = ((px - from.0).abs().max((py - from.1).abs()) / (size / 3).max(1)).max(1);
                    for i in 1..=steps {
                        disc(&mut canvas, from.0 + (px - from.0) * i / steps, from.1 + (py - from.1) * i / steps, size / 2, color, false);
                    }
                    last = Some((px, py));
                    cursor = Some((px, py, color, Instant::now()));
                    drawn = true; dirty = true;
                }
                Ok(Ev::Lift) => last = None,
                Ok(Ev::Cursor { x, y, color }) => {
                    cursor = Some(((x * (sw - 1) as f32) as i32, (y * (sh - 1) as f32) as i32, color, Instant::now()));
                    dirty = true;
                }
                Ok(Ev::Clear) => {
                    canvas.iter_mut().for_each(|p| *p = 0);
                    last = None; drawn = false; dirty = true;
                }
                Err(mpsc::RecvTimeoutError::Disconnected) => return,
                Err(_) => {}
            }
            let mut msg = MSG::default();
            while PeekMessageW(&mut msg, None, 0, 0, PM_REMOVE).as_bool() {
                let _ = DispatchMessageW(&msg);
            }
            if cursor.is_some_and(|c| c.3.elapsed() > Duration::from_millis(1200)) {
                cursor = None; dirty = true;
            }
            if !dirty || last_update.elapsed() < Duration::from_millis(16) {
                continue;
            }
            dirty = false;
            last_update = Instant::now();
            let visible = drawn || cursor.is_some();
            if !visible {
                if shown { let _ = ShowWindow(hwnd, SW_HIDE); shown = false; }
                continue;
            }
            frame.copy_from_slice(&canvas);
            if let Some((cx, cy, c, _)) = cursor {
                disc(frame, cx, cy, 14, c, true);
            }
            let blend = BLENDFUNCTION { BlendOp: AC_SRC_OVER as u8, BlendFlags: 0, SourceConstantAlpha: 255, AlphaFormat: AC_SRC_ALPHA as u8 };
            let (origin, size) = (POINT { x: 0, y: 0 }, SIZE { cx: sw, cy: sh });
            let _ = UpdateLayeredWindow(hwnd, screen, None, Some(&size), mem, Some(&origin), COLORREF(0), Some(&blend), ULW_ALPHA);
            if !shown { let _ = ShowWindow(hwnd, SW_SHOWNOACTIVATE); shown = true; }
        }
    }
}
