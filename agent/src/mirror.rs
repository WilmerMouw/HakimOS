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

fn request(s: &mut TcpStream) -> Option<(i32, i32, u64, usize)> {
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
    if p.len() != 5 || p[0] != "MIRROR" {
        return None;
    }
    let (w, h): (i32, i32) = (p[1].parse().ok()?, p[2].parse().ok()?);
    let (fps, mon): (u64, usize) = (p[3].parse().ok()?, p[4].parse().ok()?);
    ((64..=1280).contains(&w) && (64..=800).contains(&h) && (1..=30).contains(&fps) && (1..=9).contains(&mon)).then_some((w, h, fps, mon))
}

fn client(mut s: TcpStream) {
    let Some((w, h, fps, mon)) = request(&mut s) else { return };
    let _ = s.set_nodelay(true);
    let _ = s.set_write_timeout(Some(Duration::from_secs(2)));
    let Some(mut cap) = Capture::new(w, h, mon) else { return };
    let every = Duration::from_millis(1000 / fps);
    // Frame: u32 length, then x, y, w, h (u16 each) of the part of the picture that shows the monitor, then RGB565 pixels.
    const HDR: usize = 12;
    let mut out = vec![0u8; HDR + (w * h * 2) as usize];
    out[..4].copy_from_slice(&((w * h * 2) as u32).to_le_bytes());
    loop {
        let t = Instant::now();
        let Some((x, y, cw, ch)) = cap.grab(&mut out[HDR..]) else { return };
        for (i, v) in [x, y, cw, ch].iter().enumerate() {
            out[4 + 2 * i..6 + 2 * i].copy_from_slice(&(*v as u16).to_le_bytes());
        }
        if s.write_all(&out).is_err() {
            return;
        }
        if let Some(rest) = every.checked_sub(t.elapsed()) {
            std::thread::sleep(rest);
        }
    }
}

#[cfg(windows)]
use win::Capture;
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
        raw: Vec<u8>,
        fit: (i32, i32, i32, i32),
    }

    impl Capture {
        pub fn new(w: i32, h: i32, mon: usize) -> Option<Capture> {
            unsafe {
                let screen = GetDC(None);
                let mem = CreateCompatibleDC(screen);
                let bmp = CreateCompatibleBitmap(screen, w, h);
                let old = SelectObject(mem, bmp);
                SetStretchBltMode(mem, HALFTONE);
                Some(Capture { screen, mem, bmp, old, w, h, mon, raw: vec![0u8; (w * h * 4) as usize], fit: (-1, -1, -1, -1) })
            }
        }

        fn rect(&self) -> RECT {
            let mut v: Vec<RECT> = vec![];
            unsafe {
                let _ = EnumDisplayMonitors(None, None, Some(collect), LPARAM(&mut v as *mut _ as isize));
            }
            v.sort_by_key(|r| (r.left != 0 || r.top != 0, r.left, r.top)); // primary (at 0,0) first
            if self.mon == 9 {
                // 9 = the virtual 1280x800 display made for the tablet (if it exists)
                if let Some(r) = v.iter().find(|r| (r.right - r.left, r.bottom - r.top) == (1280, 800) && (r.left != 0 || r.top != 0)) {
                    return *r;
                }
            }
            v.get(self.mon - 1).or(v.first()).copied().unwrap_or(RECT { left: 0, top: 0, right: 1920, bottom: 1080 })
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
                if GetCursorInfo(&mut ci).is_ok() && ci.flags.0 & 1 != 0 {
                    let (cx, cy) = (fx + (ci.ptScreenPos.x - r.left) * fw / sw, fy + (ci.ptScreenPos.y - r.top) * fh / sh);
                    let _ = DrawIconEx(self.mem, cx, cy, HICON(ci.hCursor.0), 0, 0, 0, None, DI_NORMAL);
                }
                let mut bi = BITMAPINFO {
                    bmiHeader: BITMAPINFOHEADER {
                        biSize: std::mem::size_of::<BITMAPINFOHEADER>() as u32,
                        biWidth: self.w,
                        biHeight: -self.h,
                        biPlanes: 1,
                        biBitCount: 32,
                        biCompression: BI_RGB.0,
                        ..Default::default()
                    },
                    ..Default::default()
                };
                if GetDIBits(self.mem, self.bmp, 0, self.h as u32, Some(self.raw.as_mut_ptr() as *mut _), &mut bi, DIB_RGB_COLORS) == 0 {
                    return None;
                }
            }
            for (px, o) in self.raw.chunks_exact(4).zip(out.chunks_exact_mut(2)) {
                let v = ((px[2] as u16 & 0xF8) << 8) | ((px[1] as u16 & 0xFC) << 3) | (px[0] as u16 >> 3);
                o.copy_from_slice(&v.to_le_bytes());
            }
            Some((fx, fy, fw, fh))
        }
    }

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
