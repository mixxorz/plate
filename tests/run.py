"""Launch real OBS with isolated collections and a test-only module."""

import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile


def prepare(root):
    root.mkdir(parents=True)
    write_profile(root)


def write_profile(root, swap=False):
    def put(file, value):
        dest = root / file
        dest.parent.mkdir(parents=True, exist_ok=True)
        dest.write_text(value if isinstance(value, str) else json.dumps(value))

    config = (
        "[General]\nMacOSPermissionsDialogLastShown=1\nFirstRun=true\nWarnedAboutClosingDocks=true\nEnableAutoUpdates=false\n"
        "[Basic]\nProfile=Rehearsal\nProfileDir=Rehearsal\nSceneCollection=Rehearsal\n"
        "SceneCollectionFile=Rehearsal\nConfigOnNewProfile=false\n"
    )
    # Exercise native scene sharing, swap and private copy options in isolation.
    config += (
        "[BasicWindow]\n"
        + {
            "references": f"SceneDuplicationMode=true\nSwapScenesMode={str(swap).lower()}\n",
            "copy": "SceneDuplicationMode=true\nEditPropertiesMode=true\n",
            "direct": "SceneDuplicationMode=false\nSwapScenesMode=false\n",
        }[os.environ.get("PLATE_SCENES", "references")]
    )
    put("global.ini", config)
    put("user.ini", config)
    # Use a smaller 16:9 canvas on the hosted Mac to limit rendering delays.
    w, h = (640, 360) if sys.platform == "darwin" else (1280, 720)
    put(
        "basic/profiles/Rehearsal/basic.ini",
        f"[General]\nName=Rehearsal\n[Video]\nBaseCX={w}\nBaseCY={h}\nOutputCX={w}\nOutputCY={h}\n",
    )
    put(
        "basic/profiles/Rehearsal/service.json",
        {
            "type": "rtmp_custom",
            "settings": {"server": "rtmp://127.0.0.1:1/test", "key": "offline"},
        },
    )
    put(
        "basic/scenes/Rehearsal.json",
        {
            "name": "Rehearsal",
            "sources": [
                {"id": "scene", "name": "Rehearsal", "settings": {"items": []}}
            ],
            "quick_transitions": [
                {"name": "Cut", "duration": 300, "id": 1},
                {"name": "Fade", "duration": 300, "id": 2},
                {"name": "Fade", "duration": 300, "id": 3, "fade_to_black": True},
            ],
            "current_scene": "Rehearsal",
            "current_program_scene": "Rehearsal",
        },
    )
    put(
        "basic/scenes/Spare.json",
        {
            "name": "Spare",
            "sources": [{"id": "scene", "name": "Spare", "settings": {"items": []}}],
            "current_scene": "Spare",
            "current_program_scene": "Spare",
        },
    )
    put(
        "plugin_config/obs-websocket/config.json",
        {"server_enabled": False, "first_load": False},
    )


def run_obs(root, cmd, cwd, env, data, label):
    log = data / f"obs-{label}.log"
    old = set((root / "logs").glob("*.txt"))
    with log.open("wb") as f:
        child = subprocess.run(
            [
                *cmd,
                "--multi",
                "--disable-updater",
                "--disable-shutdown-check",
            ],
            cwd=cwd,
            env=env,
            stdout=f,
            stderr=subprocess.STDOUT,
            timeout=300 if sys.platform == "darwin" else 180,
        )
    text = log.read_text(errors="replace")
    for file in set((root / "logs").glob("*.txt")) - old:
        text += file.read_text(errors="replace")
    if (
        child.returncode
        or "[rehearsal] PASS" not in text
        or "[rehearsal] FAIL" in text
        or "Not all sources were cleared" in text
    ):
        print(text[-7000:], flush=True)
        raise RuntimeError(f"OBS failed ({child.returncode})")
    if label == "live":
        for line in text.splitlines():
            if "[live]" in line:
                print(line, flush=True)
    if label == "audio" or str(label).startswith("mic-"):
        for line in dict.fromkeys(line.split("[audio] ")[-1] for line in text.splitlines() if "[audio] " in line):
            print("[audio]", line, flush=True)
    print(
        next(line for line in text.splitlines() if "[rehearsal] PASS" in line),
        flush=True,
    )


