//! Streams a monitor of this PC to the tablet as raw RGB565 frames over a separate local port.
//! The tablet asks with one line: "MIRROR <width> <height> <fps> <monitor>\n" and only keeps the connection
//! while the widget is on screen, so nothing runs while it is not visible.
use std::io::{Read, Write};
use std::net::{TcpListener, TcpStream};
use std::time::{Duration, Instant};

pub fn port() -> u16 {
    std::env::var("TABDECK_MIRROR_PORT").ok().and_then(|p| p.parse().ok()).unwrap_or(8790)
}

pub fn serve() {
    let Ok(l) = TcpListener::bind(("127.0.0.1", port())) else { return };
    for s in l.incoming().flatten() {
        std::thread::spawn(move || client(s));
    }
}

fn request(s: &mut TcpStream) -> Option<(i32, i32, u64, usize, bool)> {
    s.set_read_timeout(Some(Duration::from_secs(3))).ok()?;
    let mut line = vec![];
    let mut b = [0u8; 1];
    while line.len() < 64 {
        s.read_exact(&mut b).ok()?;
        if b[0] == b'\n' {
            break;
        }
        line.push(b[0]);
    }
    let t = String::from_utf8(line).ok()?;
    let p: Vec<&str> = t.split_whitespace().collect();
    if !(p.len() == 5 || (p.len() == 6 && p[5] == "P")) || p[0] != "MIRROR" {
        return None;
    }
    let (w, h): (i32, i32) = (p[1].parse().ok()?, p[2].parse().ok()?);
    let (fps, mon): (u64, usize) = (p[3].parse().ok()?, p[4].parse().ok()?);
    ((64..=4096).contains(&w) && (64..=2560).contains(&h) && (1..=60).contains(&fps) && (1..=9).contains(&mon)).then_some((w, h, fps, mon, p.len() == 6))
}

fn client(mut s: TcpStream) {
    let Some((w, h, fps, mon, partial)) = request(&mut s) else { return };
    let _ = s.set_nodelay(true);
    let _ = s.set_write_timeout(Some(Duration::from_secs(2)));
    let Some(mut cap) = Capture::new(w, h, mon) else { return };
    let every = Duration::from_micros(1_000_000 / fps);
    // Frame: u32 length, then 4 x u16. A full frame: the length is the picture size and the numbers are x, y, w, h of the
    // part that shows the monitor, followed by the RGB565 picture. A partial frame (bit 30 of the length set): the numbers are
    // the first row and the number of rows, followed by only those rows. Pictures that did not change are not sent at all.
    const HDR: usize = 12;
    let row = (w * 2) as usize;
    let mut out = vec![0u8; HDR + row * h as usize];
    let mut prev = vec![0u8; row * h as usize];
    let mut part: Vec<u8> = Vec::with_capacity(HDR + row * h as usize);
    let (mut frame_no, mut last_rect) = (0u32, (-1, -1, -1, -1));
    let stats = std::env::var("TABDECK_MIRROR_STATS").is_ok();
    let (mut grab_t, mut sent_bytes, mut stat_t) = (Duration::ZERO, 0usize, Instant::now());
    loop {
        let t = Instant::now();
        let Some(rect) = cap.grab(&mut out[HDR..]) else { return };
        grab_t += t.elapsed();
        let (mut r0, mut r1) = (usize::MAX, 0usize);
        for (i, (a, b)) in out[HDR..].chunks_exact(row).zip(prev.chunks_exact(row)).enumerate() {
            if a != b {
                if r0 == usize::MAX {
                    r0 = i;
                }
                r1 = i;
            }
        }
        let changed = r0 != usize::MAX;
        let full = !partial || frame_no % 120 == 0 || rect != last_rect || (changed && (r1 + 1 - r0) * 10 > h as usize * 8);
        let sent = if full {
            out[..4].copy_from_slice(&((w * h * 2) as u32).to_le_bytes());
            for (i, v) in [rect.0, rect.1, rect.2, rect.3].iter().enumerate() {
                out[4 + 2 * i..6 + 2 * i].copy_from_slice(&(*v as u16).to_le_bytes());
            }
            s.write_all(&out).map(|_| out.len())
        } else if changed {
            let n = r1 + 1 - r0;
            part.clear();
            part.extend_from_slice(&(0x4000_0000u32 | (n * row) as u32).to_le_bytes());
            for v in [r0 as u16, n as u16, 0, 0] {
                part.extend_from_slice(&v.to_le_bytes());
            }
            part.extend_from_slice(&out[HDR + r0 * row..HDR + (r1 + 1) * row]);
            s.write_all(&part).map(|_| part.len())
        } else {
            Ok(0)
        };
        let Ok(nb) = sent else { return };
        sent_bytes += nb;
        if nb > 0 {
            prev.copy_from_slice(&out[HDR..]);
            last_rect = rect;
        }
        frame_no += 1;
        if stats && stat_t.elapsed() > Duration::from_secs(3) {
            let secs = stat_t.elapsed().as_secs_f64();
            eprintln!("mirror: {:.1} fps, grab {:.1} ms, {:.1} MB/s", frame_no as f64 / secs, grab_t.as_secs_f64() * 1000.0 / frame_no as f64, sent_bytes as f64 / secs / 1e6);
            (frame_no, grab_t, sent_bytes, stat_t) = (1, Duration::ZERO, 0, Instant::now());
        }
        if let Some(rest) = every.checked_sub(t.elapsed()) {
            std::thread::sleep(rest);
        }
    }
}

