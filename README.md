# Plate

Plate is a native layer switcher for OBS Studio. Choose a shot on each row, check the combined picture in Preview, then **Cut** or **Fade** the stack to Program. OBS handles capture, compositing, audio and output.

This is a review build. Rehearse in a separate scene collection before using it on air.

## First production

1. Keep one copy of each video input in an OBS scene, for example an inputs scene with a camera and a presentation feed. Keep an ordinary fallback scene. Plate never creates or switches your OBS scenes.
2. Open **Tools → Plate**. In **Build**, add layers from background to foreground. New layers appear at the top and draw over lower rows. Select a layer name to edit it.
3. **Source** links an existing OBS video input by UUID. **Image** imports a still. **Title** prepares a lower third. Each new graphic is a separate choice. Editing a title creates another choice, so the old one remains available.
4. Arrange Preview and **Cut** to set your initial Plate Program while its output is inactive. Use **Back to OBS**. In a new, dedicated OBS scene add **Sources → + → Plate Program** at canvas size. Route audio independently in OBS, for example through a global input or one existing audio source on this scene.
5. Select that scene in OBS when ready. Open Plate again and switch to **Live**. The status at the top indicates whether OBS has activated the Plate source. The Program monitor shows Plate's output before any additional OBS scene items, filters or transitions. It does not indicate whether OBS is streaming.
6. Choose thumbnails or **Off** to stage changes. Green **PVW** and red **PGM** can mark the same choice with different framing. **Reset Preview** restores Program selection, geometry and order. **Cut** commits immediately. **Fade** uses the adjacent duration. Both controls lock during a fade. You can stage the next shot while it runs.
7. **Back to OBS** stops monitor capture and leaves Plate Program running. Switch to your fallback scene in OBS to bypass Plate entirely. To uninstall, remove the Plate source from your dedicated scene, close OBS and remove the plugin files.

Plate never issues mute, stream or record commands. Its output is video-only. Audio embedded in a visual input needs its own OBS route if you want to hear it. Keep only one active route for each signal.

## Layouts

Save a layout in Build to capture visibility, selected choices and framing. Recall always targets Preview. A layer marked **Hold through layout changes** is excluded from new layouts and skipped on recall. Newly added layers absent from an older layout stay as staged. Use **Replace** to update a memory and **First** to move it to the front.

For a 16:9 production, create a background, camera and presentation layer. Save the following four layouts using the same two inputs. Add a held logo or lower third above them.

| Layout | Presentation | Camera |
| --- | --- | --- |
| Camera | Off | Full |
| Overlay | Full, with upstream transparency | Full |
| Presentation | Full | Off |
| Split | Left 75% | Right square |

Drag on Preview to move the selected frame or drag its lower right corner to resize. X, Y, W and H use percentages of the canvas. **Fit** preserves the whole picture. **Crop** fills and center-crops it. **Full** resets the frame. Layer order belongs to the stack and is staged separately from layout recall.

## Boundaries and storage

- A shared input remains live. External slides, camera changes, playback, filters and edits made in OBS source properties affect every use immediately. Plate changes only its own scene items. Do not delete or reconfigure a shared input on air. Missing or zero-size staged inputs block a Take. An existing source can still lose signal.
- Use existing OBS inputs for video media. Plate does not provide playback transport, device setup, multi-scene nesting, direct-to-air overlay buttons, arbitrary crop edges or HDR monitor calibration. Avoid sources that feed Plate back into itself. Set canvas size before building.
- The stack, layouts, Preview and Program are saved with the OBS scene collection. Back up the collection **and** the OBS configuration folder `plugin_config/plate/graphics`. Imported stills and rendered titles are immutable PNGs there. Removing a layer retains files on disk. The same collection shares one Plate Program across all uses of the source.
- The mixer builds a private scene for Preview, hands the completed scene to a private OBS Fade transition and rebuilds Preview. It keeps child inputs showing via auxiliary views, without adding them to the main audio mix. Sources requiring main-view activation may need separate configuration.
- The window samples a single 1152 × 405 texture at most ten times per second. It reads the previous sample on a later render callback, with two monitor images and up to eight rotating input thumbnails. Local graphics use cached alpha-trimmed thumbnails. These monitors can lag the actual OBS output.

## Install a review build

Download the appropriate artifact from a successful pull request workflow and unpack the inner zip. Close OBS before installation. The desktop packages use OBS's Qt runtime. No Qt libraries or test modules are installed.

| Platform | Files |
| --- | --- |
| macOS, Apple Silicon or Intel | Put `plate.plugin` in `~/Library/Application Support/obs-studio/plugins/`. The universal build is ad hoc signed and not notarized. |
| Windows x64 | Merge the package's `obs-plugins` directory into the OBS installation. The plugin is `obs-plugins/64bit/plate.dll`. |
| Native Linux x64 | Copy the installed `plate` folder to `~/.config/obs-studio/plugins/`. Flatpak is untested. |

## Development

Use CMake 3.22+, C++17, Qt 6 Widgets, libobs and obs-frontend-api. On Debian 13 install `cmake g++ make qt6-base-dev libobs-dev obs-studio obs-plugins libgl1-mesa-dri xvfb xauth python3 fonts-dejavu-core`.

```sh
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
ctest --test-dir build --output-on-failure
cmake --install build --prefix build/dist
xvfb-run -a -s '-screen 0 1640x1100x24' python3 tests/run.py
```

The Linux rehearsal creates a temporary OBS home and prints its path. An optional PNG argument supplies a dark camera still in place of a flat test color. The separate test module drives the actual Tools action and Qt controls, samples raw OBS output and a dedicated synthetic audio input, saves screenshots, closes OBS and launches it again. Never install `plate-test` in a regular profile.

[CI](.github/workflows/build.yml) prepares the desktop SDK using the OBS plugin template. It builds against Qt 6.8.3, packages the production module and runs the rehearsal against official OBS 31.1.0 and 33.0.3 archives in disposable hosted runners. Check the workflow results for each revision.

## License

[GPL-2.0-or-later](LICENSE). See [third-party notices](THIRD_PARTY.md).
