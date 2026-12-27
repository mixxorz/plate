#include "stack.hpp"
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

namespace plate {
Choice Choice::duplicate(QString label) const {
    auto tile = *this;
    if (source.isEmpty())
        tile.graphic = asset();
    tile.name = label;
    tile.id = uid();
    return tile;
}
const Choice *Layer::find(const QString &key) const {
    for (const auto &c : choices)
        if (c.id == key)
            return &c;
    return nullptr;
}
QStringList Stack::order() const {
    QStringList ids;
    for (auto &l : layers)
        ids << l.id;
    return ids;
}
void Stack::take() {
    auto previous = programOrder;
    programOrder = order();
    preview.swap(program);
    live = 1 - live;
    fresh = true;
    restoreOrder(previous);
}
void Stack::reset() {
    preview = program;
    restoreOrder(programOrder);
    fresh = false;
}
void Stack::restoreOrder(const QStringList &ids) {
    QList<Layer> original;
    for (const auto &id : ids)
        for (const auto &l : layers)
            if (l.id == id)
                original << l;
    for (const auto &l : layers)
        if (!ids.contains(l.id))
            original << l;
    layers = original;
}
Layout Stack::memory() const {
    Layout m;
    for (const auto &l : layers)
        if (!l.independent && !l.choices.isEmpty())
            m[l.id] = preview.value(l.id).visible ? preview.value(l.id).choice : QString{};
    return m;
}
Layout Stack::included(const Layout &saved) const {
    Layout active;
    for (const auto &l : layers)
        if (!l.independent && saved.contains(l.id))
            active[l.id] = saved.value(l.id);
    return active;
}
bool Stack::matches(const Layout &m, const Bus &bus) const {
    const auto active = included(m);
    for (auto it = active.cbegin(); it != active.cend(); ++it) {
        const auto cue = bus.value(it.key());
        if ((cue.visible ? cue.choice : QString{}) != it.value())
            return false;
    }
    return !active.isEmpty();
}
void Stack::recall(const Layout &m) {
    for (const auto &l : layers) {
        if (l.independent || !m.contains(l.id))
            continue;
        if (const auto *tile = l.find(m.value(l.id)))
            preview[l.id] = {tile->id, true, tile->frame};
        else
            preview[l.id].visible = false;
    }
}
void Stack::erase(const QString &id) {
    if (program.value(id).visible)
        return;
    layers.removeIf([&](auto &l) { return id == l.id; });
    for (auto &p : presets)
        p.layout.remove(id);
    preview.remove(id);
    program.remove(id);
    programOrder.removeAll(id);
}

bool Frame::operator==(const Frame &o) const {
    // OBS 31+ converts relative scene coordinates back to canvas pixels.
    return qAbs(x - o.x) < .01 && qAbs(y - o.y) < .01 && qAbs(width - o.width) < .01 &&
           qAbs(height - o.height) < .01 && qAbs(sx - o.sx) < .00001 && qAbs(sy - o.sy) < .00001 &&
           qAbs(rotation - o.rotation) < .001 && align == o.align && bounds == o.bounds &&
           anchor == o.anchor && clip == o.clip && left == o.left && right == o.right && top == o.top &&
           bottom == o.bottom && filter == o.filter && blend == o.blend && method == o.method;
}
QJsonArray Frame::encode() const {
    return {x,      y,    sx,   sy,  rotation, align,  bounds, anchor, width,
            height, clip, left, top, right,    bottom, filter, blend,  method};
}
Frame Frame::decode(QJsonArray a) {
    if (a.size() != 18)
        return {};
    auto f = [&](int i) { return float(qBound(-1000000., a.at(i).toDouble(), 1000000.)); };
    auto n = [&](int i, int max) { return qBound(0, a.at(i).toInt(), max); };
    return {f(0),
            f(1),
            f(2),
            f(3),
            f(4),
            n(5, 15),
            n(6, 6),
            n(7, 15),
            qMax(0.f, f(8)),
            qMax(0.f, f(9)),
            a.at(10).toBool(),
            n(11, 1000000),
            n(12, 1000000),
            n(13, 1000000),
            n(14, 1000000),
            n(15, 5),
            n(16, 6),
            n(17, 1)};
}
static QJsonObject encode(const Bus &m) {
    QJsonObject o;
    for (auto it = m.begin(); it != m.end(); ++it)
        o[it.key()] = QJsonArray{it->choice, it->visible, it->frame.encode()};
    return o;
}
static Bus decode(QJsonObject o, QSize size) {
    Bus m;
    for (auto it = o.begin(); it != o.end(); ++it) {
        auto a = it.value().toArray();
        if (a.size() != 3 && a.size() != 7)
            continue;
        Frame f;
        if (a.size() == 7) {
            // Versions 1 and 2 used a percentage box with centered fit or fill.
            auto pixels = [&](int i, int length) {
                return qBound(0., a.at(i).toDouble(), 100.) * length / 100.;
            };
            f.x = pixels(2, size.width());
            f.y = pixels(3, size.height());
            f.width = pixels(4, size.width());
            f.height = pixels(5, size.height());
            f.clip = a.at(6).toBool();
            f.bounds = f.clip ? 3 : 2;
        } else
            f = Frame::decode(a.at(2).toArray());
        m[it.key()] = {a.at(0).toString(), a.at(1).toBool(), f};
    }
    return m;
}
QByteArray Stack::save() const {
    QJsonArray rows, memories;
    for (auto &l : layers) {
        QJsonArray choices;
        for (auto &c : l.choices)
            choices.append(QJsonObject{{"name", c.name},
                                       {"source", c.source},
                                       {"subtitle", c.subtitle},
                                       {"id", c.id},
                                       {"title", c.title},
                                       {"graphic", c.graphic},
                                       {"pending", c.pending},
                                       {"mediaAudio", c.nativeAudio},
                                       {"frame", c.frame.encode()}});
        rows.append(QJsonObject{{"name", l.name},
                                {"id", l.id},
                                {"choices", choices},
                                {"independent", l.independent},
                                {"collapsed", l.collapsed}});
    }
    for (const auto &p : presets) {
        QJsonObject ids;
        for (auto it = p.layout.cbegin(); it != p.layout.cend(); ++it)
            ids[it.key()] = it.value();
        memories.append(QJsonObject{{"name", p.name}, {"layout", ids}});
    }
    return QJsonDocument(QJsonObject{{"version", 4},
                                     {"fallback", fallback},
                                     {"sceneA", scenes[0]},
                                     {"sceneB", scenes[1]},
                                     {"live", live},
                                     {"thumbnailScale", thumbnailScale},
                                     {"fresh", fresh},
                                     {"layers", rows},
                                     {"presets", memories},
                                     {"preview", encode(preview)},
                                     {"program", encode(program)},
                                     {"order", QJsonArray::fromStringList(programOrder)}})
        .toJson(QJsonDocument::Compact);
}
bool Stack::load(const QByteArray &data, QSize size) {
    auto root = QJsonDocument::fromJson(data).object();
    int version = root["version"].toInt();
    if ((version < 1 || version > 4) || !root["layers"].isArray())
        return false;
    Stack s;
    s.scenes[0] = root["sceneA"].toString();
    s.scenes[1] = root["sceneB"].toString();
    s.fallback = root["fallback"].toString();
    if (version < 3) {
        s.scenes[0].clear();
        s.scenes[1].clear();
    }
    s.thumbnailScale = qBound(minScale, root["thumbnailScale"].toInt(s.thumbnailScale), maxScale);
    s.live = root["live"].toInt() == 1 ? 1 : 0;
    s.fresh = root["fresh"].toBool();
    for (auto r : root["layers"].toArray()) {
        auto o = r.toObject();
        Layer l{o["name"].toString(), o["id"].toString()};
        if (QUuid(l.id).isNull() || s.order().contains(l.id))
            return false;
        // Versions 1 and 2 treated an omitted flag as participating in layouts.
        l.independent = o["independent"].toBool(false);
        l.collapsed = o["collapsed"].toBool();
        for (auto v : o["choices"].toArray()) {
            auto c = v.toObject();
            Choice ch{c["name"].toString(), c["source"].toString(), c["subtitle"].toString(),
                      c["id"].toString(), c["title"].toBool()};
            if (QUuid(ch.id).isNull() || ch.id != QUuid(ch.id).toString(QUuid::WithoutBraces) ||
                l.find(ch.id))
                return false;
            ch.frame = Frame::decode(c["frame"].toArray());
            ch.graphic = c["graphic"].toString();
            if (!ch.graphic.isEmpty() && (QUuid(ch.graphic).isNull() ||
                                          QUuid(ch.graphic).toString(QUuid::WithoutBraces) != ch.graphic))
                return false;
            ch.pending = c["pending"].toBool();
            ch.nativeAudio = c["mediaAudio"].toBool();
            l.choices << ch;
        }
        s.layers << l;
    }
    s.preview = decode(root["preview"].toObject(), size);
    s.program = decode(root["program"].toObject(), size);
    for (auto id : root["order"].toArray())
        s.programOrder << id.toString();
    if (version < 3)
        for (auto &l : s.layers)
            for (auto &c : l.choices)
                c.frame = s.preview.value(l.id).frame;
    // Older layouts could store several crops of one tile. Preserve each
    // distinct framing once, using the same OBS input or immutable graphic.
    QMap<QString, QStringList> variants;
    for (QJsonValue value : root["presets"].toArray()) {
        Preset preset{value["name"].toString(), {}};
        auto saved = value["layout"].toObject();
        if (version == 4) {
            for (auto it = saved.begin(); it != saved.end(); ++it)
                preset.layout[it.key()] = it.value().toString();
        } else {
            const auto old = decode(saved, size);
            for (auto &l : s.layers) {
                if (!old.contains(l.id))
                    continue;
                auto cue = old.value(l.id);
                const auto *base = l.find(cue.choice);
                QString id = cue.choice;
                if (base && !(base->frame == cue.frame)) {
                    auto &ids = variants[base->id];
                    id.clear();
                    for (auto &candidate : ids)
                        if (l.find(candidate)->frame == cue.frame)
                            id = candidate;
                    if (id.isEmpty()) {
                        auto tile = base->duplicate(base->name + " · " + preset.name);
                        tile.frame = cue.frame;
                        tile.pending = true;
                        id = tile.id;
                        ids << id;
                        l.choices << tile;
                    }
                }
                preset.layout[l.id] = cue.visible ? id : QString{};
            }
        }
        s.presets << preset;
    }
    *this = s;
    return true;
}
} // namespace plate
