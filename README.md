# Plate

Plate Mode turns the existing OBS Scenes and Sources docks into a layer switcher. Cue a layout in **Plate Layouts**, adjust individual shots in **Plate Layers**, and use OBS Studio Mode to take the finished picture. OBS draws Preview and Program and handles transforms, transitions, audio and outputs.

Review build. Rehearse with a separate scene collection before going on air.

## Choose how to switch

**Studio Mode** stages edits in Preview. Use OBS to take them together. This is the workflow below.

**With Studio Mode off, clicks switch live.** Choose a transition and duration in OBS. Setup and adding tiles leave the current scene on air. Click a shot, group, Clear or a layout to switch the whole picture. Changes to visible stacking or deleting a visible tile switch live too. Canvas edits are immediately live. Save and update layouts from Program. Only red tallies appear. Wait for the transition to finish before clicking again. Plate ignores clicks during a transition.

Entering Studio Mode starts from the live Plate picture. Leaving it keeps Program and discards staged edits to the picture. Switching Plate Mode itself never takes a scene.

## First production

1. Choose a regular OBS scene as your fallback. Keep always-on audio on a global OBS input or a visible held layer. A mic confined to your old scene will stop when you switch away. Keep one route per signal.
2. Enable **Studio Mode** with **Duplicate Scene** enabled. Leave **Duplicate Sources** off to share devices and keep one source identity. After changing this option, restart OBS so the saved settings match. Show **Scenes** and **Sources** in the Docks menu. Choose **Tools → Plate Mode**. Scenes becomes **Plate Layouts** and Sources becomes **Plate Layers**. Widen Sources if needed.
3. Click **Set Up Plate** in Layers. Plate adds two ordinary scenes, selects one in Preview and manages the pair automatically. Their names appear above the monitors. Leave their contents and transition settings under Plate’s control.
4. Drop an image or movie on Preview to create a layer, or on a layer to add a tile. Click **Add Layer** to insert an empty lane immediately. Hover over the space after the last tile and click **Add Source**. Scroll right if the lane is full. Pick an installed audio or video input, give it a name and set it up in OBS Properties. **Add Existing Source** reuses a source by UUID. New layers go on top.
5. Click a shot to show it alone in its lane. **Shift-click** to show or hide individual shots together. The rightmost visible tile draws on top within its lane. Drag the handles, Alt-drag (Option on Mac) to crop or use **Edit Transform**. The first tile, **Clear**, hides that layer in Preview. Choose any shot to show it again. Right-click a shot for its options. Prepare as many changes as needed.
6. Use the native **Transition**, **Cut** or **Fade** buttons. Plate locks the destination during the transition. With **Swap Preview/Output Scenes** enabled, the previous Program becomes Preview. If that’s an ordinary scene, use **Start Plate Preview** to resume editing. With swap off, Preview keeps the composition you just took. For a regular scene, turn off **Tools → Plate Mode**, select it in Scenes and use the native transition. Closing a dock does not change Program.

Widen **Plate Layouts** to arrange presets side by side. Narrow it to stack them. Drag layouts to reorder them. Shift-click extends a range in Layouts. To select a group, drag from a gap or unused space, then drag one selected name to move the group. Delete or Backspace asks once and removes only the selected layouts. The current picture and audio stay unchanged.

Right-click the six-dot grip and choose **Collapse Layer** or **Expand Layer**. With keyboard focus on the grip, press Shift+F10 or Space. The staged and live shots remain visible by name. The **Thumbnails** slider adjusts thumbnails across the dock. Both preferences are saved with the scene collection and leave Preview and Program unchanged.

Drag the **grip** up or down to change the stacking order in Preview. The top layer draws last. Drag a tile to reorder it or move it to another expanded layer. Release outside the dock to cancel.

Drag from empty space to select a group for editing. Ctrl-click (Command-click on Mac) toggles individual highlights in either dock. In Layers, Ctrl+Shift-click (Command+Shift-click on Mac) adds a range. These gestures leave Preview and Program alone. Press Escape to deselect.

Select tiles in one lane, right-click and choose **Group Tiles**. Click the group tile to cue all members. Shift-click toggles them together. Open the chevron to edit individual tiles. A dashed outline means only some members are visible on a bus. Existing layouts retain their exact selections. Grouping A and C around B keeps B between them in the picture until you drag the group together. Right-click the group tile to rename or ungroup it. Right-click the lane grip for **Layer Color**. The tint only appears in the dock.

Drag a selection to move the group in reading order. Visible tiles stay visible and saved choices follow the tiles to their new lane. The destination’s Hold setting applies on recall. Reordering visible tiles changes their stacking in Preview. Program keeps its original picture and the red outlines follow the live tiles. Swap can return an earlier stacking order to Preview. Take it back as is, or cue the lane again to use the current tile order.

Delete or Backspace in Layers asks once to remove the selection. Plate removes the tiles from Preview and clears their selections in saved layouts. Other uses of the same OBS input stay intact. Program keeps its picture and audio until you transition.