def check(root, cmd, cwd, env, data):
    env["PLATE_REHEARSAL"] = str(data)
    for launch in range(2):
        if launch:
            env["PLATE_RESTART"] = "1"
        run_obs(root, cmd, cwd, env, data, launch)
        path = root / "basic/scenes/Rehearsal.json"
        saved = json.loads(path.read_text())
        stack = json.loads(saved["modules"]["plate"])
        assert len(stack["presets"]) == 4
        layers = stack["layers"]
        assert "fallback" not in stack and all("name" not in row for row in layers)
        if launch:
            dropped, *layers = layers
            assert dropped["choices"][0]["name"] == "slides.png"
            assert not dropped["independent"]
            if sys.platform.startswith("linux"):
                movie, *layers = layers
                assert movie["choices"][0]["mediaAudio"]
                assert movie["choices"][0]["name"] == "Recording.mov"
                recording, = [s for s in saved["sources"] if s["name"] == "Recording.mov"]
                full, inset = movie["choices"]
                assert full["source"] == inset["source"] == recording["uuid"]
                assert full["frame"] != inset["frame"]
        assert [row["choices"][0]["name"] for row in layers] == [
            "Field", "Maya Chen", "Main camera", "Presentation", "Midnight"
        ]
        assert [c["name"] for c in layers[1]["choices"]][:2] == [
            "Maya Chen", "Jonas Ellis"
        ]
        included = {l["id"] for l in layers if not l["independent"]}
        assert [l["independent"] for l in layers] == [True, True, False, False, False]
        assert len(included) == 3 and all(
            set(p["layout"]) == included for p in stack["presets"]
        )
        for name in ["Presentation", "Main camera"]:
            matches = [s for s in saved["sources"] if s["name"] == name]
            assert len(matches) == 1
            same_source = [c for l in layers for c in l["choices"]
                           if c["source"] == matches[0]["uuid"]]
            assert len(same_source) == 2 and same_source[0]["frame"] != same_source[1]["frame"]
        assert all(isinstance(tile, list) for p in stack["presets"] for tile in p["layout"].values())

        # Reopen a v4 collection. Single choices and explicit clears must
        # survive as lists, with the same tile IDs and no legacy names.
        ids = [(row["id"], [c["id"] for c in row["choices"]]) for row in layers]
        if not launch:
            original = ids, stack["presets"]
            stack["version"] = 4
            owner = {c["id"]: row["id"] for row in layers for c in row["choices"]}
            for bus in ("preview", "program"):
                stack[bus] = {owner[k]: [k, True, frame] for k, frame in stack[bus]}
            stack["presets"] = [
                dict(p, layout={k: v[0] if v else "" for k, v in p["layout"].items()})
                for p in stack["presets"]
            ]
            for row in layers:
                row["name"] = "Legacy layer"
            stack["fallback"] = next(s["uuid"] for s in saved["sources"] if s["name"] == "Rehearsal")
            saved["modules"]["plate"] = json.dumps(stack)
            path.write_text(json.dumps(saved))
        else:
            assert (ids, stack["presets"]) == original

    # Start outside Studio Mode in a clean collection.
    write_profile(root)
    env.pop("PLATE_RESTART")
    run_obs(root, cmd, cwd, dict(env, PLATE_AUDIO="live"), data, "live")

    # Start the audio rehearsal in an empty disposable collection.
    write_profile(root)
    run_obs(root, cmd, cwd, dict(env, PLATE_AUDIO="1"), data, "audio")
    saved = json.loads((root / "basic/scenes/Rehearsal.json").read_text())
    for name in ("Movie", "Capture"):
        source, = [s for s in saved["sources"] if s["name"] == name]
        for scene in [s for s in saved["sources"] if s["name"] in ("Plate A", "Plate B")]:
            refs = [i for i in scene["settings"]["items"] if i["name"] == name]
            assert len(refs) == (1 if name == "Movie" else 2)
            assert all(i["source_uuid"] == source["uuid"] for i in refs)

    for flag in ("off", "on"):
        write_profile(root, swap=flag == "on")
        run_obs(root, cmd, cwd, dict(env, PLATE_AUDIO=flag), data, f"mic-{flag}")
        saved = json.loads((root / "basic/scenes/Rehearsal.json").read_text())
        mic, = [s for s in saved["sources"] if s["name"] == "Presenter"]
        stack = json.loads(saved["modules"]["plate"])
        assert [p["name"] for p in stack["presets"]] == ["Quiet", "Mic", "Return", "Both"]
        assert stack["layers"][0]["choices"][0]["source"] == mic["uuid"]
        assert mic["volume"] == 0.5
        if flag == "off":
            run_obs(root, cmd, cwd, dict(env, PLATE_AUDIO="reload"), data, "mic-reload")
        write_profile(root, swap=flag == "on")
        run_obs(root, cmd, cwd, dict(env, PLATE_SWAP=flag), data, f"swap-{flag}")
        saved = json.loads((root / "basic/scenes/Rehearsal.json").read_text())
        assert not any(s["name"] == "Red" for s in saved["sources"])
        stack = json.loads(saved["modules"]["plate"])
        assert all(not layer.get("removed") for layer in stack["layers"])
        assert list(stack["presets"][-1]["layout"].values()) == [[]]


