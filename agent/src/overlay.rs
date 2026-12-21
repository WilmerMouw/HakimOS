//! Drawing on top of every window: a transparent, click-through, always-on-top window.
//! The tablet sends finger events (one finger draws, two or more clear). Hold the pen still for a moment at the
//! end of a stroke and a rough circle, ellipse, square, rectangle or line snaps into a clean shape.
//! The window is only shown while there is something to see, so it costs nothing otherwise.
use std::sync::{mpsc, Mutex, OnceLock};

pub enum Ev {
    Stroke { x: f32, y: f32, color: u32, size: i32, mon: usize },
    Lift,
    Clear,
    Undo,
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
    match v["op"].as_str() {
        Some("clear") => return send(Ev::Clear),
        Some("undo") => return send(Ev::Undo),
        _ => {}
    }
    let (x, y) = (v["x"].as_f64().unwrap_or(0.0) as f32, v["y"].as_f64().unwrap_or(0.0) as f32);
    let color = v["c"].as_str().and_then(|c| u32::from_str_radix(c.trim_start_matches('#'), 16).ok()).unwrap_or(0xff3b30) & 0xffffff;
    let size = v["s"].as_i64().unwrap_or(6).clamp(2, 40) as i32;
    match v["n"].as_i64().unwrap_or(0) {
        1 => send(Ev::Stroke { x: x.clamp(0.0, 1.0), y: y.clamp(0.0, 1.0), color, size, mon: v["m"].as_u64().unwrap_or(1).clamp(1, 9) as usize }),
        _ => send(Ev::Lift),
    }
}

type Pt = (f64, f64);

#[derive(Debug, PartialEq)]
enum Shape {
    Line(Pt, Pt),
    Ellipse(f64, f64, f64, f64), // centre x, centre y, radius x, radius y
    Rect(f64, f64, f64, f64),    // left, top, right, bottom
}

fn dist(a: Pt, b: Pt) -> f64 {
    ((a.0 - b.0).powi(2) + (a.1 - b.1).powi(2)).sqrt()
}

/// Looks at a finished stroke and says which clean shape it was meant to be, if any.
fn recognise(p: &[Pt]) -> Option<Shape> {
    if p.len() < 12 {
        return None;
    }
    let (mut x0, mut y0, mut x1, mut y1) = (f64::MAX, f64::MAX, f64::MIN, f64::MIN);
    let mut path = 0.0;
    for (i, q) in p.iter().enumerate() {
        x0 = x0.min(q.0);
        y0 = y0.min(q.1);
        x1 = x1.max(q.0);
        y1 = y1.max(q.1);
        if i > 0 {
            path += dist(p[i - 1], *q);
        }
    }
    let (w, h) = (x1 - x0, y1 - y0);
    if w.max(h) < 40.0 {
        return None;
    }
    let (first, last) = (p[0], p[p.len() - 1]);
    let chord = dist(first, last);
    if chord > 0.88 * path && chord > 60.0 {
        // a straight line: nothing strays far from the line between its ends
        let dev = p.iter().map(|q| ((last.0 - first.0) * (first.1 - q.1) - (first.0 - q.0) * (last.1 - first.1)).abs() / chord).fold(0.0, f64::max);
        return (dev < 0.07 * chord).then_some(Shape::Line(first, last));
    }
    if chord > 0.4 * w.max(h) {
        return None; // not closed
    }
    let (cx, cy, rx, ry) = ((x0 + x1) / 2.0, (y0 + y1) / 2.0, w / 2.0, h / 2.0);
    if rx < 15.0 || ry < 15.0 {
        return None;
    }
    let n = p.len() as f64;
    let e_err = p.iter().map(|q| ((((q.0 - cx) / rx).powi(2) + ((q.1 - cy) / ry).powi(2)).sqrt() - 1.0).abs()).sum::<f64>() / n;
    let r_err = p.iter().map(|q| (q.0 - x0).abs().min((q.0 - x1).abs()).min((q.1 - y0).abs()).min((q.1 - y1).abs())).sum::<f64>() / n / ((w + h) / 2.0);
    let near_square = (w - h).abs() < 0.16 * w.max(h);
    if e_err <= r_err && e_err < 0.16 {
        let r = (rx + ry) / 2.0;
        return Some(if near_square { Shape::Ellipse(cx, cy, r, r) } else { Shape::Ellipse(cx, cy, rx, ry) });
    }
    if r_err < e_err && r_err < 0.08 {
        let s = (w + h) / 4.0;
        return Some(if near_square { Shape::Rect(cx - s, cy - s, cx + s, cy + s) } else { Shape::Rect(x0, y0, x1, y1) });
    }
    None
}

