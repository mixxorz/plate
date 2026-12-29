"""Exercise both extracted desktop packages. Run exclusively in disposable hosted CI."""

import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
from tempfile import TemporaryDirectory
from run import prepare, check, run_obs, write_profile

if (
    os.getenv("RUNNER_ENVIRONMENT") != "github-hosted"
    or os.getenv("GITHUB_ACTIONS") != "true"
):
    raise RuntimeError("Requires an isolated GitHub-hosted runner")
sys.path.insert(0, str(Path("build/test-tools").resolve()))
from imageio_ffmpeg import get_ffmpeg_exe

mac = sys.platform == "darwin"
build = Path("build/Release").resolve()


def run(*args):
    subprocess.run(args, check=True, timeout=330)


for tag, files in json.loads(Path("tests/downloads.json").read_text()).items():
    for suffix, digest in files.items():
        if not suffix.startswith("macOS" if mac else "Windows"):
            continue
        name = f"OBS-Studio-{tag}-{suffix}"
        print(name, flush=True)
        with TemporaryDirectory() as work:
            base = Path(work).resolve()
            archive = base / name
            run(
                "curl",
                "-fsSL",
                "--retry",
                "3",
                "-o",
                archive,
                f"https://github.com/obsproject/obs-studio/releases/download/{tag}/{name}",
            )
            with archive.open("rb") as f:
                if hashlib.file_digest(f, "sha256").hexdigest() != digest:
                    raise RuntimeError("Unexpected OBS download digest")
            if mac:
                mount = base / "mount"
                run(
                    "hdiutil",
                    "attach",
                    archive,
                    "-readonly",
                    "-nobrowse",
                    "-mountpoint",
                    mount,
                )
                try:
                    run("ditto", mount / "OBS.app", base / "OBS.app")
                finally:
                    run("hdiutil", "detach", mount)
                root = Path.home() / "Library/Application Support/obs-studio"
                prepare(root)
                package = base / "plugin"
                run("ditto", "-x", "-k", "plate-macos.zip", package)
                run(
                    "codesign",
                    "--verify",
                    "--deep",
                    "--strict",
                    package / "plate.plugin",
                )
                run("ditto", build / "plate-test.plugin", root / "plugins/plate-test.plugin")
                cwd = base / "OBS.app/Contents/MacOS"
                cmd = [
                    "/usr/bin/arch",
                    "-arm64" if "Apple" in name else "-x86_64",
                    cwd / "OBS",
                ]
            else:
                root = base / "config/obs-studio"
                prepare(root)
                run("7z", "x", "-y", archive, "-o" + str(base))
                run("7z", "x", "-y", "plate-windows-x64.zip", "-o" + str(base))
                shutil.copy2(build / "plate-test.dll", base / "obs-plugins/64bit")
                cwd = base / "bin/64bit"
                cmd = [cwd / "obs64.exe", "--portable"]
            env = {
                k: v
                for k, v in os.environ.items()
                if not k.upper().startswith(("QT_", "QML", "DYLD_", "OBS_"))
            }
            env["PATH"] = (
                "/usr/bin:/bin" if mac else os.environ["SystemRoot"] + r"\System32"
            )
            if mac:
                # Sample the unmodified OBS display before installing Plate.
                run_obs(root, cmd, cwd, dict(env, PLATE_REHEARSAL=str(base), PLATE_BASELINE="1"),
                        base, "baseline")
                write_profile(root)
                run("ditto", package / "plate.plugin", root / "plugins/plate.plugin")
            # Generate the same right-channel reference level as the Linux MOV.
            run(get_ffmpeg_exe(), "-loglevel", "error", "-f", "lavfi", "-i",
                "color=0xc34832:size=320x180:rate=25", "-f", "lavfi", "-i",
                "aevalsrc=0|0.0625*sin(2*PI*500*t):s=48000", "-t", "5",
                "-c:v", "mpeg4", "-c:a", "pcm_s16le", base / "Recording.mov")
            check(root, cmd, cwd, env, base)
            if mac:
                # prepare() exclusively created the directory on this disposable runner.
                shutil.move(root, base / "profile")