if __name__ == "__main__":
    assert sys.platform.startswith("linux")

    def isolated(home):
        root = home / ".config/obs-studio"
        prepare(root)
        for name in ("plate", "plate-test"):
            dest = root / "plugins" / name / "bin/64bit"
            dest.mkdir(parents=True)
            shutil.copy2(Path("build") / (name + ".so"), dest)
        return root, dict(
            os.environ,
            HOME=str(home),
            XDG_CONFIG_HOME=str(home / ".config"),
            XDG_CACHE_HOME=str(home / ".cache"),
            XDG_DATA_HOME=str(home / ".local/share"),
            LIBGL_ALWAYS_SOFTWARE="1",
        )

    os.environ["PLATE_SCENES"] = "references"
    home = Path(tempfile.mkdtemp(prefix="plate-"))
    print(home, flush=True)
    obs = Path(shutil.which("obs")).resolve()
    root, env = isolated(home)
    if len(sys.argv) > 1:
        shutil.copy2(sys.argv[1], home / "camera.png")
    # Lossless static frames isolate on-air changes. Embedded audio occupies
    # only the right channel, independent house audio only the left.
    video = ["-f", "lavfi", "-i", "color=0xc34832:size=1280x720:rate=25"]
    if len(sys.argv) > 1:
        video = ["-loop", "1", "-framerate", "25", "-i", sys.argv[1]]
    subprocess.run(
        [
            "/usr/bin/ffmpeg", "-loglevel", "error", *video,
            "-f", "lavfi", "-i", "aevalsrc=0|0.0625*sin(2*PI*500*t):s=48000",
            "-vf", "scale=1280:720", "-t", "5", "-threads", "2",
            "-c:v", "libx264", "-qp", "0", "-preset", "ultrafast",
            "-pix_fmt", "yuv420p", "-c:a", "pcm_s16le", home / "camera.mkv",
        ],
        check=True,
    )
    subprocess.run([
        "/usr/bin/ffmpeg", "-loglevel", "error", "-i", home / "camera.mkv",
        "-c", "copy", home / "Recording.mov",
    ], check=True)
    check(root, [obs], obs.parent.parent, env, home)
    for mode in ("direct", "copy"):
        os.environ["PLATE_SCENES"] = mode
        target, isolated_env = isolated(home / mode)
        isolated_env["PLATE_REHEARSAL"] = str(home)
        run_obs(target, [obs], obs.parent.parent, isolated_env, home, mode)
    os.environ["PLATE_SCENES"] = "references"

    scene = Path("basic/scenes/Rehearsal.json")
    graphics = Path("plugin_config/plate/graphics")
    for mode in ("prepare", "missing", "restored"):
        target, env = isolated(home / mode)
        if mode == "prepare":
            original = target
        else:
            shutil.copy2(original / scene, target / scene)
            for ini in ("user.ini", "global.ini"):
                with (target / ini).open("a") as f:
                    f.write("PreviewProgramMode=true\n")
            assert len(list((original / graphics).glob("*.png"))) == 2
            if mode == "restored":
                shutil.copytree(original / graphics, target / graphics)
        env.update(PLATE_REHEARSAL=str(home), PLATE_PORTABLE=mode)
        run_obs(target, [obs], obs.parent.parent, env, home, mode)
        if mode == "prepare":
            # Recreate the previous review format without shipping an image generator.
            saved = json.loads((original / scene).read_text())
            stack = json.loads(saved["modules"]["plate"])
            (original / graphics).mkdir(parents=True, exist_ok=True)
            for layer in stack["layers"]:
                tile, = layer["choices"]
                source, = [s for s in saved["sources"] if s["uuid"] == tile["source"]]
                shutil.copy2(source["settings"]["file"], original / graphics / (tile["id"] + ".png"))
                source.update(id="plate_video", versioned_id="plate_video", settings={"asset": tile["id"]})
                tile.update(source="", title=tile["name"] == "Maya Chen.png")
            saved["modules"]["plate"] = json.dumps(stack)
            (original / scene).write_text(json.dumps(saved))
