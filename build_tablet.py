"""Cross-compile the shell for the SM-T560 (static armv7). Output: build/tabdeck-shell-arm."""
import pathlib, subprocess, sys

root = pathlib.Path(__file__).resolve().parent
lv = root / "shell" / "third_party" / "lvgl"
srcs = [s for s in sorted((lv / "src").rglob("*.c")) if "drivers" not in s.parts or s.parent.name == "drivers"]
srcs += [root / "shell" / n for n in ("main.c", "ws.c", "device.c", "sound.c", "extras.c", "launcher.c", "share.c", "mckeys.c")] + [root / "shell/third_party/cJSON/cJSON.c"]
args = ["-target", "arm-linux-musleabihf", "-mcpu=cortex_a7", "-static", "-pthread", "-O2", "-s", "-fno-sanitize=undefined",
        "-DLV_CONF_INCLUDE_SIMPLE", "-Ishell", "-Ishell/third_party/lvgl", "-Ishell/third_party/cJSON"]
args += [s.relative_to(root).as_posix() for s in srcs] + ["-o", "build/tabdeck-shell-arm"]
(root / "build" / "arm.rsp").write_text("\n".join('"%s"' % a for a in args))
subprocess.check_call([sys.executable, "-m", "ziglang", "cc", "@build/arm.rsp"], cwd=root)
print("ok")
