"""Build the agent and the desktop shell on Windows.

Needs: Rust toolchain stable-x86_64-pc-windows-gnu, and `pip install ziglang`
in the Python that runs this script. Output goes to build/.
"""
import os, pathlib, shutil, subprocess, sys

root = pathlib.Path(__file__).resolve().parent
out = root / "build"
out.mkdir(exist_ok=True)
tp = root / "shell" / "third_party"

def fetch(name, url, tag):
    if not (tp / name).exists():
        subprocess.check_call(["git", "-c", "core.longpaths=true", "clone", "--depth", "1",
                               "--branch", tag, "--filter=blob:none", "--sparse", url, str(tp / name)])
        if name == "lvgl":
            subprocess.check_call(["git", "-C", str(tp / name), "sparse-checkout", "set", "src"])

tp.mkdir(exist_ok=True)
fetch("lvgl", "https://github.com/lvgl/lvgl.git", "v9.3.0")
fetch("cJSON", "https://github.com/DaveGamble/cJSON.git", "v1.7.18")

env = dict(os.environ, CARGO_TARGET_DIR=str(out / "cargo"))
subprocess.check_call(["cargo", "+stable-x86_64-pc-windows-gnu", "build", "--release",
                       "--manifest-path", str(root / "agent" / "Cargo.toml")], env=env)
shutil.copy(out / "cargo" / "release" / "tabdeck-agent.exe", out)

lv = tp / "lvgl"
srcs = sorted((lv / "src").rglob("*.c"))
srcs += [root / "shell" / "main.c", root / "shell" / "ws.c", root / "shell" / "sound.c", root / "shell" / "extras.c", root / "shell" / "launcher.c", tp / "cJSON" / "cJSON.c"]
args = ["-target", "x86_64-windows-gnu", "-O2", "-fno-sanitize=undefined", "-DLV_CONF_INCLUDE_SIMPLE",
        "-Ishell", "-Ishell/third_party/lvgl", "-Ishell/third_party/cJSON"]
# relative paths: absolute ones can exceed MAX_PATH inside LVGL
args += [s.relative_to(root).as_posix() for s in srcs
         if "drivers" not in s.parts or "windows" in s.parts or s.parent.name == "drivers"]
args += ["-o", "build/tabdeck-shell.exe", "-lws2_32", "-lgdi32", "-luser32", "-lole32", "-limm32"]
rsp = out / "shell.rsp"
rsp.write_text("\n".join('"%s"' % a for a in args))
subprocess.check_call([sys.executable, "-m", "ziglang", "cc", "@build/shell.rsp"], cwd=root)
print("ok:", out)
