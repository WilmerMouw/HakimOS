// Streams what the PC plays (WASAPI loopback) to the tablet as 44.1 kHz 16-bit stereo PCM, at real-time speed.
// The tablet's Bluetooth service (btaudiod) connects here through `adb reverse` and sends it on to the earbuds.
// Only a connected tablet gets anything; nothing is captured while nobody is listening.
use std::net::TcpListener;

pub const PORT: u16 = 8791;

#[cfg(windows)]
mod imp {
    use std::io::Write;
    use std::net::TcpStream;
    use std::time::{Duration, Instant};
    use windows::Win32::Media::Audio::*;
    use windows::Win32::System::Com::{CoCreateInstance, CoInitializeEx, CLSCTX_ALL, COINIT_MULTITHREADED};

    const OUT_RATE: f64 = 44100.0;

    fn capture(mut out: TcpStream) -> Result<(), String> {
        let e = |x: windows::core::Error| x.to_string();
        unsafe {
            let _ = CoInitializeEx(None, COINIT_MULTITHREADED);
            let en: IMMDeviceEnumerator = CoCreateInstance(&MMDeviceEnumerator, None, CLSCTX_ALL).map_err(e)?;
            let dev = en.GetDefaultAudioEndpoint(eRender, eConsole).map_err(e)?;
            let client: IAudioClient = dev.Activate(CLSCTX_ALL, None).map_err(e)?;
            let fmt = client.GetMixFormat().map_err(e)?;
            let f = std::ptr::read_unaligned(fmt);
            let (rate, ch, bits) = (f.nSamplesPerSec as f64, f.nChannels as usize, f.wBitsPerSample);
            client
                .Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_LOOPBACK, 2_000_000, 0, fmt, None)
                .map_err(e)?;
            let cap: IAudioCaptureClient = client.GetService().map_err(e)?;
            client.Start().map_err(e)?;

            let mut queue: Vec<(f32, f32)> = Vec::new(); // at the device rate
            let mut pos = 0.0f64; // read position in `queue`
            let step = rate / OUT_RATE;
            let start = Instant::now();
            let mut sent = 0u64; // output frames sent so far
            loop {
                // take everything the device has captured
                loop {
                    let n = cap.GetNextPacketSize().map_err(e)?;
                    if n == 0 {
                        break;
                    }
                    let mut data = std::ptr::null_mut();
                    let (mut frames, mut flags) = (0u32, 0u32);
                    cap.GetBuffer(&mut data, &mut frames, &mut flags, None, None).map_err(e)?;
                    let silent = flags & 2 != 0; // AUDCLNT_BUFFERFLAGS_SILENT
                    for i in 0..frames as usize {
                        let (mut l, mut r) = (0.0f32, 0.0f32);
                        if !silent && ch > 0 {
                            let at = |c: usize| -> f32 {
                                let c = c.min(ch - 1);
                                if bits == 32 {
                                    *(data as *const f32).add(i * ch + c)
                                } else {
                                    *(data as *const i16).add(i * ch + c) as f32 / 32768.0
                                }
                            };
                            l = at(0);
                            r = at(1);
                        }
                        queue.push((l, r));
                    }
                    cap.ReleaseBuffer(frames).map_err(e)?;
                }
                // how many output frames are due by the clock
                let due = (start.elapsed().as_secs_f64() * OUT_RATE) as u64;
                let want = due.saturating_sub(sent).min(8820);
                if want >= 441 {
                    // drop old audio if we fell behind by more than 60 ms
                    let backlog = queue.len() as f64 - pos;
                    if backlog > rate * 0.06 {
                        pos = queue.len() as f64 - rate * 0.02;
                    }
                    let mut buf = Vec::with_capacity(want as usize * 4);
                    for _ in 0..want {
                        let i = pos as usize;
                        let (l, r) = if i + 1 < queue.len() {
                            let t = (pos - i as f64) as f32;
                            let (a, b) = (queue[i], queue[i + 1]);
                            (a.0 + (b.0 - a.0) * t, a.1 + (b.1 - a.1) * t)
                        } else {
                            (0.0, 0.0) // nothing playing: silence keeps the stream running
                        };
                        if i + 1 < queue.len() {
                            pos += step;
                        }
                        for v in [l, r] {
                            buf.extend_from_slice(&((v.clamp(-1.0, 1.0) * 32767.0) as i16).to_le_bytes());
                        }
                    }
                    sent += want;
                    let drop = (pos as usize).min(queue.len());
                    queue.drain(..drop);
                    pos -= drop as f64;
                    out.write_all(&buf).map_err(|x| x.to_string())?;
                }
                std::thread::sleep(Duration::from_millis(8));
            }
        }
    }

    pub fn session(s: TcpStream) {
        let _ = s.set_nodelay(true);
        if let Err(e) = capture(s) {
            println!("pc audio stream ended: {e}");
        }
    }
}

#[cfg(not(windows))]
mod imp {
    pub fn session(_: std::net::TcpStream) {}
}

pub fn serve() {
    let Ok(l) = TcpListener::bind(("127.0.0.1", PORT)) else { return };
    for s in l.incoming().flatten() {
        std::thread::spawn(move || imp::session(s));
    }
}