#[cfg(windows)]
use win::Capture;
#[cfg(windows)]
pub use win::monitor_rect;
#[cfg(not(windows))]
pub fn monitor_rect(_: usize) -> (i32, i32, i32, i32) {
    (0, 0, 1920, 1080)
}
#[cfg(windows)]
mod win {
    use windows::Win32::Foundation::{BOOL, LPARAM, RECT};
    use windows::Win32::Graphics::Gdi::*;
    use windows::Win32::UI::WindowsAndMessaging::{DrawIconEx, GetCursorInfo, CURSORINFO, DI_NORMAL, HICON};

    unsafe extern "system" fn collect(_: HMONITOR, _: HDC, r: *mut RECT, data: LPARAM) -> BOOL {
        (*(data.0 as *mut Vec<RECT>)).push(*r);
        BOOL(1)
    }

    pub struct Capture {
        screen: HDC,
        mem: HDC,
        bmp: HBITMAP,
        old: HGDIOBJ,
        w: i32,
        h: i32,
        mon: usize,
        bits: *const u8,
        fit: (i32, i32, i32, i32),
    }

    impl Capture {
        pub fn new(w: i32, h: i32, mon: usize) -> Option<Capture> {
            unsafe {
                let screen = GetDC(None);
                let mem = CreateCompatibleDC(screen);
                let bi = BITMAPINFO {
                    bmiHeader: BITMAPINFOHEADER { biSize: std::mem::size_of::<BITMAPINFOHEADER>() as u32, biWidth: w, biHeight: -h, biPlanes: 1, biBitCount: 32, biCompression: BI_RGB.0, ..Default::default() },
                    ..Default::default()
                };
                let mut bits: *mut core::ffi::c_void = std::ptr::null_mut();
                let bmp = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &mut bits, windows::Win32::Foundation::HANDLE::default(), 0).ok()?;
                if bits.is_null() {
                    return None;
                }
                let old = SelectObject(mem, bmp);
                // COLORONCOLOR is several times faster than HALFTONE; HALFTONE (nicer when shrinking a lot) only if asked for
                SetStretchBltMode(mem, if std::env::var("TABDECK_MIRROR_QUALITY").is_ok() { HALFTONE } else { COLORONCOLOR });
                Some(Capture { screen, mem, bmp, old, w, h, mon, bits: bits as *const u8, fit: (-1, -1, -1, -1) })
            }
        }

        fn rect(&self) -> RECT {
            let (l, t, r, b) = monitor_rect(self.mon);
            RECT { left: l, top: t, right: r, bottom: b }
        }

