"""Launch real OBS with isolated collections and a test-only module."""

import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import time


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
            "transitions": [{"id": "swipe_transition", "name": "Swipe", "settings": {}}],
            "current_transition": "Fade",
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


def save_mac_crash(build, label, pid, log):
    # Only the OBS process from this disposable runner and this launch.
    folder = Path("build/crash") / f"{build}-{label}-{pid}"
    folder.mkdir(parents=True, exist_ok=True)
    (folder / "obs.log").write_text(log)
    reports = Path.home() / "Library/Logs/DiagnosticReports"
    for _ in range(20):
        for path in reports.glob("OBS-*.ips"):
            try:
                report = json.loads(path.read_text().split("\n", 1)[1])
            except (OSError, IndexError, ValueError):
                continue  # ReportCrash may still be writing the report.
            if report.get("pid") == pid and report.get("procName") == "OBS":
                shutil.copy2(path, folder)
                return
        time.sleep(0.5)


def run_obs(root, cmd, cwd, env, data, label):
    log = data / f"obs-{label}.log"
    old = set((root / "logs").glob("*.txt"))
    with log.open("wb") as f:
        try:
            child = subprocess.Popen(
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
            )
            child.wait(timeout=300 if sys.platform == "darwin" else 180)
        except subprocess.TimeoutExpired:
            child.kill()
            child.wait()
            print(log.read_text(errors="replace")[-7000:], flush=True)
            raise
    text = log.read_text(errors="replace")
    for file in set((root / "logs").glob("*.txt")) - old:
        text += file.read_text(errors="replace")
    if (
        child.returncode
        or "[rehearsal] PASS" not in text
        or "[rehearsal] FAIL" in text
        or "Not all sources were cleared" in text
    ):
        if child.returncode and sys.platform == "darwin" and "PLATE_TEST_BUILD" in env:
            save_mac_crash(env["PLATE_TEST_BUILD"], label, child.pid, text)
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

        ids = [(row["id"], [c["id"] for c in row["choices"]]) for row in layers]
        if not launch:
            original = ids, stack["presets"]
        else:
            assert (ids, stack["presets"]) == original

    # A future configuration can be declined or reset. An ordinary
    # namesake with no matching private ownership marker must survive.
    write_profile(root)
    path = root / "basic/scenes/Rehearsal.json"
    clean = path.read_text()
    ids = ["ed552e30-a896-40f4-ab76-16dcd985e87" + str(i) for i in range(3)]
    for action in ("cancel", "conflict", "active", "unmarked", "reset"):
        sample = json.loads(clean)
        for i, name in enumerate(("First", "Second", "[Plate] Scene A")):
            marker = {"plate_bank": ids[i]} if i < 2 else {}
            sample["sources"].append(dict(sample["sources"][0], name=name, uuid=ids[i],
                                          private_settings=marker))
        if action == "active":
            sample["current_scene"] = sample["current_program_scene"] = "Second"
        if action == "conflict":
            item = dict(name="Second", source_uuid=ids[1], visible=False)
            sample["sources"].append(dict(id="scene", name="Archive", settings={"items": [item]}))
        payload = json.dumps(dict(version=999, sceneA=ids[0], sceneB=ids[2] if action == "unmarked" else ids[1]))
        sample["modules"] = {"plate": payload}
        path.write_text(json.dumps(sample))
        run_obs(root, cmd, cwd, dict(env, PLATE_RECOVERY=action), data, action)
        result = json.loads(path.read_text())
        scenes = {s["name"]: s for s in result["sources"]}
        assert "Rehearsal" in scenes and scenes["[Plate] Scene A"]["uuid"] == ids[2]
        reset = action in ("reset", "unmarked")
        assert ("First" in scenes) == (not reset)
        assert ("Second" in scenes) == (action != "reset")
        assert result["modules"].get("plate", "") == ("" if reset else payload)
        if action == "active":
            assert result["current_scene"] == "Second"
        if action == "conflict":
            item, = scenes["Archive"]["settings"]["items"]
            assert item["source_uuid"] == ids[1] and not item["visible"]

    for mode in ("direct", "copy"):
        os.environ["PLATE_SCENES"] = mode
        write_profile(root)
        run_obs(root, cmd, cwd, dict(env, PLATE_SCENES=mode), data, mode)
        settings = (root / "user.ini").read_text() + (root / "global.ini").read_text()
        assert "SceneDuplicationMode=true" in settings and "EditPropertiesMode=false" in settings
    os.environ["PLATE_SCENES"] = "references"

    # OBS loads absent plugin types as native placeholders. The input,
    # original settings and reference must survive another save and reload.
    sample = json.loads(path.read_text())
    stack = json.loads(sample["modules"]["plate"])
    source_id = "c155b0ef-5728-48db-9986-83f025fc138c"
    sample["sources"].append(dict(id="plate_absent_plugin", name="Offline input", uuid=source_id,
                                  settings={"keep": "unchanged"}))
    tile_id = "45bad8a6-9e18-4684-bd14-b3deb39721d4"
    bank = next(s for s in sample["sources"] if s["uuid"] == stack["sceneA"])
    bank["settings"]["items"] = [dict(name="Offline input", source_uuid=source_id, visible=False,
                                      private_settings={"plate_choice": tile_id})]
    tile = dict(name="Offline input", source=source_id, id=tile_id,
                frame=[0, 0, 1, 1, 0, 5, 0, 0, 0, 0, False, 0, 0, 0, 0, 0, 0, 0])
    stack["layers"] = [dict(id=ids[0], choices=[tile])]
    sample["modules"]["plate"] = json.dumps(stack)
    path.write_text(json.dumps(sample))
    for n in range(2):
        run_obs(root, cmd, cwd, dict(env, PLATE_PLACEHOLDER="1"), data, f"placeholder-{n}")
        result = json.loads(path.read_text())
        source, = [s for s in result["sources"] if s["uuid"] == source_id]
        assert source["settings"]["keep"] == "unchanged"
        restored = json.loads(result["modules"]["plate"])
        assert restored["layers"][0]["choices"][0]["id"] == tile_id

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
        for scene in [s for s in saved["sources"] if s["name"] in ("[Plate] Scene A", "[Plate] Scene B")]:
            refs = [i for i in scene["settings"]["items"] if i["name"] == name]
            assert len(refs) == 1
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
        assert [] in stack["presets"][-1]["layout"].values()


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