#[cfg(test)]
mod tests {
    use super::*;
    fn circle(cx: f64, cy: f64, r: f64, wobble: f64) -> Vec<Pt> {
        (0..80).map(|i| {
            let a = i as f64 / 80.0 * std::f64::consts::TAU * 1.04;
            let k = 1.0 + wobble * (a * 3.0).sin();
            (cx + r * k * a.cos(), cy + r * k * a.sin())
        }).collect()
    }
    fn rect(x0: f64, y0: f64, x1: f64, y1: f64) -> Vec<Pt> {
        let mut v = vec![];
        for (a, b) in [((x0, y0), (x1, y0)), ((x1, y0), (x1, y1)), ((x1, y1), (x0, y1)), ((x0, y1), (x0, y0))] {
            for i in 0..20 {
                let t = i as f64 / 20.0;
                v.push((a.0 + (b.0 - a.0) * t + (i % 3) as f64, a.1 + (b.1 - a.1) * t - (i % 2) as f64));
            }
        }
        v
    }
    #[test]
    fn circle_ellipse_rect_line() {
        assert!(matches!(recognise(&circle(300.0, 300.0, 120.0, 0.06)), Some(Shape::Ellipse(_, _, a, b)) if (a - b).abs() < 1e-9));
        let wide: Vec<Pt> = circle(0.0, 0.0, 100.0, 0.04).iter().map(|p| (400.0 + p.0 * 1.8, 300.0 + p.1 * 0.8)).collect();
        assert!(matches!(recognise(&wide), Some(Shape::Ellipse(_, _, a, b)) if a > b * 1.5));
        assert!(matches!(recognise(&rect(100.0, 100.0, 400.0, 250.0)), Some(Shape::Rect(..))));
        assert!(matches!(recognise(&rect(100.0, 100.0, 300.0, 305.0)), Some(Shape::Rect(a, b, c, d)) if ((c - a) - (d - b)).abs() < 1e-9));
        let line: Vec<Pt> = (0..30).map(|i| (100.0 + i as f64 * 10.0, 200.0 + (i % 2) as f64 * 2.0)).collect();
        assert!(matches!(recognise(&line), Some(Shape::Line(..))));
        let squiggle: Vec<Pt> = (0..60).map(|i| (100.0 + i as f64 * 6.0, 200.0 + 80.0 * (i as f64 / 6.0).sin())).collect();
        assert!(recognise(&squiggle).is_none());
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
    use windows::Win32::Foundation::{COLORREF, HANDLE, HWND, LPARAM, LRESULT, POINT, SIZE, WPARAM};
    use windows::Win32::Graphics::Gdi::*;
    use windows::Win32::System::LibraryLoader::GetModuleHandleW;
    use windows::Win32::UI::WindowsAndMessaging::*;

    unsafe extern "system" fn wndproc(h: HWND, m: u32, w: WPARAM, l: LPARAM) -> LRESULT {
        DefWindowProcW(h, m, w, l)
    }

    fn disc(buf: &mut [u32], sw: i32, sh: i32, cx: i32, cy: i32, r: i32, color: u32) {
        for y in (cy - r).max(0)..=(cy + r).min(sh - 1) {
            for x in (cx - r).max(0)..=(cx + r).min(sw - 1) {
                if (x - cx) * (x - cx) + (y - cy) * (y - cy) <= r * r + 1 {
                    buf[(y * sw + x) as usize] = 0xff00_0000 | color;
                }
            }
        }
    }
    fn line(buf: &mut [u32], sw: i32, sh: i32, a: Pt, b: Pt, size: i32, color: u32) {
        let steps = ((dist(a, b) / (size as f64 / 3.0).max(1.0)) as i32).max(1);
        for i in 0..=steps {
            let t = i as f64 / steps as f64;
            disc(buf, sw, sh, (a.0 + (b.0 - a.0) * t) as i32, (a.1 + (b.1 - a.1) * t) as i32, size / 2, color);
        }
    }

    unsafe {
        // one window over all monitors together; a stroke lands on the monitor the tablet is showing
        let (vx, vy) = (GetSystemMetrics(SM_XVIRTUALSCREEN), GetSystemMetrics(SM_YVIRTUALSCREEN));
        let (sw, sh) = (GetSystemMetrics(SM_CXVIRTUALSCREEN).max(1), GetSystemMetrics(SM_CYVIRTUALSCREEN).max(1));
        let inst = GetModuleHandleW(None).unwrap();
        let wc = WNDCLASSW { lpfnWndProc: Some(wndproc), hInstance: inst.into(), lpszClassName: w!("HakimOSOverlay"), ..Default::default() };
        RegisterClassW(&wc);
        let hwnd = CreateWindowExW(
            WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
            w!("HakimOSOverlay"), w!(""), WS_POPUP, vx, vy, sw, sh, None, None, inst, None,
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
        let mut before = vec![0u32; n]; // the canvas as it was before the current stroke: undo, and the base for snapping
        let mut pts: Vec<Pt> = vec![];
        let (mut last, mut pen): (Option<Pt>, (u32, i32)) = (None, (0xff3b30, 6));
        let (mut hold_ref, mut hold_since, mut snapped) = ((0.0, 0.0), Instant::now(), false);
        let (mut dirty, mut shown, mut drawn) = (false, false, false);
        let mut last_update = Instant::now();

        loop {
            match rx.recv_timeout(Duration::from_millis(16)) {
                Ok(Ev::Stroke { x, y, color, size, mon }) => {
                    let (l, t, r, b) = crate::mirror::monitor_rect(mon);
                    let p = (((l - vx) as f32 + x * (r - l - 1) as f32) as f64, ((t - vy) as f32 + y * (b - t - 1) as f32) as f64);
                    pen = (color, size);
                    if last.is_none() {
                        before.copy_from_slice(&canvas); // a new stroke starts here
                        pts.clear();
                        snapped = false;
                        hold_ref = p;
                        hold_since = Instant::now();
                    }
                    if !snapped {
                        let from = last.unwrap_or(p);
                        line(&mut canvas, sw, sh, from, p, size, color);
                        if pts.last().map_or(true, |q| dist(*q, p) > 2.0) {
                            pts.push(p);
                        }
                        drawn = true;
                        dirty = true;
                        if dist(hold_ref, p) > 12.0 {
                            hold_ref = p;
                            hold_since = Instant::now();
                        } else if hold_since.elapsed() > Duration::from_millis(850) {
                            // held still: turn the rough stroke into a clean shape
                            snapped = true;
                            if let Some(shape) = recognise(&pts) {
                                canvas.copy_from_slice(&before);
                                match shape {
                                    Shape::Line(a, b) => line(&mut canvas, sw, sh, a, b, size, color),
                                    Shape::Ellipse(cx, cy, rx, ry) => {
                                        let steps = ((rx + ry) as i32 * 2).max(60);
                                        let ring: Vec<Pt> = (0..=steps).map(|i| {
                                            let a = i as f64 / steps as f64 * std::f64::consts::TAU;
                                            (cx + rx * a.cos(), cy + ry * a.sin())
                                        }).collect();
                                        for s in ring.windows(2) {
                                            line(&mut canvas, sw, sh, s[0], s[1], size, color);
                                        }
                                    }
                                    Shape::Rect(l, t, r, b) => {
                                        let c = [(l, t), (r, t), (r, b), (l, b), (l, t)];
                                        for s in c.windows(2) {
                                            line(&mut canvas, sw, sh, s[0], s[1], size, color);
                                        }
                                    }
                                }
                            }
                        }
                    }
                    last = Some(p);
                }
                Ok(Ev::Lift) => last = None,
                Ok(Ev::Undo) => {
                    canvas.copy_from_slice(&before);
                    last = None;
                    dirty = true;
                }
                Ok(Ev::Clear) => {
                    before.copy_from_slice(&canvas);
                    canvas.iter_mut().for_each(|p| *p = 0);
                    last = None;
                    drawn = false;
                    dirty = true;
                }
                Err(mpsc::RecvTimeoutError::Disconnected) => return,
                Err(_) => {}
            }
            let _ = pen;
            let mut msg = MSG::default();
            while PeekMessageW(&mut msg, None, 0, 0, PM_REMOVE).as_bool() {
                let _ = DispatchMessageW(&msg);
            }
            if !dirty || last_update.elapsed() < Duration::from_millis(16) {
                continue;
            }
            dirty = false;
            last_update = Instant::now();
            if !drawn && !canvas.iter().any(|p| *p != 0) {
                if shown {
                    let _ = ShowWindow(hwnd, SW_HIDE);
                    shown = false;
                }
                continue;
            }
            frame.copy_from_slice(&canvas);
            let blend = BLENDFUNCTION { BlendOp: AC_SRC_OVER as u8, BlendFlags: 0, SourceConstantAlpha: 255, AlphaFormat: AC_SRC_ALPHA as u8 };
            let (origin, size) = (POINT { x: 0, y: 0 }, SIZE { cx: sw, cy: sh });
            let _ = UpdateLayeredWindow(hwnd, screen, None, Some(&size), mem, Some(&origin), COLORREF(0), Some(&blend), ULW_ALPHA);
            if !shown {
                let _ = ShowWindow(hwnd, SW_SHOWNOACTIVATE);
                shown = true;
            }
        }
    }
}