        /// Fills `out` with RGB565 pixels (little endian), the monitor fitted inside the picture with its own
        /// proportions (black bars instead of stretching). Returns the monitor's x, y, width, height in the picture.
        pub fn grab(&mut self, out: &mut [u8]) -> Option<(i32, i32, i32, i32)> {
            let r = self.rect();
            let (sw, sh) = (r.right - r.left, r.bottom - r.top);
            let scale = (self.w as f64 / sw as f64).min(self.h as f64 / sh as f64);
            let (fw, fh) = (((sw as f64 * scale) as i32).clamp(2, self.w), ((sh as f64 * scale) as i32).clamp(2, self.h));
            let (fx, fy) = ((self.w - fw) / 2, (self.h - fh) / 2);
            unsafe {
                if self.fit != (fx, fy, fw, fh) {
                    self.fit = (fx, fy, fw, fh);
                    let _ = PatBlt(self.mem, 0, 0, self.w, self.h, BLACKNESS);
                }
                if !StretchBlt(self.mem, fx, fy, fw, fh, self.screen, r.left, r.top, sw, sh, SRCCOPY).as_bool() {
                    return None;
                }
                let mut ci = CURSORINFO { cbSize: std::mem::size_of::<CURSORINFO>() as u32, ..Default::default() };
                if std::env::var("TABDECK_MIRROR_NOCURSOR").is_err() && GetCursorInfo(&mut ci).is_ok() && ci.flags.0 & 1 != 0 {
                    let (cx, cy) = (fx + (ci.ptScreenPos.x - r.left) * fw / sw, fy + (ci.ptScreenPos.y - r.top) * fh / sh);
                    let _ = DrawIconEx(self.mem, cx, cy, HICON(ci.hCursor.0), 0, 0, 0, None, DI_NORMAL);
                }
                let _ = GdiFlush();
            }
            let raw = unsafe { std::slice::from_raw_parts(self.bits, (self.w * self.h * 4) as usize) };
            for (px, o) in raw.chunks_exact(4).zip(out.chunks_exact_mut(2)) {
                let v = ((px[2] as u16 & 0xF8) << 8) | ((px[1] as u16 & 0xFC) << 3) | (px[0] as u16 >> 3);
                o.copy_from_slice(&v.to_le_bytes());
            }
            Some((fx, fy, fw, fh))
        }
    }

    /// Left, top, right, bottom of monitor `mon` (1 = main; 9 = the virtual 1280x800 display made for the tablet).
    pub fn monitor_rect(mon: usize) -> (i32, i32, i32, i32) {
        let mut v: Vec<RECT> = vec![];
        unsafe {
            let _ = EnumDisplayMonitors(None, None, Some(collect), LPARAM(&mut v as *mut _ as isize));
        }
        v.sort_by_key(|r| (r.left != 0 || r.top != 0, r.left, r.top)); // primary (at 0,0) first
        let pick = if mon == 9 {
            v.iter().find(|r| (r.right - r.left, r.bottom - r.top) == (1280, 800) && (r.left != 0 || r.top != 0)).copied()
        } else {
            None
        };
        let r = pick.or_else(|| v.get(mon.max(1) - 1).or(v.first()).copied()).unwrap_or(RECT { left: 0, top: 0, right: 1920, bottom: 1080 });
        (r.left, r.top, r.right, r.bottom)
    }

    unsafe impl Send for Capture {}

    impl Drop for Capture {
        fn drop(&mut self) {
            unsafe {
                SelectObject(self.mem, self.old);
                let _ = DeleteObject(self.bmp);
                let _ = DeleteDC(self.mem);
                ReleaseDC(None, self.screen);
            }
        }
    }
}

#[cfg(not(windows))]
struct Capture;
#[cfg(not(windows))]
impl Capture {
    fn new(_: i32, _: i32, _: usize) -> Option<Capture> {
        None
    }
    fn grab(&mut self, _: &mut [u8]) -> Option<(i32, i32, i32, i32)> {
        None
    }
}
