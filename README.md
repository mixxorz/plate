# Plate

Plate Mode turns the existing OBS Scenes and Sources docks into a layer switcher. Cue a layout in **Plate Layouts**, adjust individual shots in **Plate Layers**, and use OBS Studio Mode to take the finished picture. OBS draws Preview and Program and handles transforms, transitions, audio and outputs.

Review build. Rehearse with a separate scene collection before going on air.

## First use

1. Open **Tools → Plate Mode**. Confirm creation of **[Plate] Scene A** and **[Plate] Scene B** in the current collection. Plate Layers and Plate Layouts occupy the existing Sources and Scenes docks. Use the Docks menu to show either dock.
2. Choose **Add layer**, then hover over the empty space in the layer and click **+**. Create an OBS input or choose **Add existing source…**. You can also drop images or videos onto OBS. Files stay linked to their original paths.
3. Click a tile to select it. Shift-click adds or removes a tile in the same layer. **Clear** hides that layer. Higher layers and tiles further right draw on top.
4. Choose **Save layout**. A layout remembers the selection in every layer, including empty ones. Open its menu to rename or replace it.
5. Turn off **Tools → Plate Mode** to return to the native docks. Your other scenes remain available. Closing a dock leaves Plate Mode on. Plate starts off after restart or a collection change.

### Switching

In **Studio Mode**, adding a source or cueing a tile or layout brings the Plate composition into Preview. Set position, scale and crop on the native canvas or use **Edit Transform…** on a visible tile. Use the OBS transition controls to take the picture. Green outlines indicate Preview and red indicates Program, including tiles on both.

With **Swap Preview/Output Scenes** on, OBS returns the previous Program to Preview. With Swap off, Preview keeps the picture just taken. When Swap returns an ordinary scene, the next Plate cue builds on the live Plate picture. A canceled T-bar move keeps the staged picture.

**With Studio Mode off, clicks switch live.** Plate uses the transition and duration selected in OBS. Another selection finishes the current transition and starts the next. Adding sources alone leaves Program unchanged. Deleting, regrouping or reordering visible tiles can switch live. Native canvas edits apply immediately. Only red tallies appear.

Plate requires **Duplicate Scene** on and **Duplicate Sources** off in Studio Mode. Plate applies these preferences through OBS when Studio Mode is available. Changing either setting through OBS refreshes the Program snapshot from the public scene, so configure Plate before going on air. The settings persist. Choosing an incompatible setting prompts you to turn Plate Mode off. With compatible settings, enabling Plate alone leaves the monitors unchanged.

## Tiles, groups and layouts

A tile pairs an OBS input with its own framing. **Duplicate tile…** shares the source with independent framing. A layout stores tile selections. Reframing a tile changes its future recalls. In Studio Mode, Program keeps the previous framing until a Take.

- Right-click the grip to collapse a layer, set its dock color or choose **Ignore this layer on layout changes**. Save and Replace capture ignored layers too. Recall skips ignored layers and layers added after the layout was saved. A saved empty selection clears its layer. A layout with no participating layers has no effect.
- Select tiles in one layer and choose **Group tiles…**. Click or Shift-click the group as a unit. Drop tiles on the center of a closed group to append them on the right. Drop at either edge to reorder. Expand the group to insert between members or edit individual tiles. Grouping any active member activates the whole group in the editable picture. Earlier layouts selecting any member recall the whole group. A pre-existing Studio Program can retain a partial picture until the next Take. The group outline represents the full group.
- Drag grips to reorder layers. Drag tiles or layouts to rearrange them. Drag from unused space for marquee selection. Ctrl-click (Command-click on Mac) toggles edit selection. Shift-click selects a range in Layouts. Ctrl+Shift-click adds a range in Layers. Escape deselects. The slider adjusts tile size.
- Delete or Backspace removes the edit selection after confirmation. Removing a layout leaves the composition unchanged. Removing a tile drops its saved selections. If that leaves a saved layer empty, recalling it clears the layer unless ignored. A dim tile with a red trash icon stays visible while live. After it leaves Program, it also disappears from swapped Preview. A live layer cannot be removed. Empty off-air layers are removed immediately.
- Plate changes have no separate undo history. OBS handles native canvas undo.

## Sources and audio

- **Properties**, **Filters**, **Interact**, playback and external signals affect the shared input. Plate warns before opening shared controls for a live source in Studio Mode. Native OBS controls remain independent. Prepare new graphics with separate Image or Text sources.
- Use **Settings → Audio** for always-on devices. Global devices are omitted from **Add existing source…**. A mic confined to your old scene will stop when you switch away. Keep one route per signal.
- Audio-only tiles show a speaker. Audio follows visible Program tiles, including sound from video inputs. Use the OBS mixer for levels, mute, tracks and monitoring. These apply to all uses of that input. Meters show source peaks before mixer gain. Gray indicates mute. A meter can move off air.
- A single 1152 × 81 texture samples up to eight rotating video thumbnails at most five times per second while Layers is visible. Reused inputs share samples. Check filters and special blend modes on the OBS monitor.

