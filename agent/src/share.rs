//! The tablet's own screen, for sharing in Discord. The tablet connects to port 8794 (adb reverse) and sends
//! RGB565 frames while `wanted()` is true; the Studio server hands the last frame to the /tablet page.
use std::io::Read;
use std::net::TcpListener;
use std::sync::atomic::{AtomicU64, Ordering};
use std::sync::Mutex;
use std::time::{SystemTime, UNIX_EPOCH};

pub const PORT: u16 = 8794;
static ASKED: AtomicU64 = AtomicU64::new(0);
static FRAME: Mutex<Option<(u32, u32, Vec<u8>)>> = Mutex::new(None);

fn now_ms() -> u64 {
    SystemTime::now().duration_since(UNIX_EPOCH).map(|d| d.as_millis() as u64).unwrap_or(0)
}
/// Called whenever the page asks for a frame.
pub fn touch() {
    ASKED.store(now_ms(), Ordering::Relaxed);
}
/// True while someone is looking at the /tablet page.
pub fn wanted() -> bool {
    now_ms().saturating_sub(ASKED.load(Ordering::Relaxed)) < 4000
}
/// Last frame as 8 header bytes (width, height, little endian) plus RGB565 pixels.
pub fn frame_bytes() -> Vec<u8> {
    match &*FRAME.lock().unwrap() {
        Some((w, h, d)) => {
            let mut v = Vec::with_capacity(8 + d.len());
            v.extend_from_slice(&w.to_le_bytes());
            v.extend_from_slice(&h.to_le_bytes());
            v.extend_from_slice(d);
            v
        }
        None => vec![0; 8],
    }
}

pub fn serve() {
    let Ok(l) = TcpListener::bind(("127.0.0.1", PORT)) else { return };
    for conn in l.incoming().flatten() {
        std::thread::spawn(move || {
            let mut c = conn;
            let mut c = &mut c;
            loop {
                let mut hd = [0u8; 8];
                if c.read_exact(&mut hd).is_err() {
                    break;
                }
                let (w, h) = (u32::from_le_bytes(hd[0..4].try_into().unwrap()), u32::from_le_bytes(hd[4..8].try_into().unwrap()));
                if w == 0 || h == 0 || w > 4096 || h > 4096 {
                    break;
                }
                let mut buf = vec![0u8; (w * h * 2) as usize];
                if c.read_exact(&mut buf).is_err() {
                    break;
                }
                *FRAME.lock().unwrap() = Some((w, h, buf));
            }
            *FRAME.lock().unwrap() = None;
        });
    }
}

pub const PAGE: &str = r#"<!doctype html><html lang="nl"><meta charset="utf-8"><title>HakimOS tablet</title>
<style>html,body{margin:0;height:100%;background:#000;overflow:hidden;font-family:sans-serif}
canvas{display:block;width:100vw;height:100vh;object-fit:contain;background:#000}
#msg{position:fixed;inset:0;display:flex;align-items:center;justify-content:center;color:#888;font-size:22px;text-align:center;padding:30px}</style>
<canvas id="c"></canvas><div id="msg">Wachten op de tablet...<br>Deel dit venster in Discord: Scherm delen, Vensters, HakimOS tablet.</div>
<script>
const c=document.getElementById("c"),g=c.getContext("2d"),msg=document.getElementById("msg");
async function tick(){
  try{
    const r=await fetch("/tablet/frame",{cache:"no-store"}),b=new DataView(await r.arrayBuffer());
    const w=b.getUint32(0,true),h=b.getUint32(4,true);
    if(w&&h&&b.byteLength>=8+w*h*2){
      if(c.width!==w||c.height!==h){c.width=w;c.height=h}
      const img=g.createImageData(w,h),d=img.data;
      for(let i=0,o=8;i<w*h;i++,o+=2){const p=b.getUint16(o,true);
        d[i*4]=(p>>8&0xF8)|(p>>13);d[i*4+1]=(p>>3&0xFC)|(p>>9&3);d[i*4+2]=(p<<3&0xF8)|(p>>2&7);d[i*4+3]=255}
      g.putImageData(img,0,0);msg.style.display="none";
    } else msg.style.display="flex";
  }catch(e){msg.style.display="flex"}
  setTimeout(tick,60);
}
tick();
</script></html>"#;
