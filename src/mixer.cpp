#include "mixer.hpp"
#include <QCoreApplication>
#include <QThread>
#include <algorithm>
#include <cmath>
#include <graphics/matrix4.h>
#include <obs-frontend-api.h>
#include <obs-module.h>

namespace plate {
QSize canvas() {
    obs_video_info v{};
    obs_get_video_info(&v);
    return {int(v.base_width), int(v.base_height)};
}
namespace {
QString key(obs_sceneitem_t *i) {
    OBSDataAutoRelease d = obs_sceneitem_get_private_settings(i);
    return obs_data_get_string(d, "plate_choice");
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
        auto id = key(item);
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
           !(flags & (OBS_SOURCE_COMPOSITE | OBS_SOURCE_CAP_DISABLED | OBS_SOURCE_DEPRECATED));
}
bool supported(obs_source_t *s) {
    return s && !obs_source_removed(s) && obs_source_get_type(s) == OBS_SOURCE_TYPE_INPUT &&
           supportedType(obs_source_get_id(s));
}
// A missing media path or plugin still has a native source (possibly an
// OBS placeholder). Only an absent UUID or a removed source loses its tile.
bool Mixer::resolveInputs() {
    QMap<QString, OBSSource> next;
    QSet<QString> deleted;
    for (const auto &l : std::as_const(state.layers))
        for (const auto &c : l.choices) {
            OBSSourceAutoRelease src = obs_get_source_by_uuid(c.source.toUtf8());
            if (!src || obs_source_removed(src)) {
                deleted.insert(c.id);
                continue;
            }
            if (obs_source_get_type(src) != OBS_SOURCE_TYPE_INPUT) {
                blog(LOG_ERROR, "[Plate 07] Invalid source type for %s", qPrintable(c.name));
                error = "Source unavailable. Error code: 07.";
                continue;
            }
            next[c.id] = src.Get();
        }
    inputs.swap(next);
    if (deleted.isEmpty())
        return false;
    state.removeTiles(deleted);
    return true;
}

bool Mixer::onProgram(const QString &id) const {
    auto src = inputs.value(id);
    if (!src)
        return false;
    OBSSourceAutoRelease tr = obs_get_output_source(0);
    struct Search {
        obs_source_t *source;
        bool found;
    } search{src, false};
    for (int channel = 1; channel < MAX_CHANNELS; channel++) {
        OBSSourceAutoRelease global = obs_get_output_source(channel);
        if (global.Get() == src.Get())
            return true;
    }
    if (tr)
        obs_source_enum_active_tree(
            tr,
            [](obs_source_t *, obs_source_t *child, void *data) {
                auto &s = *static_cast<Search *>(data);
                s.found |= child == s.source;
            },
            &search);
    return search.found;
}
int Mixer::identify(obs_source_t *s) const {
    if (!s || !obs_scene_from_source(s) || obs_source_removed(s))
        return -1;
    OBSDataAutoRelease data = obs_source_get_private_settings(s);
    QString id = obs_data_get_string(data, "plate_bank");
    for (int i = 0; i < 2; ++i)
        if (!id.isEmpty() && id == state.scenes[i])
            return i;
    return -1;
}
OBSSource Mixer::scene(int i) const {
    if (i < 0 || i > 1 || state.scenes[i].isEmpty())
        return {};
    OBSSourceAutoRelease s = obs_get_source_by_uuid(state.scenes[i].toUtf8());
    return s && !obs_source_removed(s) && identify(s) == i ? OBSSource(s.Get()) : OBSSource();
}
bool Mixer::ready() const { return scene(0) && scene(1); }
void Mixer::initialize() {
    resuming = true;
    resolveInputs();
    sync();
    following = offAir();
}

// Only ever write the inactive public scene. An OBS duplicate can carry
// the same private metadata but must never become a write target.
bool Mixer::write(int bank) {
    auto target = scene(bank);
    if (!target || obs_source_active(target) || (route.program == bank && !route.duplicate)) {
        blog(LOG_ERROR, "[Plate 06] Bank %d unavailable or active", bank);
        error = "Cannot prepare the scene. Error code: 06.";
        return false;
    }
    // A cropped scene item releases its render target under the graphics
    // lock. Keep references until the atomic scene lock has been released.
    const auto retained = items(target);
    struct Update {
        Mixer *m;
        int bank;
        bool ok;
    } update{this, bank, false};
    obs_scene_atomic_update(
        obs_scene_from_source(target),
        [](void *data, obs_scene_t *) {
            auto &u = *static_cast<Update *>(data);
            u.ok = u.m->reconcile(u.bank);
        },
        &update);
    return update.ok;
}
bool Mixer::reconcile(int bank) {
    auto target = scene(bank);
    QMap<QString, OBSSceneItem> existing;
    for (auto &it : items(target)) {
        auto id = key(it);
        if (id.isEmpty() || existing.contains(id) || inputs.value(id).Get() != obs_sceneitem_get_source(it)) {
            obs_sceneitem_remove(it);
            continue;
        }
        existing[id] = it;
    }
    for (const auto &l : std::as_const(state.layers))
        for (const auto &c : l.choices) {
            const auto *cue = findCue(state.preview, c.id);
            auto src = inputs.value(c.id);
            if (!src)
                return false;
            auto item = existing.value(c.id);
            bool created = !item;
            if (!item) {
                item = obs_scene_add(obs_scene_from_source(target), src);
                if (!item) {
                    blog(LOG_ERROR, "[Plate 08] obs_scene_add failed bank=%d source=%s", bank,
                         qPrintable(c.source));
                    error = QString("Could not add “%1”. Error code: 08.").arg(c.name);
                    return false;
                }
                OBSDataAutoRelease d = obs_sceneitem_get_private_settings(item);
                obs_data_set_string(d, "plate_choice", c.id.toUtf8());
            }
            const auto &frame = cue ? cue->frame : c.frame;
            if (created || !(capture(item) == frame))
                apply(item, frame);
            if (!cue && obs_sceneitem_selected(item))
                obs_sceneitem_select(item, false);
            if (obs_sceneitem_visible(item) != bool(cue))
                obs_sceneitem_set_visible(item, bool(cue));
        }
    QStringList order;
    for (const auto &cue : std::as_const(state.preview))
        if (inputs.contains(cue.choice))
            order << cue.choice;
    if (order.size() > 1 && !arrange(target, order)) {
        blog(LOG_ERROR, "[Plate 09] obs_scene_reorder_items failed bank=%d", bank);
        error = "Could not arrange tiles. Error code: 09.";
        return false;
    }
    return true;
}
bool Mixer::read(obs_source_t *s, Bus &layout, bool draft) {
    auto old = layout;
    QMap<QString, OBSSceneItem> byId;
    bool changed = false;
    bool repair = false;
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
        if (id.isEmpty() || !owners.contains(id) || byId.contains(id) ||
            (inputs.contains(id) && inputs.value(id).Get() != src) || (draft && !inputs.contains(id))) {
            repair = true;
            continue;
        }
        byId[id] = i;
        if (obs_sceneitem_visible(i)) {
            visibleItems.prepend(id);
            layout.append({id, capture(i)});
        }
    }
    for (auto &l : state.layers) {
        for (auto &c : l.choices) {
            auto i = byId.value(c.id);
            if (!i) {
                if (draft && inputs.contains(c.id)) {
                    repair = true;
                    if (auto *prior = findCue(old, c.id))
                        layout << *prior;
                }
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

                // A swap can return a previous on-air framing of this same
                // tile. Only an actual edit should change future recalls.
                if (!cue || !(frame == cue->frame)) {
                    changed |= !(frame == c.frame);
                    c.frame = frame;
                }
            }
        }
    }
    if (draft && !repair) {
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
    if (draft) {
        if (repair) {
            // Insert missing managed references without losing native edits.
            if (old.size() == layout.size() && std::all_of(old.begin(), old.end(), [&](const Cue &c) {
                    return findCue(layout, c.choice);
                })) {
                Bus ordered;
                for (const auto &c : old)
                    ordered << *findCue(layout, c.choice);
                layout = ordered;
            } else
                state.restack();
        }
        const bool expanded = state.completeGroups();
        if (repair || expanded)
            changed |= write(route.preview);
    }
    return changed || old != layout;
}
OBSSceneItem Mixer::item(const QString &id) const {
    if (id.isEmpty())
        return {};
    auto find = [&](int bank) -> OBSSceneItem {
        for (auto &i : items(scene(bank)))
            if (key(i) == id)
                return i;
        return {};
    };
    // Native Swap can put an ordinary scene in Preview. The bank just
    // taken still holds the tile transforms, even for its hidden items.
    if (route.studio && route.preview < 0 && route.program >= 0) {
        if (auto current = find(route.program))
            return current;
    }
    if ((!route.studio || !inputs.contains(id)) && route.program >= 0 && findCue(state.program, id))
        return find(route.program);
    if (route.studio && route.preview >= 0 && inputs.contains(id)) {
        auto current = find(route.preview);
        if (current)
            return current;
    }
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
        obs_sceneitem_select(i, key(i) == id && obs_sceneitem_visible(i));
}
Placement Mixer::placement(const QString &id, QSize size) const {
    auto i = item(id);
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
        if (obs_frontend_preview_program_mode_active())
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
        next.interruptible = !next.studio && dst && dst.Get() == named.Get() && identify(dst) >= 0 &&
                             dst.Get() == scene(identify(dst)).Get();
    }
    if (!next.studio)
        transitionStopped();
    next.busy |= awaitingStop;
    const bool entering = !resuming && !route.studio && next.studio;
    bool changed = !(route == next);
    route = next;
    if (route.busy)
        return changed;
    unlock();
    if (resuming ||
        std::any_of(inputs.begin(), inputs.end(), [](const auto &s) { return obs_source_removed(s); }))
        changed |= resolveInputs();
    if (!route.studio) {
        following = false;
        if (route.program >= 0) {
            state.live = route.program;
            changed |= read(out, state.program, false);
            for (auto &l : state.layers)
                for (auto &c : l.choices)
                    if (auto *cue = findCue(state.program, c.id))
                        c.frame = cue->frame;
            state.programOrder = state.order();
        } else
            state.program.clear();
        state.preview = state.program;
        changed |= state.retireRemoved();
        if (!pendingSelection.isEmpty()) {
            auto id = std::exchange(pendingSelection, QString{});
            if (findCue(state.program, id))
                select(id);
        }
    } else {
        pendingSelection.clear();
        bool took = route.program >= 0 && route.program != state.live && following && !resuming;
        if (took)
            state.take();
        if (route.program >= 0) {
            state.live = route.program;
            changed |= read(out, state.program, false);
        } else
            state.program.clear();
        changed |= state.retireRemoved();
        // Never move the monitors on activation. On a native Take, OBS
        // has already applied Swap before the frontend stop boundary.
        if (route.program >= 0 && route.preview == route.program && (took || entering)) {
            state.reset();
            state.completeGroups();
            if (route.duplicate && write(1 - state.live)) {
                obs_frontend_set_current_preview_scene(scene(1 - state.live));
                route.preview = 1 - state.live;
            }
        } else if (took && route.preview < 0) {
            // Swap returned an ordinary scene. The first Plate edit should
            // build on the picture just taken, without changing Preview yet.
            state.reset();
        } else if (took && offAir()) {
            state.completeGroups();
            write(route.preview);
        }
        if (route.program < 0 && route.preview >= 0)
            state.live = 1 - route.preview;
        following = offAir();
        // Studio can display the public scene in Preview while a private
        // snapshot of that same scene is on air. Adopt actual edits on
        // re-entry, then use the other bank on the first Plate cue.
        if (following || (route.duplicate && route.preview >= 0 && route.preview == route.program &&
                          !obs_source_active(pre)))
            changed |= read(scene(route.preview), state.preview, true);
    }
    if (!state.scenes[0].isEmpty())
        watchTransitions();
    resuming = false;
    return changed;
}
bool Mixer::editable() const {
    return ready() && (!route.busy || route.interruptible) && (!route.studio || route.duplicate);
}
bool Mixer::offAir() const {
    return route.studio && route.duplicate && !route.busy && route.preview >= 0 &&
           route.preview != route.program && ready() && !obs_source_active(scene(route.preview));
}
bool Mixer::setup() {
    for (int i = 0; i < 2; i++) {
        if (scene(i))
            continue;
        QString base = i ? "[Plate] Scene B" : "[Plate] Scene A";
        QString name = base;
        for (int n = 2;; n++) {
            OBSSourceAutoRelease other = obs_get_source_by_name(name.toUtf8());
            if (!other)
                break;
            name = base + " " + QString::number(n);
        }
        OBSSceneAutoRelease sc = obs_scene_create(name.toUtf8());
        if (!sc) {
            blog(LOG_ERROR, "[Plate 05] obs_scene_create failed bank=%d", i);
            error = "Something went wrong when initializing Plate. Error code: 05.";
            return false;
        }
        auto *s = obs_scene_get_source(sc);
        state.scenes[i] = obs_source_get_uuid(s);
        OBSDataAutoRelease d = obs_source_get_private_settings(s);
        obs_data_set_string(d, "plate_bank", state.scenes[i].toUtf8());
    }
    initialize();
    return true;
}

bool Mixer::stage(const std::function<void(Stack &)> &edit, bool cue) {
    auto before = route;
    sync();
    if (!editable() || before.studio != route.studio)
        return false;
    error.clear();
    auto next = state;
    OBSSourceAutoRelease tr = obs_get_output_source(0);
    OBSSourceAutoRelease dst =
        route.interruptible ? obs_transition_get_source(tr, OBS_TRANSITION_SOURCE_B) : nullptr;
    if (route.interruptible && !dst)
        return false;
    if (dst) {
        next.program = next.preview;
        next.live = identify(dst);
    }
    auto old = next.preview;
    edit(next);
    if (!error.isEmpty())
        return false;
    next.completeGroups();
    const bool take = !route.studio && (next.preview != old || (cue && route.program < 0 && !dst));
    // Validate before retiring a transition. Metadata and invalid operations
    // must never interrupt a blend.
    if (dst && !take)
        return false;
    if (dst) {
        for (const auto &c : next.preview) {
            const auto src = inputs.value(c.choice);
            if (!src || obs_source_removed(src))
                return false;
        }
    }
    const int bank = 1 - next.live;
    auto spare = scene(bank);
    if (!spare)
        return false;
    if (dst) {
        OBSSourceAutoRelease named = obs_frontend_get_current_scene();
        if (dst.Get() != named.Get() || bank < 0 || bank > 1)
            return false;
        // Keep B active as obs_transition_set releases both children.
        obs_source_inc_active(dst);
        obs_transition_set(tr, dst);
        obs_source_dec_active(dst);
        obs_enter_graphics();
        obs_leave_graphics();
        OBSSourceAutoRelease actual = obs_transition_get_source(tr, OBS_TRANSITION_SOURCE_A);
        OBSSourceAutoRelease other = obs_transition_get_source(tr, OBS_TRANSITION_SOURCE_B);
        if (other || actual.Get() != dst.Get())
            return false;
        route.program = next.live;
        route.busy = route.interruptible = false;
    }
    auto previous = state;
    state = std::move(next);
    resolveInputs();
    if (!error.isEmpty() || !write(bank)) {
        state = std::move(previous);
        resolveInputs();
        return false;
    }
    if (route.studio) {
        if ((cue || state.preview != old) && route.preview != bank) {
            obs_frontend_set_current_preview_scene(spare);
            following = true;
        }
    } else if (take) {
        obs_frontend_set_current_scene(spare);
    }
    sync();
    return true;
}
} // namespace plate