A **Removed** label shows where a deleted tile is still on air or has returned to Preview after a swap. You can take that picture back. Choose another tile, click **Clear** or recall a layout that includes that layer to replace it in Preview. Removing an entire layer still requires taking it off Program first.

Green outlines mean Preview only. Red means Program, including a shot used on both sides. A tile shows its own staged framing on the whole canvas. A camera can be full-screen on Program and cropped in Preview. Hover over a clipped tile label to see its full name. Inspect the OBS monitors before transitioning.

## Switching editors

Use **Tools → Plate Mode** again to return to OBS. The switch keeps the same dock positions and visibility. Hidden docks stay hidden. Switching editors leaves the current video output alone. Plate starts off after restart or a scene collection change. While off, Plate stops monitoring, locking and synchronizing the scenes. Closing a dock alone leaves Plate Mode on.

Enabling Plate reads the current items. If Preview is outside Plate or on the Program bank, **Start Plate Preview** selects the other bank. Rehearse in Studio Mode with a separate Preview. Changes made directly to a live scene outside Studio Mode can go straight to air.

- Native visibility and transforms in the staged bank are read back into Plate. Use Plate to add or remove managed choices. Resolve a conflict in OBS before taking. Plate cannot block an independent OBS transition.
- A unique native OBS input added directly to the off-air Plate scene stays independent of layouts. This includes media added with Plate Mode off. Their native audio follows OBS, so avoid a second audio route for the same media. With swap off, Plate references the same input in the next Preview with its visibility, framing and stacking position. If an older collection has an input only on Program, **Restore in Preview** adds the missing reference without replacing existing Preview items. Manage native inputs in OBS with Plate Mode off. To remove it, clear it from both banks while working off air. Plate never prunes unmatched native inputs.
- Nested scenes, native OBS groups, submixes and repeated native references can’t be safely matched this way. They pause Plate editing. Use Plate tiles for multiple framings of the same input. For a one-off setup, use an ordinary OBS scene.
- OBS has no public API for replacing built-in dock contents. Plate checks for the Qt docks named `scenesDock` and `sourcesDock`, then covers their original contents without replacing the widgets. If either dock is unavailable, Plate Mode stays off.

## Tiles and layouts

A **tile** pairs an OBS input with its own position, size, crop and other scene item settings. Right-click it and choose **Duplicate Tile** for another framing of the same input. Rename either tile without renaming the source. Editing a tile in Preview updates every layout that selects it. The picture already on Program stays as it was until the next transition.

A **layout** remembers all visible tiles in each participating layer, including an empty selection. Choose **Save Layout** to name the current selection. Click a layout to cue it in Preview. Use **⋮** beside its name to update it from Preview, rename or remove it. Outlines compare saved selections, so several layouts may match. Reordering layers changes the stack for every layout.

New layers participate by default. Right-click the grip and check **Hold Across Layouts** for overlays that should stay put. Recall skips held layers and any layer absent when the layout was saved. Older collections keep their participation settings. If all layers are held, uncheck **Hold Across Layouts** on at least one populated layer to save a layout.

For example, save **Camera** with a full camera and the slides layer hidden. Duplicate the camera tile as **Inset** and the slides tile as **Small slides**. Position them in OBS Preview and save **Split**. Switching layouts now selects two framings of the same inputs. When upgrading, distinct framings saved by older layouts become separate reusable tiles.

Use OBS Image or Text for graphics. Create a new source to prepare a replacement safely. Dropped files stay linked to their original paths. Removing a layer leaves its files on disk. Native Undo covers canvas edits. Plate metadata changes have no undo history.

## Boundaries and recovery

