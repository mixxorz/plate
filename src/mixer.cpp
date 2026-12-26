#include "mixer.hpp"
#include <QDir>
#include <QPainter>
#include <QSaveFile>
#include <mutex>
#include <obs-frontend-api.h>
#include <obs-module.h>

namespace plate {
namespace {
// The renderer only borrows a strong reference. No Qt UI calls or locks while rendering.
std::mutex outputMutex;
constexpr const char *ids[] = {"plate_output", "plate_output_b"};
OBSSource current[2];
void publish(int index, obs_source_t *source) {
    std::lock_guard guard(outputMutex);
    current[index] = source;
}
int bank(obs_source_t *s) {
    for (int i = 0; i < 2; ++i)
        if (qstrcmp(obs_source_get_unversioned_id(s), ids[i]) == 0)
            return i;
    return -1;
}
void render(void *data, gs_effect_t *) {
    OBSSource ref;
    {
        std::lock_guard guard(outputMutex);
        ref = current[bank(static_cast<obs_source_t *>(data))];
    }
    // A third-party clone or filter can point back at Plate indirectly.
    static thread_local bool rendering = false;
    if (ref && !rendering) {
        rendering = true;
        obs_source_video_render(ref);
        rendering = false;
    }
}
QString graphicsPath() {
    char *path = obs_module_config_path("graphics");
    auto dir = QString::fromUtf8(path);
    bfree(path);
    return dir;
}
QString file(const Choice &c) { return graphicsPath() + "/" + c.id + ".png"; }
} // namespace
QSize canvas() {
    obs_video_info v{};
    obs_get_video_info(&v);
    return {int(v.base_width), int(v.base_height)};
}
void registerOutput() {
    obs_source_info info{};
    info.id = ids[0];
    info.type = OBS_SOURCE_TYPE_INPUT;
    info.output_flags =
        OBS_SOURCE_VIDEO | OBS_SOURCE_CUSTOM_DRAW | OBS_SOURCE_DO_NOT_DUPLICATE | OBS_SOURCE_CAP_DISABLED;
    info.get_name = [](void *) { return "Plate A"; };
    info.create = [](obs_data_t *, obs_source_t *s) -> void * { return s; };
    info.destroy = [](void *) {};
    info.get_width = [](void *) { return uint32_t(canvas().width()); };
    info.get_height = [](void *) { return uint32_t(canvas().height()); };
    info.video_render = render;
    obs_register_source(&info);
    info.id = ids[1];
    info.get_name = [](void *) { return "Plate B"; };
    obs_register_source(&info);
}
bool supported(obs_source_t *s) {
    if (!s || obs_source_removed(s) || obs_source_get_type(s) != OBS_SOURCE_TYPE_INPUT)
        return false;
    const auto flags = obs_source_get_output_flags(s);
    return (flags & OBS_SOURCE_VIDEO) && !(flags & OBS_SOURCE_COMPOSITE) && bank(s) < 0;
}
bool storeGraphic(const Choice &c, const QImage &image) {
    if (image.isNull() || !QDir().mkpath(graphicsPath()))
        return false;
    QSaveFile f(file(c));
    return f.open(QIODevice::WriteOnly) && image.save(&f, "PNG") && f.commit();
}
// Keep transparent margins. They determine the position of titles and logos.
QImage graphicTile(const Choice &c) {
    QImage image(file(c));
    if (image.isNull())
        return {};
    return image.scaled(320, 320, Qt::KeepAspectRatio, Qt::SmoothTransformation);
}
QImage nameplate(const Choice &c) {
    QImage image(1920, 1080, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    QPainter p(&image);
    QFont name, sub;
    name.setPixelSize(48);
    name.setBold(true);
    sub.setPixelSize(30);
    QFontMetrics a(name), b(sub);
    int w = qBound(456, qMax(a.horizontalAdvance(c.name), b.horizontalAdvance(c.subtitle)) + 100, 1600);
    int h = c.subtitle.isEmpty() ? 100 : 146;
    int y = 990 - h;
    p.fillRect(96, y, w, h, QColor(14, 22, 33, 242));
    p.fillRect(96, y, 10, h, QColor("#65e6cb"));
    p.setFont(name);
    p.setPen(Qt::white);
    p.drawText(142, y + 66, a.elidedText(c.name, Qt::ElideRight, w - 82));
    p.setFont(sub);
    p.setPen(QColor("#acced7"));
    p.drawText(144, y + 111, b.elidedText(c.subtitle, Qt::ElideRight, w - 82));
    return image;
}

Mixer::~Mixer() {
    for (int i = 0; i < 2; ++i) {
        publish(i, nullptr);
        if (buses[i])
            obs_source_dec_showing(obs_scene_get_source(buses[i]));
    }
}
OBSSource Mixer::resolve(const Choice &c) {
    if (!c.source.isEmpty()) {
        OBSSourceAutoRelease input = obs_get_source_by_uuid(c.source.toUtf8());
        return supported(input) ? OBSSource(input.Get()) : OBSSource();
    }
    if (inputs.value(c.id))
        return inputs.value(c.id);
    if (!QFile::exists(file(c)))
        return {};
    OBSDataAutoRelease settings = obs_data_create();
    obs_data_set_string(settings, "file", file(c).toUtf8());
    OBSSourceAutoRelease graphic = obs_source_create_private("image_source", c.name.toUtf8(), settings);
    return graphic.Get();
}
static void frame(obs_sceneitem_t *item, const Cue &cue, QSize size) {
    auto box = cue.box;
    vec2 pos, bounds;
    vec2_set(&pos, box.x() * size.width() / 100., box.y() * size.height() / 100.);
    vec2_set(&bounds, box.width() * size.width() / 100., box.height() * size.height() / 100.);
    obs_sceneitem_defer_update_begin(item);
    obs_sceneitem_set_alignment(item, OBS_ALIGN_LEFT | OBS_ALIGN_TOP);
    obs_sceneitem_set_pos(item, &pos);
    obs_sceneitem_set_bounds(item, &bounds);
    obs_sceneitem_set_bounds_alignment(item, OBS_ALIGN_CENTER);
    obs_sceneitem_set_bounds_type(item, cue.fill ? OBS_BOUNDS_SCALE_OUTER : OBS_BOUNDS_SCALE_INNER);
    obs_sceneitem_set_bounds_crop(item, cue.fill);
    obs_sceneitem_defer_update_end(item);
}

void Mixer::compose(int index, const Layout &layout, const QStringList &order) {
    OBSSceneAutoRelease scene = obs_scene_create_private("Plate composition");
    auto size = canvas();
    for (auto it = order.crbegin(); it != order.crend(); ++it) {
        const auto cue = layout.value(*it);
        if (!cue.visible)
            continue;
        auto src = inputs.value(cue.choice);
        auto *item = src ? obs_scene_add(scene, src) : nullptr;
        if (item)
            frame(item, cue, size);
        else
            error = "Missing input. Check Preview before transitioning.";
    }
    // Keep OBS inputs showing without adding a second path to the audio mixer.
    auto *src = obs_scene_get_source(scene);
    obs_source_inc_showing(src);
    publish(index, src);
    if (buses[index])
        obs_source_dec_showing(obs_scene_get_source(buses[index]));
    buses[index] = scene.Get();
}
void Mixer::initialize() {
    resolveInputs();
    compose(state.live, state.program, state.programOrder);
    compose(1 - state.live, state.preview, state.order());
    if (!warning.isEmpty())
        blog(LOG_WARNING, "[Plate] %s", warning.toUtf8().constData());
}
void Mixer::resolveInputs() {
    QMap<QString, OBSSource> fresh;
    for (const auto &l : state.layers)
        for (const auto &c : l.choices)
            fresh.insert(c.id, resolve(c));
    inputs.swap(fresh);
    QStringList absent;
    for (const auto &l : state.layers)
        for (const auto &c : l.choices)
            if (c.source.isEmpty() && !inputs.value(c.id))
                absent << c.name;
    warning =
        absent.isEmpty()
            ? QString()
            : QString("Missing graphics: %1. Restore plugin_config/plate/graphics and reload the collection.")
                  .arg(absent.join(", "));
}
// Studio Mode can use a private scene copy. Identify the video sources in the
// actual transition graph, including nested scenes, never by the scene name.
static int identify(obs_source_t *s) {
    if (!s)
        return -1;
    int found = bank(s);
    obs_source_enum_active_tree(
        s,
        [](obs_source_t *, obs_source_t *child, void *data) {
            auto &result = *static_cast<int *>(data);
            int i = bank(child);
            if (i >= 0)
                result = result == -1 || result == i ? i : -2;
        },
        &found);
    return found;
}
bool Mixer::sync() {
    Routing next;
    next.studio = obs_frontend_preview_program_mode_active();
    OBSSourceAutoRelease preview = obs_frontend_get_current_preview_scene();
    next.preview = identify(preview);
    OBSSourceAutoRelease tr = obs_get_output_source(0);
    if (tr && obs_source_get_type(tr) == OBS_SOURCE_TYPE_TRANSITION) {
        OBSSourceAutoRelease b = obs_transition_get_source(tr, OBS_TRANSITION_SOURCE_B);
        OBSSourceAutoRelease a = obs_transition_get_source(tr, OBS_TRANSITION_SOURCE_A);
        OBSSourceAutoRelease named = obs_frontend_get_current_scene();
        next.program = identify(a);
        // A destination is already in use at t=0. Also fail closed on black,
        // ambiguous composites or an OBS remembered scene/output disagreement.
        OBSSourceAutoRelease active = obs_transition_get_active_source(tr);
        next.busy = !a || !active || b || next.program == -2 || identify(named) != next.program;
        if (!next.busy && next.program == 1 - state.live)
            state.take();
    }
    bool changed = !(next == route);
    route = next;
    return changed;
}
OBSSource Mixer::scene(int i) const {
    if (state.scenes[i].isEmpty())
        return {};
    OBSSourceAutoRelease src = obs_get_source_by_uuid(state.scenes[i].toUtf8());
    if (!src || obs_source_removed(src) || !obs_scene_from_source(src) || identify(src) != i)
        return {};
    return src.Get();
}
bool Mixer::ready() const { return scene(0) && scene(1); }
void Mixer::setup() {
    sync();
    if (!route.studio || route.busy)
        return;
    for (int i = 0; i < 2; ++i) {
        if (scene(i))
            continue;
        auto name = i ? "Plate B" : "Plate A";
        OBSSceneAutoRelease sc = obs_scene_create(name);
        OBSSourceAutoRelease out = obs_source_create(ids[i], i ? "Layers B" : "Layers A", nullptr, nullptr);
        auto *item = sc && out ? obs_scene_add(sc, out) : nullptr;
        if (!item) {
            error = "Could not create Plate scenes";
            return;
        }
        obs_sceneitem_set_locked(item, true);
        state.scenes[i] = QString::fromUtf8(obs_source_get_uuid(obs_scene_get_source(sc)));
    }
    stage([](Stack &) {});
}
bool Mixer::stage(const std::function<void(Stack &)> &edit) {
    sync();
    if (!route.studio || route.busy)
        return false;
    int index = 1 - state.live;
    auto target = scene(index);
    if (!target || obs_source_active(target))
        return false;
    Stack draft = state;
    // Native swap may show the previous shot. Start the first new edit
    // from Program, so held graphics and unaffected layers carry forward.
    if (draft.fresh)
        draft.reset();
    edit(draft);
    state = std::move(draft);
    error.clear();
    resolveInputs();
    compose(index, state.preview, state.order());
    OBSSourceAutoRelease preview = obs_frontend_get_current_preview_scene();
    if (preview.Get() != target.Get())
        obs_frontend_set_current_preview_scene(target);
    sync();
    return true;
}
} // namespace plate