## Ownership and recovery

Plate manages its two scenes exclusively. Add sources through Plate. When preparing a managed scene off air, Plate removes unexpected scene items, restores missing references to existing inputs and preserves separate tiles sharing an input. It never deletes the original file or edits the contents of ordinary scenes. Deleting an OBS input removes its tiles. Missing media and unavailable plugins use native OBS recovery.

Plate stores settings with the scene collection. Back up the collection and external files before upgrading. Unsupported earlier test formats open recovery. **Cancel** keeps the data. **Check for updates** queries the latest published GitHub release and offers a compatible installer when available. **Reset Plate** requires confirmation and removes Plate data and verified managed scenes in this collection. Switch away from managed scenes before resetting.

The OBS frontend API does not expose dock replacement or setters for the two duplication preferences. Plate covers the built-in Qt dock contents and uses the native Studio Mode menu actions. It checks for the expected controls before enabling editing.

## Install a review build

Close OBS and back up your collection. Download the installer artifact for your platform from a successful PR run and extract it. Reopen OBS after installation and check **Tools → Plate Mode**. The installers are unsigned review builds. The Universal Mac plugin has an ad hoc signature only. There is no notarization or verified publisher. If system policy blocks a build, wait for a signed release.

**macOS** (Apple Silicon and Intel). Open `plate-macos.pkg` for the current user. It replaces the manual ZIP bundle in `~/Library/Application Support/obs-studio/plugins/plate.plugin`. To remove Plate, quit OBS and move only that bundle to the Trash. The manual ZIP contains the same bundle. No system-wide installation is needed.

**Windows x64** (installed OBS). Run `plate-windows-x64-setup.exe` as administrator and select the OBS folder containing `bin\64bit\obs64.exe`. Setup replaces the old manual `obs-plugins\64bit\plate.dll` in that folder. It installs one shared copy for all users under `%ProgramData%\obs-studio\plugins\plate`. OBS 33 uses `plate.dll` directly. OBS 31.1 and 32 use `bin\64bit\plate.dll`. Run setup again when switching between these versions. To uninstall, remove **Plate for OBS Studio** from Windows Installed apps.

**Portable Windows** (including `--portable`). Use the manual Windows ZIP instead. Copy `obs-plugins/64bit/plate.dll` into the same relative location in that OBS folder. Delete only that file to uninstall. For multiple installations, check other OBS folders for old manual copies. Setup only migrates the selected installation and the shared plugin folder.

**Native Linux x64**. Copy the installed `plate` folder to `~/.config/obs-studio/plugins/`. Flatpak is untested.

Keep scenes, profiles and `plugin_config/plate` when removing the plugin. The manual packages include the matching source archive, license and notices. No package includes Qt or the test module. See the [OBS plugins guide](https://obsproject.com/kb/plugins-guide) and the [OBS 33 Windows loader](https://github.com/obsproject/obs-studio/blob/33.0.3/frontend/plugin-manager/PluginModuleLoader_Windows.cpp) for the path change.

## Development

Use CMake 3.22+, C++17, Qt 6 Widgets and Network, libobs and obs-frontend-api. On Debian 13 install `cmake g++ make qt6-base-dev qt6-svg-plugins libobs-dev obs-studio obs-plugins libgl1-mesa-dri xvfb xauth ffmpeg xdotool python3 fonts-dejavu-core`.

```sh
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
ctest --test-dir build --output-on-failure
cmake --install build --prefix build/dist
xvfb-run -a -s '-screen 0 1920x1080x24' python3 tests/run.py
```

The Linux rehearsal creates a temporary OBS home and prints its path. An optional PNG argument supplies a dark camera still in place of a flat test color. The separate test module drives Tools → Plate Mode, Docks menu actions, Qt controls and native transitions, samples raw OBS output and a dedicated synthetic audio input, checks the staged canvas tiles against delivered frames, saves screenshots, closes OBS and launches it again. The tests exercise scene repair, configuration recovery, Studio Mode preferences, rapid live switches, Swap and T-bar cancellation. Linux also uses real pointer events and a recorded clip with audio. Never install `plate-test` in a regular profile.

[CI](.github/workflows/build.yml) prepares the desktop SDK using the OBS plugin template. It builds against Qt 6.8.3, packages the production module and runs the rehearsal against official OBS 31.1.0 and 33.0.3 archives in disposable hosted runners. An additional OBS 32.0.4 smoke test covers the legacy loader. Check the workflow results for each revision.

## License

[GPL-2.0-or-later](LICENSE). See [third-party notices](THIRD_PARTY.md).
