#include "mixer.hpp"
#include <QDir>
#include <QPainter>
#include <QSaveFile>
#include <atomic>
#include <mutex>
#include <obs-module.h>

namespace plate {
namespace {
// The renderer only borrows a strong reference. No Qt UI calls or locks while rendering.
std::mutex outputMutex;
OBSSource current;
std::atomic<int> active{0};
void publish(obs_source_t *source) {
    std::lock_guard guard(outputMutex);
    current = source;
}
void render(void *, gs_effect_t *) {
    OBSSource ref;
    {
        std::lock_guard guard(outputMutex);
        ref = current;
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
bool outputActive() { return active > 0; }
void registerOutput() {
    obs_source_info info{};
    info.id = outputId;
    info.type = OBS_SOURCE_TYPE_INPUT;
    info.output_flags = OBS_SOURCE_VIDEO | OBS_SOURCE_CUSTOM_DRAW | OBS_SOURCE_DO_NOT_DUPLICATE;
    info.get_name = [](void *) { return "Plate Program"; };
    info.create = [](obs_data_t *, obs_source_t *s) -> void * { return s; };
    info.destroy = [](void *) {};
    info.activate = [](void *) { ++active; };
    info.deactivate = [](void *) { --active; };
    info.get_width = [](void *) { return uint32_t(canvas().width()); };
    info.get_height = [](void *) { return uint32_t(canvas().height()); };
    info.video_render = render;
    obs_register_source(&info);
}
bool supported(obs_source_t *s) {
    if (!s || obs_source_removed(s) || obs_source_get_type(s) != OBS_SOURCE_TYPE_INPUT)
        return false;
    const auto flags = obs_source_get_output_flags(s);
    return (flags & OBS_SOURCE_VIDEO) && !(flags & OBS_SOURCE_COMPOSITE) &&
           qstrcmp(obs_source_get_unversioned_id(s), outputId) != 0;
}
bool storeGraphic(const Choice &c, const QImage &image) {
    if (image.isNull() || !QDir().mkpath(graphicsPath()))
        return false;
    QSaveFile f(file(c));
    return f.open(QIODevice::WriteOnly) && image.save(&f, "PNG") && f.commit();
}
// Crop only the thumbnail, keeping the transparent canvas intact on both buses.
QImage graphicTile(const Choice &c) {
    QImage image(file(c));
    if (image.isNull())
        return {};
    auto small = image.scaled(640, 360, Qt::KeepAspectRatio, Qt::SmoothTransformation)
                     .convertToFormat(QImage::Format_ARGB32);
    QRect content;
    for (int y = 0; y < small.height(); ++y) {
        auto *row = reinterpret_cast<const QRgb *>(small.constScanLine(y));
        for (int x = 0; x < small.width(); ++x)
            if (qAlpha(row[x]) > 20)
                content |= QRect(x, y, 1, 1);
    }
    return small.copy(content).scaled(216, 116, Qt::KeepAspectRatio, Qt::SmoothTransformation);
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

Mixer::Mixer() {
    // The isolated video branch has no audio render callback to finish the transition.
    // Settle it explicitly after OBS's video clock reaches the destination.
    completion.setInterval(20);
    connect(&completion, &QTimer::timeout, this, [this] {
        if (obs_transition_get_time(transition) >= 1.f) {
            obs_transition_set(transition, obs_scene_get_source(program));
            completion.stop();
        }
    });
}
Mixer::~Mixer() {
    completion.stop();
    publish(nullptr);
    watch(false);
    if (transition)
        obs_source_dec_showing(transition);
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
// The draft is distinct from Program, so dragging only needs to reframe one item.
void Mixer::moveFrame(const QString &layer) {
    struct Move {
        QString layer;
        Cue cue;
    } move{layer, state.preview.value(layer)};
    obs_scene_enum_items(
        preview,
        [](obs_scene_t *, obs_sceneitem_t *item, void *ptr) {
            auto &change = *static_cast<Move *>(ptr);
            OBSDataAutoRelease settings = obs_sceneitem_get_private_settings(item);
            if (change.layer != QString::fromUtf8(obs_data_get_string(settings, "plate_layer")))
                return true;
            frame(item, change.cue, canvas());
            return false;
        },
        &move);
}
OBSScene Mixer::compose(const Layout &layout, const QStringList &order, QStringList &absent) {
    OBSSceneAutoRelease scene = obs_scene_create_private("Plate composition");
    auto size = canvas();
    for (auto it = order.crbegin(); it != order.crend(); ++it) {
        const auto cue = layout.value(*it);
        if (!cue.visible)
            continue;
        auto src = inputs.value(cue.choice);
        auto *item = src ? obs_scene_add(scene, src) : nullptr;
        if (!item) {
            for (const auto &l : state.layers)
                if (l.id == *it)
                    absent << l.name;
            continue;
        }
        obs_data_t *settings = obs_sceneitem_get_private_settings(item);
        obs_data_set_string(settings, "plate_layer", it->toUtf8());
        obs_data_release(settings);
        frame(item, cue, size);
    }
    return scene.Get();
}
void Mixer::initialize() {
    refresh();
    QStringList absent;
    program = compose(state.program, state.programOrder, absent);
    OBSSourceAutoRelease fade = obs_source_create_private("fade_transition", "Plate fade", nullptr);
    if (!fade)
        return;
    transition = fade.Get();
    obs_transition_set(transition, obs_scene_get_source(program));
    // AUX_VIEW keeps camera frames coming without routing any child to the main audio mix.
    obs_source_inc_showing(transition);
    publish(transition);
}
void Mixer::refresh() {
    QMap<QString, OBSSource> fresh;
    for (const auto &l : state.layers)
        for (const auto &c : l.choices)
            fresh.insert(c.id, resolve(c));
    inputs.swap(fresh);
    missing.clear();
    OBSScene next = compose(state.preview, state.order(), missing);
    if (watching) {
        obs_source_inc_showing(obs_scene_get_source(next));
        obs_source_dec_showing(draft());
    }
    preview = next;
}
void Mixer::watch(bool enable) {
    if (watching == enable)
        return;
    watching = enable;
    if (enable)
        obs_source_inc_showing(draft());
    else
        obs_source_dec_showing(draft());
}
bool Mixer::take(int duration) {
    if (!transition || busy() || !missing.isEmpty())
        return false;
    for (const auto &cue : state.preview) {
        if (!cue.visible)
            continue;
        auto s = inputs.value(cue.choice);
        if (!s || obs_source_removed(s) || !obs_source_get_width(s) || !obs_source_get_height(s))
            return false;
    }
    if (duration) {
        if (!obs_transition_start(transition, OBS_TRANSITION_MODE_AUTO, duration, draft()))
            return false;
        completion.start();
    } else
        obs_transition_set(transition, draft());
    program = preview;
    state.take();
    refresh();
    return true;
}
} // namespace plate