- Studio Mode stages item edits. Source properties, filters, playback, interaction and external feeds can change every use immediately. Plate warns before opening shared controls. The native OBS toolbar, hotkeys and other plugins remain independent. Avoid editing active inputs or changing Studio Mode options on air.
- Keep always-on devices in **Settings → Audio**. They stay independent of Plate and are omitted from **Add Existing Source**. Avoid opening the same device again as a new input.
- For switchable sound, choose an audio input under **Add Source** or reuse a non-global input. Audio-only tiles show a speaker. Shift-click to add sound alongside a picture. Cue it or **Clear** in Preview, then transition. Layouts can recall these choices just like video. Adjust levels, mute and monitoring in the OBS Audio Mixer.
- Thumbnail meters show the source’s input peaks before mixer gain. Gray bars indicate mute. A meter can move off air if OBS is receiving samples. Check Program tallies and the OBS mixer for routing.
- Dropped files, new inputs and **Add Existing Source** use OBS audio. A visible Program item carries the input’s audio according to its mixer settings. Hiding its last use on Program takes that route off air. **Duplicate Tile** shares the same input. Mute, volume, monitoring, track assignments and playback are shared immediately across every use. Plate never changes them. Avoid capturing the same signal through two different inputs.
- Older video-only tiles keep their routing, including when duplicated. To use native audio, choose **Add Existing Source** and stage a new tile. Check for a separate audio route before taking it.
- Plate checks actual transition sources and pauses editing during transitions. Studio Mode requires a separate Program snapshot. Use ordinary OBS scenes for fallback. Avoid nested scenes, feedback loops and untested source clones. Set canvas size first.
- Back up before upgrading. Older builds cannot read the new multi-selection format. The stack, layouts, item settings and source IDs travel with the OBS collection. Copy external media separately. Back up `plugin_config/plate/graphics` with the collection for stills and lower thirds created in earlier builds. Existing PNG tiles keep their files and support OBS Image Properties and Filters. Missing graphics are listed in the docks. Restore the folder and reload. On upgrade from an earlier review, use a backup, switch to a regular scene and choose **Set Up Plate**. Plate converts percentage boxes to canvas coordinates and preserves layout participation. Retire the old output scenes manually after checking the new ones.
- A single 1152 × 81 texture samples up to eight rotating video thumbnails at most five times per second while Layers is visible. Reused inputs share samples. Plate uses OBS item matrices for placement. Group thumbnails composite the child tiles. Check filters and special blend modes against the actual background on the OBS monitor.

## Install a review build

Close OBS and back up your collection. Download the installer artifact for your platform from a successful PR run and extract it. Reopen OBS after installation and check **Tools → Plate Mode**. The installers are unsigned review builds. The Universal Mac plugin has an ad hoc signature only. There is no notarization or verified publisher. If system policy blocks a build, wait for a signed release.

**macOS** (Apple Silicon and Intel). Open `plate-macos.pkg` for the current user. It replaces the manual ZIP bundle in `~/Library/Application Support/obs-studio/plugins/plate.plugin`. To remove Plate, quit OBS and move only that bundle to the Trash. The manual ZIP contains the same bundle. No system-wide installation is needed.

**Windows x64** (installed OBS). Run `plate-windows-x64-setup.exe` as administrator and select the OBS folder containing `bin\64bit\obs64.exe`. Setup replaces the old manual `obs-plugins\64bit\plate.dll` in that folder. It installs one shared copy for all users under `%ProgramData%\obs-studio\plugins\plate`. OBS 33 uses `plate.dll` directly. OBS 31.1 and 32 use `bin\64bit\plate.dll`. Run setup again when switching between these versions. To uninstall, remove **Plate for OBS Studio** from Windows Installed apps.

**Portable Windows** (including `--portable`). Use the manual Windows ZIP instead. Copy `obs-plugins/64bit/plate.dll` into the same relative location in that OBS folder. Delete only that file to uninstall. For multiple installations, check other OBS folders for old manual copies. Setup only migrates the selected installation and the shared plugin folder.

**Native Linux x64**. Copy the installed `plate` folder to `~/.config/obs-studio/plugins/`. Flatpak is untested.

Keep scenes, profiles and `plugin_config/plate` when removing the plugin. The manual packages include the matching source archive, license and notices. No package includes Qt or the test module. See the [OBS plugins guide](https://obsproject.com/kb/plugins-guide) and the [OBS 33 Windows loader](https://github.com/obsproject/obs-studio/blob/33.0.3/frontend/plugin-manager/PluginModuleLoader_Windows.cpp) for the path change.

## Development

Use CMake 3.22+, C++17, Qt 6 Widgets, libobs and obs-frontend-api. On Debian 13 install `cmake g++ make qt6-base-dev qt6-svg-plugins libobs-dev obs-studio obs-plugins libgl1-mesa-dri xvfb xauth ffmpeg xdotool python3 fonts-dejavu-core`.

```sh
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
ctest --test-dir build --output-on-failure
cmake --install build --prefix build/dist
xvfb-run -a -s '-screen 0 1920x1080x24' python3 tests/run.py
```

The Linux rehearsal creates a temporary OBS home and prints its path. An optional PNG argument supplies a dark camera still in place of a flat test color. The separate test module drives Tools → Plate Mode, Docks menu actions, Qt controls and native transitions, samples raw OBS output and a dedicated synthetic audio input, checks the staged canvas tiles against delivered frames, saves screenshots, closes OBS and launches it again. Linux also tests a title and still in fresh configurations with and without the graphics directory. Linux uses real pointer events and an audio-bearing test clip, and checks refusal with scene duplication disabled or source duplication enabled. Never install `plate-test` in a regular profile.

[CI](.github/workflows/build.yml) prepares the desktop SDK using the OBS plugin template. It builds against Qt 6.8.3, packages the production module and runs the rehearsal against official OBS 31.1.0 and 33.0.3 archives in disposable hosted runners. An additional OBS 32.0.4 smoke test covers the legacy loader. Check the workflow results for each revision.

## License

[GPL-2.0-or-later](LICENSE). See [third-party notices](THIRD_PARTY.md).
