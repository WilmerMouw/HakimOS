//! The tablet's own camera as a webcam picture on the PC. tabcamd on the tablet (port 8795, reached through `adb forward`)
//! streams RGB565 frames while a connection is open; this module keeps one connection alive while the /webcam page is being
//! looked at (OBS browser source, or any window) and hands the last frame to that page.
use std::io::{Read, Write};
use std::net::TcpStream;
use std::sync::atomic::{AtomicBool, AtomicU64, Ordering};
use std::sync::Mutex;
use std::time::{Duration, SystemTime, UNIX_EPOCH};

pub const PORT: u16 = 8795;
const W: u32 = 640;
const H: u32 = 480;
static ASKED: AtomicU64 = AtomicU64::new(0);
static RUNNING: AtomicBool = AtomicBool::new(false);
static REAR: AtomicBool = AtomicBool::new(false);
static FRAME: Mutex<Option<Vec<u8>>> = Mutex::new(None);

fn now_ms() -> u64 {
    SystemTime::now().duration_since(UNIX_EPOCH).map(|d| d.as_millis() as u64).unwrap_or(0)
}
fn wanted() -> bool {
    now_ms().saturating_sub(ASKED.load(Ordering::Relaxed)) < 4000
}

/// Called by the page for every frame; starts the stream if needed. Returns 8 header bytes (w, h) plus RGB565 pixels.
pub fn frame(rear: bool) -> Vec<u8> {
    ASKED.store(now_ms(), Ordering::Relaxed);
    if REAR.swap(rear, Ordering::Relaxed) != rear {
        *FRAME.lock().unwrap() = None; // switching camera: the running stream notices and restarts
    }
    if !RUNNING.swap(true, Ordering::Relaxed) {
        std::thread::spawn(|| {
            run();
            RUNNING.store(false, Ordering::Relaxed);
        });
    }
    match &*FRAME.lock().unwrap() {
        Some(d) => {
            let mut v = Vec::with_capacity(8 + d.len());
            v.extend_from_slice(&W.to_le_bytes());
            v.extend_from_slice(&H.to_le_bytes());
            v.extend_from_slice(d);
            v
        }
        None => vec![0; 8],
    }
}

fn run() {
    let Ok(mut c) = TcpStream::connect(("127.0.0.1", PORT)) else { return };
    let rear = REAR.load(Ordering::Relaxed);
    if c.write_all(format!("SELF\t{W}\t{H}\t20\t{}\t0\n", if rear { "rear" } else { "front" }).as_bytes()).is_err() {
        return;
    }
    let _ = c.set_read_timeout(Some(Duration::from_secs(5)));
    let len = (W * H * 2) as usize;
    while wanted() && REAR.load(Ordering::Relaxed) == rear {
        let mut hd = [0u8; 12];
        if c.read_exact(&mut hd).is_err() {
            break;
        }
        if u32::from_le_bytes(hd[0..4].try_into().unwrap()) as usize != len {
            break;
        }
        let mut buf = vec![0u8; len];
        if c.read_exact(&mut buf).is_err() {
            break;
        }
        *FRAME.lock().unwrap() = Some(buf);
    }
    *FRAME.lock().unwrap() = None;
}

