# Plate

Plate adds two optional docks to OBS Studio. Start in **Plate Layouts** to cue a saved shot. Use **Plate Layers** to change individual video, image or title choices. Use OBS Studio Mode to see Preview and Program and OBS’s own Transition, Cut or Fade controls to take the shot.

This is a review build. Rehearse in a separate scene collection before using it on air.

## First production

1. Keep your regular scenes as a fallback. Put the inputs you want to reuse in an OBS scene. Route audio independently, for example through a single global OBS audio input. Audio exclusive to another scene will drop when OBS switches away from it.
2. Enable **Studio Mode**. Open **Docks → Plate Layouts** and **Docks → Plate Layers**. Drag either dock into the OBS layout or float it. Opening a dock leaves the production untouched.
3. In Plate Layers choose **Create Plate Scenes**. This adds two video-only scenes, Plate A and Plate B, to this collection and selects one in Preview. Leave their locked items intact. Keep all original inputs in OBS.
4. Choose **Add Layer**. Use the **⋮** menu beside the layer name for **Add Existing Source**, **Import Image**, **New Lower Third** or **Edit Transform**. You can also right-click a choice. New layers appear above older layers. Reorder from the layer menu. Every imported still or new title is a separate choice, even when revising the current title.
5. Click a shot to select it. Use the eye beside a layer to hide it or show its last choice. Plate selects the available staging scene in native Preview. Combine several changes before transitioning. A green outline means Preview only. Red means Program, including choices used on both sides. Hover to check both states. A shared camera can be full-screen on Program while its tile shows the staged crop. Check the actual OBS picture before taking it.
6. Use OBS’s native transition controls. Plate pauses editing during a transition. OBS can swap the previous shot back into Preview. The first Plate edit after a Take starts from the shot just taken, so held overlays carry forward. A normal OBS transition without a Plate edit takes whatever is in OBS Preview.
7. Close either dock at any time. To bypass Plate, select and transition to a regular scene. Outside Studio Mode the docks disable staging. OBS’s regular scene list and shortcuts still switch Program in that mode. To uninstall, switch to a fallback scene, remove the Plate scenes, close OBS and remove the plugin files.

Plate never issues a Program switch, mute, stream or record command. Its scenes carry video only. Keep one active audio route per signal. OBS transitions, scene hotkeys, other plugins and external controllers remain under their own control.

## Layouts

New layers are independent. In **Plate Layers**, open **⋮ → Include in Layouts** for each layer you want a layout to control. Leave it unchecked for graphics that should stay as staged. Earlier collections retain their existing choices.

Choose **Save Layout** to remember the included layers’ visibility, source, position, size and crop. Click a layout to stage it. Right-click to replace, move to the top or remove it. A layer must be included and present in the saved layout to change on recall. Order belongs to the layer stack. Save is disabled until you include a layer. Layouts with no included layers are inactive and show no tallies. Outlines reflect matches on the included layers saved in each layout. Several layouts can match if their differences are excluded.

For a 16:9 show, add a background, camera and presentation in that order. Enable **Include in Layouts** on those three layers. Save these four layouts using the same two inputs. Add a logo or lower third above them and leave it independent.

| Layout | Presentation | Camera |
| --- | --- | --- |
| Camera | Off | Full |
| Overlay | Full, with upstream transparency | Full |
| Presentation | Full | Off |
| Split | Left 75% | Right Square |

Each shot tile shows that choice alone on the full canvas, including its placement and crop for the next edit. The checkerboard marks transparent areas. Read the title or still name alongside small graphics. Layout recalls and transform changes reframe the tiles.

**Edit Transform** uses percentages of the canvas. The picture fits inside the frame by default. **Center crop to fill** preserves aspect ratio while clipping the edges.

## Boundaries and storage

- External feeds stay live. Changes to playback, filters or OBS source properties affect every use immediately. The docks stage composition changes and locally imported graphics. Never remove or edit shared sources on air. OBS controls transitions and can take even an empty or missing source.
- Use existing OBS inputs for video media. Playback transport, arbitrary crop edges, direct overlay transitions and nested scene choices are outside this version. Set canvas size first. Avoid sources that feed Plate back into itself.
- The stack, layouts and both shots are saved with the OBS scene collection. Back up the collection and the OBS configuration folder `plugin_config/plate/graphics`. Imported stills and rendered titles are immutable PNGs there. If they are missing on another computer, the docks list them. Restore the folder and reload the collection before going live. Removing a layer retains files on disk. When upgrading from the earlier review, use a copy of your collection. Its Plate Program item represents side A. Retire that item after moving to the two dedicated scenes.
- Each Plate scene renders its own private libobs scene. Inputs are shared by UUID and kept showing without routing child audio to the main mix. Devices that require main-view activation may need independent configuration. The docks check the actual transition graph, including private Studio Mode copies, before publishing changes to the off-air side. They cannot prevent unrelated callers from issuing competing OBS switches.
- While Layers is visible, a single 1152 × 81 texture samples up to eight rotating input thumbnails at most five times per second. Repeated uses share an input sample. Unchanged samples skip repainting and local graphics use cached thumbnails. OBS alone draws the two full monitors.

## Install a review build

Download the appropriate artifact from a successful pull request workflow and unpack the inner zip. Close OBS before installation. The desktop packages use OBS's Qt runtime. No Qt libraries or test modules are installed.

| Platform | Files |
| --- | --- |
| macOS, Apple Silicon or Intel | Put `plate.plugin` in `~/Library/Application Support/obs-studio/plugins/`. The universal build is ad hoc signed and not notarized. |
| Windows x64 | Merge the package's `obs-plugins` directory into the OBS installation. The plugin is `obs-plugins/64bit/plate.dll`. |
| Native Linux x64 | Copy the installed `plate` folder to `~/.config/obs-studio/plugins/`. Flatpak is untested. |

## Development

Use CMake 3.22+, C++17, Qt 6 Widgets, libobs and obs-frontend-api. On Debian 13 install `cmake g++ make qt6-base-dev qt6-svg-plugins libobs-dev obs-studio obs-plugins libgl1-mesa-dri xvfb xauth python3 fonts-dejavu-core`.

```sh
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
ctest --test-dir build --output-on-failure
cmake --install build --prefix build/dist
xvfb-run -a -s '-screen 0 1920x1080x24' python3 tests/run.py
```

The Linux rehearsal creates a temporary OBS home and prints its path. An optional PNG argument supplies a dark camera still in place of a flat test color. The separate test module drives the Docks menu actions, Qt controls and native transitions, samples raw OBS output and a dedicated synthetic audio input, checks the staged canvas tiles against delivered frames, saves screenshots, closes OBS and launches it again. Linux also tests a title and still in fresh configurations with and without the graphics directory. Set `PLATE_SCENES=copy` for duplicate sources or `PLATE_SCENES=direct` for scene duplication and swap off. Never install `plate-test` in a regular profile.

[CI](.github/workflows/build.yml) prepares the desktop SDK using the OBS plugin template. It builds against Qt 6.8.3, packages the production module and runs the rehearsal against official OBS 31.1.0 and 33.0.3 archives in disposable hosted runners. Check the workflow results for each revision.

## License

[GPL-2.0-or-later](LICENSE). See [third-party notices](THIRD_PARTY.md).
