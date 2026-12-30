#include "mixer.hpp"
#include <QCoreApplication>
#include <QFile>
#include <QThread>
#include <algorithm>
#include <cmath>
#include <graphics/matrix4.h>
#include <obs-frontend-api.h>
#include <obs-module.h>
#include <util/config-file.h>

namespace plate {
namespace {
QString graphicsPath() {
    char *path = obs_module_config_path("graphics");
    auto dir = QString::fromUtf8(path);
    bfree(path);
    return dir;
}
QString file(const Choice &c) { return graphicsPath() + "/" + c.asset() + ".png"; }
} // namespace
QSize canvas() {
    obs_video_info v{};
    obs_get_video_info(&v);
    return {int(v.base_width), int(v.base_height)};
}
// Earlier collections used silent video references and local PNGs.
// Keep their existing scene items and paths without creating new assets.
namespace {
constexpr auto videoId = "plate_video";
struct Video {
    OBSSource input;
    bool graphic = false;
    void bind(obs_data_t *settings) {
        if (input)
            return;
        QString asset = obs_data_get_string(settings, "asset");
        if (!asset.isEmpty()) {
            if (QUuid(asset).isNull() || QUuid(asset).toString(QUuid::WithoutBraces) != asset)
                return;
            Choice c;
            c.id = asset;
            graphic = true;
            // Use a default so unchanged portable PNGs still resolve relative
            // to a new profile. Only an explicit file change stores a path.
            obs_data_set_default_string(settings, "file", file(c).toUtf8());
            OBSSourceAutoRelease s = obs_source_create_private("image_source", "Plate graphic", settings);
            input = s.Get();
        } else {
            OBSSourceAutoRelease s = obs_get_source_by_uuid(obs_data_get_string(settings, "input"));
            if (supported(s))
                input = s.Get();
        }
        if (input)
            obs_source_inc_showing(input);
    }
    ~Video() {
        if (input)
            obs_source_dec_showing(input);
    }
};
obs_source_t *original(void *p) {
    auto &s = static_cast<Video *>(p)->input;
    return s && !obs_source_removed(s) ? s.Get() : nullptr;
}
QString key(obs_sceneitem_t *i) {
    OBSDataAutoRelease d = obs_sceneitem_get_private_settings(i);
    return obs_data_get_string(d, "plate_choice");
}
// Native items keep their original OBS routing. Use the very same source
// across banks, including for a media file with embedded audio.
QString itemId(obs_sceneitem_t *item) {
    auto id = key(item);
    if (!id.isEmpty())
        return id;
    auto *source = obs_sceneitem_get_source(item);
    if (!source || obs_source_removed(source) || obs_source_get_type(source) != OBS_SOURCE_TYPE_INPUT ||
        (obs_source_get_output_flags(source) & (OBS_SOURCE_COMPOSITE | OBS_SOURCE_SUBMIX)))
        return {};
    return QString("obs:") + obs_source_get_uuid(source);
}
QList<OBSSceneItem> items(obs_source_t *s) {
    QList<OBSSceneItem> list;
    if (auto *sc = obs_scene_from_source(s))
        obs_scene_enum_items(
            sc,
            [](obs_scene_t *, obs_sceneitem_t *i, void *d) {
                static_cast<QList<OBSSceneItem> *>(d)->append(OBSSceneItem(i));
                return true;
            },
            &list);
    return list;
}
// Replace only the specified slots, preserving the relative positions of
// everything else. OBS enumerates and reorders scene items bottom first.
bool arrange(obs_source_t *scene, const QStringList &order) {
    auto list = items(scene);
    QMap<QString, obs_sceneitem_t *> byId;
    QList<int> positions;
    QList<obs_sceneitem_t *> sorted;
    for (const auto &item : list) {
        auto id = itemId(item);
        if (order.contains(id)) {
            if (byId.contains(id))
                return false;
            byId[id] = item;
            positions << sorted.size();
        }
        sorted << item.Get();
    }
    if (positions.size() != order.size())
        return false;
    bool changed = false;
    for (int i = 0; i < positions.size(); ++i) {
        auto &item = sorted[positions[i]];
        auto *next = byId.value(order[i]);
        if (!next)
            return false;
        changed |= item != next;
        item = next;
    }
    return !changed || obs_scene_reorder_items(obs_scene_from_source(scene), sorted.data(), sorted.size());
}
Frame capture(obs_sceneitem_t *item) {
    if (!hasVideo(obs_sceneitem_get_source(item)))
        return {};
    obs_transform_info t{};
    obs_sceneitem_get_info2(item, &t);
    obs_sceneitem_crop c{};
    obs_sceneitem_get_crop(item, &c);
    return {t.pos.x,
            t.pos.y,
            t.scale.x,
            t.scale.y,
            t.rot,
            int(t.alignment),
            int(t.bounds_type),
            int(t.bounds_alignment),
            t.bounds.x,
            t.bounds.y,
            t.crop_to_bounds,
            c.left,
            c.top,
            c.right,
            c.bottom,
            obs_sceneitem_get_scale_filter(item),
            obs_sceneitem_get_blending_mode(item),
            obs_sceneitem_get_blending_method(item)};
}
void apply(obs_sceneitem_t *i, const Frame &f) {
    if (!hasVideo(obs_sceneitem_get_source(i)))
        return;
    obs_transform_info t{};
    vec2_set(&t.pos, f.x, f.y);
    vec2_set(&t.scale, f.sx, f.sy);
    vec2_set(&t.bounds, f.width, f.height);
    t.rot = f.rotation;
    t.alignment = f.align;
    t.bounds_type = obs_bounds_type(f.bounds);
    t.bounds_alignment = f.anchor;
    t.crop_to_bounds = f.clip;
    obs_sceneitem_crop c{};
    c.left = f.left;
    c.top = f.top;
    c.right = f.right;
    c.bottom = f.bottom;
    obs_sceneitem_defer_update_begin(i);
    obs_sceneitem_set_info2(i, &t);
    obs_sceneitem_set_crop(i, &c);
    obs_sceneitem_set_scale_filter(i, obs_scale_type(f.filter));
    obs_sceneitem_set_blending_mode(i, obs_blending_type(f.blend));
    obs_sceneitem_set_blending_method(i, obs_blending_method(f.method));
    obs_sceneitem_defer_update_end(i);
    obs_sceneitem_force_update_transform(i);
}
} // namespace
bool supportedType(const char *id) {
    auto flags = obs_get_source_output_flags(id);
    return (flags & (OBS_SOURCE_VIDEO | OBS_SOURCE_AUDIO)) &&
           !(flags & (OBS_SOURCE_COMPOSITE | OBS_SOURCE_CAP_DISABLED | OBS_SOURCE_DEPRECATED)) &&
           qstrcmp(id, videoId) != 0;
}
bool supported(obs_source_t *s) {
    return s && !obs_source_removed(s) && obs_source_get_type(s) == OBS_SOURCE_TYPE_INPUT &&
           supportedType(obs_source_get_id(s));
}
void registerVideo() {
    obs_source_info i{};
    i.id = videoId;
    i.type = OBS_SOURCE_TYPE_INPUT;
    i.output_flags =
        OBS_SOURCE_VIDEO | OBS_SOURCE_CUSTOM_DRAW | OBS_SOURCE_DO_NOT_DUPLICATE | OBS_SOURCE_CAP_DISABLED;
    i.get_name = [](void *) { return "Plate video reference"; };
    i.create = [](obs_data_t *d, obs_source_t *) -> void * {
        auto *p = new Video;
        p->bind(d);
        return p;
    };
    // OBS loads sources in two passes, so the input can follow its reference.
    i.load = [](void *p, obs_data_t *d) { static_cast<Video *>(p)->bind(d); };
    i.get_properties = [](void *p) -> obs_properties_t * {
        auto *v = static_cast<Video *>(p);
        return v && v->graphic && original(p) ? obs_source_properties(original(p)) : nullptr;
    };
    i.update = [](void *p, obs_data_t *settings) {
        if (static_cast<Video *>(p)->graphic && original(p))
            obs_source_update(original(p), settings);
    };
    i.destroy = [](void *p) { delete static_cast<Video *>(p); };
    i.get_width = [](void *p) {
        auto *s = original(p);
        return s ? obs_source_get_width(s) : 0u;
    };
    i.get_height = [](void *p) {
        auto *s = original(p);
        return s ? obs_source_get_height(s) : 0u;
    };
    i.video_render = [](void *p, gs_effect_t *) {
        static thread_local bool drawing = false;
        if (auto *s = original(p); s && !drawing) {
            drawing = true;
            obs_source_video_render(s);
            drawing = false;
        }
    };
    obs_register_source(&i);
}
void Mixer::resolveInputs(bool create) {
    QMap<QString, OBSSource> originals, next, shared;
    QStringList missing, absent;
    for (auto &l : state.layers)
        for (auto &c : l.choices) {
            bool asset = c.source.isEmpty();
            OBSSourceAutoRelease s = asset ? nullptr : obs_get_source_by_uuid(c.source.toUtf8());
            if (!asset) {
                if (!supported(s)) {
                    absent << c.name;
                    continue;
                }
                originals[c.id] = s.Get();
                if (c.nativeAudio ||
                    !(obs_source_get_output_flags(s) & (OBS_SOURCE_AUDIO | OBS_SOURCE_SUBMIX))) {
                    next[c.id] = s.Get();
                    if (!qstrcmp(obs_source_get_unversioned_id(s), "image_source")) {
                        OBSDataAutoRelease d = obs_source_get_settings(s);
                        if (*obs_data_get_string(d, "file") && !QFile::exists(obs_data_get_string(d, "file")))
                            absent << c.name;
                    }
                    continue;
                }
            }
            const auto ref = asset ? c.asset() : c.source;
            auto v = visuals.value(c.id);
            if (!v || obs_source_removed(v))
                v = shared.value(ref);
            if (create && !v) {
                OBSDataAutoRelease d = obs_data_create();
                obs_data_set_string(d, asset ? "asset" : "input", ref.toUtf8());
                auto name = asset ? c.name : c.name + " (video)";
                OBSSourceAutoRelease video = obs_source_create(videoId, name.toUtf8(), d, nullptr);
                v = video.Get();
            }
            if (v) {
                if (asset) {
                    originals[c.id] = v;
                    OBSDataAutoRelease d = obs_source_get_settings(v);
                    if (!QFile::exists(obs_data_get_string(d, "file")))
                        missing << c.name;
                }
                shared[ref] = v;
                next[c.id] = v;
            }
        }
    inputs.swap(originals);
    visuals.swap(next);
    warning = missing.isEmpty() ? QString()
                                : "Missing graphics: " + missing.join(", ") +
                                      ". Restore plugin_config/plate/graphics and reload.";
    if (!absent.isEmpty())
        warning += " Check sources: " + absent.join(", ");
}
int Mixer::identify(obs_source_t *s) const {
    if (!s || !obs_scene_from_source(s))
        return -1;
    OBSDataAutoRelease data = obs_source_get_private_settings(s);
    QString id = obs_data_get_string(data, "plate_bank");
    for (int i = 0; i < 2; ++i)
        if (!id.isEmpty() && id == state.scenes[i])
            return i;
    return -1;
}
OBSSource Mixer::scene(int i) const {
    if (i < 0 || state.scenes[i].isEmpty())
        return {};
    OBSSourceAutoRelease s = obs_get_source_by_uuid(state.scenes[i].toUtf8());
    return s && !obs_source_removed(s) && identify(s) == i ? OBSSource(s.Get()) : OBSSource();
}
bool Mixer::ready() const { return scene(0) && scene(1); }
void Mixer::initialize() {
    for (int i = 0; i < 2; i++)
        for (auto &it : items(scene(i))) {
            auto *src = obs_sceneitem_get_source(it);
            auto id = key(it);
            if (id.isEmpty() || qstrcmp(obs_source_get_id(src), videoId))
                continue;
            OBSDataAutoRelease d = obs_source_get_settings(src);
            for (auto &l : state.layers)
                if (auto *c = l.find(id)) {
                    if (c->source.isEmpty() ? c->asset() == obs_data_get_string(d, "asset")
                                            : c->source == obs_data_get_string(d, "input"))
                        visuals[id] = src;
                }
        }
    resolveInputs(false);
    // Until the first edit, migrated tiles have no item on either bus.
    // Let OBS measure them without adding anything to the user's scenes.
    for (const auto &layer : state.layers)
        for (const auto &tile : layer.choices) {
            auto source = visuals.value(tile.id);
            if (!tile.pending || !source)
                continue;
            if (!importedFrames)
                importedFrames = obs_scene_create_private("Plate framing");
            if (auto *i = obs_scene_add(importedFrames, source)) {
                OBSDataAutoRelease data = obs_sceneitem_get_private_settings(i);
                obs_data_set_string(data, "plate_choice", tile.id.toUtf8());
                apply(i, tile.frame);
            }
        }
    resuming = true;
    if (!warning.isEmpty())
        blog(LOG_WARNING, "[Plate] %s", qPrintable(warning));
    sync();
    following = route.preview >= 0;
}
void Mixer::write(int index) {
    const auto &layout = state.preview;
    auto target = scene(index);
    if (!target || obs_source_active(target) || route.program == index)
        return;
    QMap<QString, OBSSceneItem> existing;
    for (auto &it : items(target)) {
        auto id = key(it);
        if (!id.isEmpty())
            existing.insert(id, it);
    }
    QStringList managed;
    for (const auto &cue : layout)
        managed << cue.choice;
    for (auto &l : state.layers) {
        // A native swap can bring back an item deleted while live. Leave
        // its slot in the snapshot until the operator replaces it.
        l.removed.removeIf([&](QMap<QString, QString>::iterator it) {
            const auto &id = it.key();
            const auto *cue = findCue(layout, id);
            if (!cue)
                return !findCue(state.program, id);
            if (auto item = existing.take(id)) {
                if (!(capture(item) == cue->frame))
                    apply(item, cue->frame);
                if (!obs_sceneitem_visible(item))
                    obs_sceneitem_set_visible(item, true);
            } else
                managed.removeAll(id); // mirrorNative restores it when copying Program.
            return false;
        });
        for (const auto &c : std::as_const(l.choices)) {
            const auto *cue = findCue(layout, c.id);
            auto source = visuals.value(c.id);
            auto item = existing.take(c.id);
            if (!source) {
                error = "Missing input. Check Preview before taking.";
                continue;
            }
            if (item && obs_sceneitem_get_source(item) != source.Get()) {
                error = "Unexpected source in Plate scene. Check Preview.";
                continue;
            }
            bool created = !item;
            if (!item) {
                item = obs_scene_add(obs_scene_from_source(target), source);
                if (!item) {
                    error = "Could not add " + c.name;
                    continue;
                }
                OBSDataAutoRelease d = obs_sceneitem_get_private_settings(item);
                obs_data_set_string(d, "plate_choice", c.id.toUtf8());
            }
            const auto &frame = cue ? cue->frame : c.frame;
            if (created || !(capture(item) == frame))
                apply(item, frame);
            bool show = cue != nullptr;
            if (!show)
                obs_sceneitem_select(item, false);
            if (obs_sceneitem_visible(item) != show)
                obs_sceneitem_set_visible(item, show);
        }
    }
    importedFrames = nullptr;
    for (auto &i : existing)
        obs_sceneitem_remove(i);
    if (managed.size() > 1 && !arrange(target, managed))
        error = "Cannot reconcile the Plate item order. Check OBS Sources.";
}
// Match the off-air bank after a Take. For explicit recovery, add only
// missing references and preserve the operator’s current Preview edits.
void Mixer::mirrorNative(int bank, obs_source_t *out, bool missingOnly) {
    auto target = scene(bank);
    if (!target || obs_source_active(target) || route.program == bank)
        return;
    QMap<QString, OBSSceneItem> existing;
    for (const auto &i : items(target))
        existing.insert(itemId(i), i);
    QStringList order;
    for (const auto &src : items(out)) {
        auto id = itemId(src);
        if (id.isEmpty() || order.contains(id))
            return;
        // If swap was switched off while Preview still held a removed
        // item, the editable copy needs that same input and private ID.
        const bool managed = !key(src).isEmpty();
        const bool retained = managed && !visuals.contains(id) && findCue(state.preview, id);
        if (managed && !retained && !existing.contains(id))
            continue;
        order << id;
        if (managed && (!retained || missingOnly))
            continue;
        auto dst = existing.value(id);
        if (dst && missingOnly)
            continue;
        if (!dst)
            dst = obs_scene_add(obs_scene_from_source(target), obs_sceneitem_get_source(src));
        if (!dst) {
            error = "Cannot carry an OBS item forward. Check Preview.";
            return;
        }
        if (retained) {
            OBSDataAutoRelease data = obs_sceneitem_get_private_settings(dst);
            obs_data_set_string(data, "plate_choice", id.toUtf8());
        }
        if (missingOnly)
            obs_sceneitem_set_order_position(dst, obs_sceneitem_get_order_position(src));
        const auto frame = capture(src);
        if (!(capture(dst) == frame))
            apply(dst, frame);
        if (obs_sceneitem_visible(dst) != obs_sceneitem_visible(src))
            obs_sceneitem_set_visible(dst, obs_sceneitem_visible(src));
        obs_sceneitem_set_locked(dst, obs_sceneitem_locked(src));
    }
    if (!missingOnly && !arrange(target, order))
        error = "Cannot match OBS order. Check Preview.";
}
void Mixer::restoreNative() {
    sync();
    if (!offAir() || missingNative.isEmpty() || !conflict.isEmpty())
        return;
    OBSSourceAutoRelease tr = obs_get_output_source(0);
    OBSSourceAutoRelease out = obs_transition_get_source(tr, OBS_TRANSITION_SOURCE_A);
    if (out && identify(out) == route.program)
        mirrorNative(route.preview, out, true);
    sync();
}
bool Mixer::read(obs_source_t *s, Bus &layout, bool draft) {
    auto old = layout;
    QMap<QString, OBSSceneItem> byId;
    bool changed = false;
    QMap<QString, QString> seen;
    QString problem;
    QStringList visibleItems;
    layout.clear();
    QMap<QString, QString> owners;
    for (const auto &layer : state.layers) {
        for (const auto &c : layer.choices)
            owners[c.id] = layer.id;
        for (const auto &id : layer.removed.keys())
            owners[id] = layer.id;
    }
    for (auto &i : items(s)) {
        auto id = key(i);
        auto *src = obs_sceneitem_get_source(i);
        if (!id.isEmpty()) {
            if (!draft && !owners.contains(id) && !obs_sceneitem_visible(i))
                continue;
            if (byId.contains(id) || !owners.contains(id) ||
                (visuals.contains(id) && visuals.value(id).Get() != src))
                problem = "Conflicting Plate item. Undo the native change.";
            byId[id] = i;
            if (obs_sceneitem_visible(i)) {
                visibleItems.prepend(id);
                layout.append({id, capture(i)});
            }
            continue;
        }
        auto nativeKey = itemId(i);
        QString name = obs_source_get_name(src);
        if (nativeKey.isEmpty())
            problem = "Use a flat input in place of “" + name + "” on " + (draft ? "Preview." : "Program.");
        else if (seen.contains(nativeKey))
            problem =
                "Keep only one native reference to “" + name + "” on " + (draft ? "Preview." : "Program.");
        else
            seen.insert(nativeKey, name);
    }
    if (!draft)
        programInputs = seen;
    else {
        if (route.program >= 0) {
            QStringList missing;
            for (auto it = programInputs.cbegin(); it != programInputs.cend(); ++it)
                if (!seen.contains(it.key()))
                    missing << it.value();
            missingNative = missing.join(", ");
        }
        if (!seen.isEmpty())
            nativeWarning = seen.size() == 1 ? "Independent OBS input: " + seen.first()
                                             : QString("%1 independent OBS inputs").arg(seen.size());
    }
    for (auto &l : state.layers) {
        for (auto &c : l.choices) {
            auto i = byId.value(c.id);
            if (!i) {
                if (draft && !c.pending && visuals.contains(c.id))
                    problem = "Missing managed choice " + c.name + ". Undo the removal.";
                continue;
            }
            if (draft) {
                const auto *current = findCue(layout, c.id);
                const auto frame = current ? current->frame : capture(i);
                const auto *cue = findCue(old, c.id);
                // OBS preloads local media without presenting it until activation.
                // Cue the first frame only. Active playback and monitored audio
                // must never have their timing reset by a Preview edit.
                auto *src = obs_sceneitem_get_source(i);
                if (!qstrcmp(obs_source_get_unversioned_id(src), "ffmpeg_source") &&
                    obs_sceneitem_visible(i) && !obs_source_active(src) && !obs_source_get_width(src) &&
                    obs_source_get_monitoring_type(src) == OBS_MONITORING_TYPE_NONE) {
                    auto playback = obs_source_media_get_state(src);
                    if (playback == OBS_MEDIA_STATE_NONE || playback == OBS_MEDIA_STATE_ENDED)
                        obs_source_show_preloaded_video(src);
                }
                c.pending = false;
                // A swap can return a previous on-air framing of this same
                // tile. Only an actual edit should change future recalls.
                if (!cue || !(frame == cue->frame)) {
                    changed |= !(frame == c.frame);
                    c.frame = frame;
                }
            }
        }
    }
    if (!problem.isEmpty())
        conflict = problem;
    if (draft && problem.isEmpty()) {
        // An interleaved snapshot cannot be expressed as whole rows.
        // Preserve the item order without inventing a new lane order.
        QStringList orderedLayers;
        for (const auto &id : visibleItems) {
            auto layer = owners.value(id);
            if (!orderedLayers.isEmpty() && orderedLayers.last() == layer)
                continue;
            if (orderedLayers.contains(layer)) {
                orderedLayers.clear();
                break;
            }
            orderedLayers << layer;
        }
        auto order = state.order();
        int index = 0;
        for (auto &id : order)
            if (orderedLayers.contains(id))
                id = orderedLayers.at(index++);
        if (state.order() != order) {
            state.restoreOrder(order);
            changed = true;
        }
    }
    return changed || old != layout;
}
OBSSceneItem Mixer::item(const QString &id) const {
    if (id.isEmpty())
        return {};
    auto find = [&](int bank) -> OBSSceneItem {
        for (auto &i : items(scene(bank)))
            if (itemId(i) == id)
                return i;
        return {};
    };
    if (!route.studio && route.program >= 0 && findCue(state.program, id))
        return find(route.program);
    auto target = find(1 - state.live);
    if (!target && !route.studio && route.program >= 0)
        return find(route.program);
    return target;
}
void Mixer::select(const QString &id) {
    if (!hasVideo(choices().value(id)))
        return;
    if (!route.studio && route.busy) {
        pendingSelection = id;
        return;
    }
    if (!editable())
        return;
    for (auto &i : items(scene(route.studio ? route.preview : route.program)))
        obs_sceneitem_select(i, itemId(i) == id && obs_sceneitem_visible(i));
}
Placement Mixer::placement(const QString &id, QSize size) const {
    auto i = item(id);
    if (!i && importedFrames)
        for (auto &pending : items(obs_scene_get_source(importedFrames)))
            if (key(pending) == id) {
                i = pending;
                obs_sceneitem_force_update_transform(i);
                break;
            }
    if (!i)
        return {};
    matrix4 m;
    obs_sceneitem_get_draw_transform(i, &m);
    auto f = capture(i);
    QRectF r = QRectF(QPointF(), size).adjusted(f.left, f.top, -f.right, -f.bottom);
    // OBS exposes the post-crop draw matrix. Its implicit bounds crop is
    // additional to the four explicit source edges.
    if (f.clip && (f.bounds == OBS_BOUNDS_SCALE_OUTER || f.bounds == OBS_BOUNDS_SCALE_TO_WIDTH ||
                   f.bounds == OBS_BOUNDS_SCALE_TO_HEIGHT)) {
        auto trim = [&](double span, double limit, double scale, int low, int high, bool flip) {
            double excess = scale > 0 ? qMax(0., span - limit / scale) : 0.;
            double lead = (f.anchor & low) ? 0. : ((f.anchor & high) ? excess : excess / 2);
            return qMakePair(qRound(flip ? excess - lead : lead), qRound(flip ? lead : excess - lead));
        };
        auto x =
            trim(r.width(), f.width, std::hypot(m.x.x, m.x.y), OBS_ALIGN_LEFT, OBS_ALIGN_RIGHT, f.sx < 0);
        auto y =
            trim(r.height(), f.height, std::hypot(m.y.x, m.y.y), OBS_ALIGN_TOP, OBS_ALIGN_BOTTOM, f.sy < 0);
        r.adjust(x.first, y.first, -x.second, -y.second);
    }
    return {QTransform(m.x.x, m.x.y, m.y.x, m.y.y, m.t.x, m.t.y), r};
}
Mixer::~Mixer() {
    unlock();
    for (auto &w : transitions)
        if (auto t = OBSGetStrongRef(w))
            signal_handler_disconnect(obs_source_get_signal_handler(t), "transition_start", starting, this);
}
void Mixer::watchTransitions() {
    obs_frontend_source_list list{};
    obs_frontend_get_transitions(&list);
    for (size_t i = 0; i < list.sources.num; i++) {
        auto *t = list.sources.array[i];
        auto w = OBSGetWeakRef(t);
        if (transitions.contains(w))
            continue;
        transitions.append(w);
        signal_handler_connect(obs_source_get_signal_handler(t), "transition_start", starting, this);
    }
    obs_frontend_source_list_free(&list);
}
void Mixer::lock(int bank) {
    if (bank < 0)
        return;
    for (auto &i : items(scene(bank)))
        if (!key(i).isEmpty() && !obs_sceneitem_locked(i)) {
            temporaryLocks << i;
            obs_sceneitem_set_locked(i, true);
        }
}
void Mixer::unlock() {
    for (auto &item : temporaryLocks)
        obs_sceneitem_set_locked(item, false);
    temporaryLocks.clear();
}
void Mixer::starting(void *data, calldata_t *params) {
    // Native Studio transitions begin on the UI thread. The destination is
    // installed before the first frame, even while transition time is zero.
    if (QThread::currentThread() != QCoreApplication::instance()->thread())
        return;
    auto &m = *static_cast<Mixer *>(data);
    auto *t = static_cast<obs_source_t *>(calldata_ptr(params, "source"));
    OBSSourceAutoRelease dst = obs_transition_get_source(t, OBS_TRANSITION_SOURCE_B);
    int bank = m.identify(dst);
    OBSSourceAutoRelease current = obs_get_output_source(0);
    if (current.Get() != t)
        return;
    m.manualFrom = nullptr;
    m.manualTo = nullptr;
    if (bank >= 0) {
        // libobs may finish before OBS processes its queued Preview swap.
        m.awaitingStop = true;
        m.route.busy = true;
        if (m.conflict.isEmpty())
            m.lock(bank);
    }
}
void Mixer::tbarMoved() {
    if (!awaitingStop || manualFrom)
        return;
    OBSSourceAutoRelease tr = obs_get_output_source(0);
    if (!tr || obs_source_get_type(tr) != OBS_SOURCE_TYPE_TRANSITION)
        return;
    OBSSourceAutoRelease from = obs_transition_get_source(tr, OBS_TRANSITION_SOURCE_A);
    OBSSourceAutoRelease to = obs_transition_get_source(tr, OBS_TRANSITION_SOURCE_B);
    if (from && to) {
        manualFrom = OBSGetWeakRef(from);
        manualTo = OBSGetWeakRef(to);
    }
}
bool Mixer::sync() {
    Routing next;
    next.studio = obs_frontend_preview_program_mode_active();
    OBSSourceAutoRelease pre = next.studio ? obs_frontend_get_current_preview_scene() : nullptr;
    next.preview = identify(pre);
    if (next.preview >= 0 && scene(next.preview).Get() != pre.Get())
        next.preview = -1;
    OBSSourceAutoRelease tr = obs_get_output_source(0), named = obs_frontend_get_current_scene();
    OBSSourceAutoRelease out = nullptr;
    if (tr && obs_source_get_type(tr) == OBS_SOURCE_TYPE_TRANSITION) {
        OBSSourceAutoRelease dst = obs_transition_get_source(tr, OBS_TRANSITION_SOURCE_B);
        OBSSourceAutoRelease active = obs_transition_get_active_source(tr);
        out = obs_transition_get_source(tr, OBS_TRANSITION_SOURCE_A);
        next.program = identify(out);
        next.duplicate = next.studio && out && named && out.Get() != named.Get();
        const bool restored = out && named && identify(named) == next.program &&
                              (next.program < 0 || scene(next.program).Get() == named.Get());
        bool idle = !dst && active && active.Get() == out.Get();
        // Cancelling a T-bar does not send FRONTEND_EVENT_TRANSITION_STOPPED.
        // OBS restores the public Program on release, not while dragging at
        // zero. OBS 31 also keeps the private B snapshot attached at zero.
        if (manualFrom && restored && next.duplicate && obs_weak_source_references_source(manualFrom, out) &&
            obs_frontend_get_tbar_position() == 0) {
            if (dst && obs_weak_source_references_source(manualTo, dst) &&
                dst.Get() != scene(identify(dst)).Get() &&
                (active.Get() == out.Get() ||
                 (active.Get() == dst.Get() && obs_transition_get_time(tr) == 0)))
                idle = true;
            if (idle && awaitingStop && next.program != next.preview) {
                awaitingStop = false;
                route.busy = false;
            }
        }
        next.busy = !restored || !idle;
    }
    if (!next.studio)
        transitionStopped();
    next.busy |= awaitingStop;
    // Duplicate Sources breaks shared feed identity. OBS persists this option
    // on shutdown, so also compare the actual private Program children.
    if (next.duplicate) {
#if LIBOBS_API_MAJOR_VER >= 31
        auto *config = obs_frontend_get_user_config();
#else
        auto *config = obs_frontend_get_global_config();
#endif
        next.copies = config && config_get_bool(config, "BasicWindow", "EditPropertiesMode");
        if (!next.busy && next.program >= 0) {
            for (auto &it : items(out)) {
                auto src = visuals.value(key(it));
                if (src && obs_sceneitem_get_source(it) != src.Get())
                    next.copies = true;
            }
        }
    }
    auto oldConflict = conflict, oldWarning = nativeWarning, oldMissing = missingNative;
    bool entering = !resuming && !route.studio && next.studio;
    if (!next.busy) {
        unlock();
        conflict.clear();
        nativeWarning.clear();
        missingNative.clear();
    }
    bool changed = !(next == route);
    route = next;
    if (route.studio)
        pendingSelection.clear();
    if (!route.busy && !route.studio) {
        // Normal mode has just one operator bus. Read the actual live items,
        // including canvas edits. Never write to this scene to cue a change.
        state.fresh = false;
        following = false;
        if (route.program >= 0) {
            state.live = route.program;
            changed = read(out, state.program, false) || changed;
            for (auto &l : state.layers)
                for (auto &c : l.choices)
                    if (auto *cue = findCue(state.program, c.id))
                        c.frame = cue->frame;
            state.programOrder = state.order();
        } else {
            state.program.clear();
            programInputs.clear();
        }
        state.preview = state.program;
        if (!pendingSelection.isEmpty()) {
            auto id = std::exchange(pendingSelection, QString{});
            if (findCue(state.program, id))
                select(id);
        }
    } else if (!route.busy && route.program >= 0) {
        if (route.program != state.live) {
            state.take();
            changed = true;
        }
        changed = read(out, state.program, false) || changed;
        // On mode entry the operator may have switched or edited either bank.
        // Never replay a saved draft over the current items.
        if (resuming)
            state.fresh = false;
        if (entering && route.duplicate && !route.copies && route.preview == route.program && ready()) {
            following = true;
            // Start with an editable copy of the actual output. The spare
            // can still contain an earlier normal-mode composition.
            state.fresh = true;
        }
        if (state.fresh && (!conflict.isEmpty() || !oldConflict.isEmpty())) {
            state.fresh = false;
            following = false;
        }
        if (state.fresh && route.duplicate && !route.copies && following && ready()) {
            // OBS applies its *current* swap preference before TRANSITION_STOPPED.
            // Its saved preference can be stale until shutdown.
            const int spare = 1 - state.live;
            if (route.preview == spare) {
                // take() already exchanged the two snapshots. Reconcile new
                // and removed tiles without copying Program over the swap.
                state.fresh = false;
                // A newly added scene item starts visible. Keep it out of
                // the rendered Preview until its visibility is applied.
                obs_scene_atomic_update(
                    obs_scene_from_source(pre),
                    [](void *data, obs_scene_t *) {
                        auto &m = *static_cast<Mixer *>(data);
                        m.write(m.route.preview);
                    },
                    this);
            } else {
                // With swap off, prepare an identical editable copy offscreen
                // before routing Preview. Never replace an ordinary OBS scene.
                state.reset();
                write(spare);
                mirrorNative(spare, out);
                if (route.preview == route.program) {
                    obs_frontend_set_current_preview_scene(scene(spare));
                    route.preview = spare;
                }
            }
            changed = true;
        }
    }
    if (!route.busy && route.studio && route.preview >= 0 && route.preview != route.program)
        following = true;
    if (!route.busy && route.preview < 0 && route.studio)
        following = false;
    if (!state.scenes[0].isEmpty())
        watchTransitions();
    if (offAir() && !state.fresh) {
        auto target = scene(route.preview);
        changed = read(target, state.preview, true) || changed;
    }
    if (!route.busy)
        resuming = false;
    return changed || oldConflict != conflict || oldWarning != nativeWarning || oldMissing != missingNative;
}
bool Mixer::editable() const {
    if (route.busy || !conflict.isEmpty() || !missingNative.isEmpty())
        return false;
    if (route.studio)
        return offAir();
    return ready() && !obs_source_active(scene(1 - state.live));
}
bool Mixer::offAir() const {
    return route.studio && route.duplicate && !route.copies && !route.busy &&
           route.preview == 1 - state.live && route.preview != route.program && ready() &&
           !obs_source_active(scene(route.preview));
}
void Mixer::setup() {
    sync();
    if ((route.studio && (!route.duplicate || route.copies)) || route.busy)
        return;
    error.clear();
    bool create = !ready();
    for (int i = 0; i < 2; i++) {
        if (scene(i))
            continue;
        OBSSceneAutoRelease sc = obs_scene_create(i ? "Plate B" : "Plate A");
        if (!sc) {
            error = "Could not create Plate scenes";
            return;
        }
        auto *s = obs_scene_get_source(sc);
        state.scenes[i] = obs_source_get_uuid(s);
        OBSDataAutoRelease d = obs_source_get_private_settings(s);
        obs_data_set_string(d, "plate_bank", state.scenes[i].toUtf8());
    }
    following = true;
    if (state.fresh)
        state.reset();
    if (create) {
        resolveInputs();
        write(1 - state.live);
    }
    if (route.studio)
        obs_frontend_set_current_preview_scene(scene(1 - state.live));
    sync();
}
bool Mixer::stage(const std::function<void(Stack &)> &edit) {
    const bool studio = route.studio;
    sync();
    if (!editable() || studio != route.studio)
        return false;
    error.clear();
    if (studio) {
        edit(state);
        resolveInputs();
        write(route.preview);
    } else {
        const int bank = 1 - state.live;
        auto spare = scene(bank);
        auto before = state;
        edit(state);
        const bool take = state.preview != state.program;
        // Keep unassigned OBS items intact, but don't take a new one
        // live by accident when switching to the inactive scene.
        if (take) {
            for (auto &item : items(spare)) {
                if (key(item).isEmpty() && obs_sceneitem_visible(item) &&
                    !programInputs.contains(itemId(item))) {
                    error = QString("Check “%1” in %2 with Plate Mode off before switching live.")
                                .arg(obs_source_get_name(obs_sceneitem_get_source(item)),
                                     obs_source_get_name(spare));
                    state = before;
                    return true;
                }
            }
        }
        resolveInputs();
        // Match independent OBS slots before applying the operator's new
        // stacking order. The old Program can still contain deleted tiles.
        if (take && route.program >= 0)
            mirrorNative(bank, scene(route.program));
        write(bank);
        if (!error.isEmpty()) {
            state = before;
            resolveInputs();
            write(bank);
        } else if (take) {
            // OBS applies the selected transition, duration and any native
            // scene overrides. No source setting or mixer change is needed.
            obs_frontend_set_current_scene(spare);
        }
    }
    sync();
    return true;
}
} // namespace plate