pub const PAGE: &str = r#"<!doctype html><html lang="nl"><meta charset="utf-8"><title>HakimOS webcam</title>
<style>html,body{margin:0;height:100%;background:#000;overflow:hidden}canvas{display:block;width:100vw;height:100vh;object-fit:contain}</style>
<canvas id="c" width="640" height="480"></canvas>
<script>
let img=null;const c=document.getElementById("c"),g=c.getContext("2d"),q=new URLSearchParams(location.search),
  cam=location.pathname.endsWith("/rear")?"rear":"front";
if(q.get("mirror")==="1")c.style.transform="scaleX(-1)";
async function tick(){
  try{
    const r=await fetch("/webcam/"+cam+"/frame",{cache:"no-store"}),buf=await r.arrayBuffer(),b=new DataView(buf);
    const w=b.getUint32(0,true),h=b.getUint32(4,true);
    if(w&&h&&b.byteLength>=8+w*h*2){
      if(!img||img.width!==w||img.height!==h){img=g.createImageData(w,h);}
      const d=img.data,px=new Uint16Array(buf,8,w*h);
      for(let i=0;i<w*h;i++){const p=px[i];
        d[i*4]=(p>>8&0xF8)|(p>>13);d[i*4+1]=(p>>3&0xFC)|(p>>9&3);d[i*4+2]=(p<<3&0xF8)|(p>>2&7);d[i*4+3]=255}
      g.putImageData(img,0,0);
    }
  }catch(e){}
  setTimeout(tick,40);
}
tick();
</script></html>"#;

const SCENE: &str = r#"{"name":"HakimOS","current_scene":"Tablet","current_program_scene":"Tablet","scene_order":[{"name":"Tablet"}],"sources":[{"id":"browser_source","name":"Tabletcamera","versioned_id":"browser_source","settings":{"url":"http://127.0.0.1:8788/webcam/front","width":640,"height":480,"fps":20,"shutdown":false,"restart_when_active":false},"enabled":true,"muted":true,"volume":1.0},{"id":"scene","name":"Tablet","versioned_id":"scene","settings":{"id_counter":1,"items":[{"name":"Tabletcamera","source_uuid":"","id":1,"visible":true,"locked":false,"pos":{"x":0.0,"y":0.0},"scale":{"x":1.0,"y":1.0},"bounds_type":0,"bounds":{"x":0.0,"y":0.0},"align":5}]},"enabled":true,"muted":false,"volume":1.0}],"groups":[],"transitions":[],"quick_transitions":[]}"#;
const PROFILE: &str = "[General]\nName=HakimOS\n\n[Video]\nBaseCX=640\nBaseCY=480\nOutputCX=640\nOutputCY=480\nFPSType=0\nFPSCommon=30\n";

#[cfg(windows)]
fn obs_running() -> bool {
    use std::os::windows::process::CommandExt;
    std::process::Command::new("tasklist").args(["/FI", "IMAGENAME eq obs64.exe", "/NH"]).creation_flags(0x0800_0000).output()
        .map(|o| String::from_utf8_lossy(&o.stdout).contains("obs64.exe")).unwrap_or(false)
}

#[cfg(windows)]
pub fn active() -> bool {
    obs_running()
}
#[cfg(not(windows))]
pub fn active() -> bool {
    false
}

/// Button "Webcam aan/uit": starts OBS hidden in the tray with the tablet camera and its virtual camera on, or closes OBS again.
#[cfg(windows)]
pub fn toggle() -> Result<(), String> {
    use std::os::windows::process::CommandExt;
    if obs_running() {
        let _ = std::process::Command::new("taskkill").args(["/IM", "obs64.exe"]).creation_flags(0x0800_0000).output();
        return Ok(());
    }
    let dir = ["ProgramFiles", "ProgramFiles(x86)"].iter().filter_map(|k| std::env::var(k).ok())
        .map(|p| std::path::PathBuf::from(p).join("obs-studio/bin/64bit")).find(|p| p.join("obs64.exe").exists())
        .ok_or("OBS Studio is niet geinstalleerd (winget install OBSProject.OBSStudio)")?;
    let base = std::path::PathBuf::from(std::env::var("APPDATA").map_err(|e| e.to_string())?).join("obs-studio/basic");
    let _ = std::fs::create_dir_all(base.join("scenes"));
    let _ = std::fs::create_dir_all(base.join("profiles/HakimOS"));
    let _ = std::fs::write(base.join("scenes/HakimOS.json"), SCENE);
    if !base.join("profiles/HakimOS/basic.ini").exists() {
        let _ = std::fs::write(base.join("profiles/HakimOS/basic.ini"), PROFILE);
    }
    std::process::Command::new(dir.join("obs64.exe")).current_dir(&dir)
        .args(["--profile", "HakimOS", "--collection", "HakimOS", "--startvirtualcam", "--minimize-to-tray", "--disable-shutdown-check"])
        .creation_flags(0x0800_0000).spawn().map(|_| ()).map_err(|e| e.to_string())
}
#[cfg(not(windows))]
pub fn toggle() -> Result<(), String> {
    Err("webcam: alleen op Windows".into())
}
