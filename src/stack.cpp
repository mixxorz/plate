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
const TileGroup *Layer::group(const QString &key) const {
    for (const auto &g : groups)
        if (g.id == key || g.members.contains(key))
            return &g;
    return nullptr;
}
bool Layer::canGroup(const QSet<QString> &ids) const {
    return ids.size() > 1 &&
           std::all_of(ids.begin(), ids.end(), [&](const QString &id) { return find(id) && !group(id); });
}
// The catalog is the only stacking order. A group holds references, never
// a second copy of its tiles or of their framing.
void Layer::syncGroups() {
    for (auto &g : groups) {
        QStringList sorted;
        for (const auto &c : std::as_const(choices))
            if (g.members.contains(c.id))
                sorted << c.id;
        g.members = sorted;
    }
    groups.removeIf([](const TileGroup &g) { return g.members.size() < 2; });
}
QSet<QString> Stack::leaves(QSet<QString> ids) const {
    for (const auto &l : layers)
        for (const auto &g : l.groups)
            if (ids.remove(g.id))
                for (const auto &id : g.members)
                    ids.insert(id);
    return ids;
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
const Cue *findCue(const Bus &bus, const QString &id) {
    for (const auto &cue : bus)
        if (cue.choice == id)
            return &cue;
    return nullptr;
}
QStringList visible(const Layer &l, const Bus &bus) {
    QStringList ids;
    for (const auto &cue : bus)
        if (l.owns(cue.choice))
            ids << cue.choice;
    return ids;
}
// Reinsert only the edited lane. Unrelated items, including a returned
// native snapshot that spans several lanes, keep their relative order.
void Stack::restack(const Layer *only) {
    Bus next;
    if (only) {
        for (const auto &cue : std::as_const(preview))
            if (!only->owns(cue.choice))
                next << cue;
    }
    QSet<QString> above;
    for (const auto &l : std::as_const(layers)) {
        if (only && only->id != l.id) {
            for (const auto &c : l.choices)
                above.insert(c.id);
            for (const auto &id : l.removed.keys())
                above.insert(id);
            continue;
        }
        int pos = 0;
        if (only)
            while (pos < next.size() && !above.contains(next.at(pos).choice))
                ++pos;
        for (const auto &cue : std::as_const(preview))
            if (l.removed.contains(cue.choice))
                next.insert(pos++, cue);
        for (const auto &c : l.choices)
            if (auto cue = findCue(preview, c.id))
                next.insert(pos++, *cue);
        if (only)
            break;
    }
    preview = next;
}
void Stack::choose(const Layer &l, const QStringList &ids) {
    preview.removeIf([&](const Cue &cue) { return l.owns(cue.choice); });
    for (const auto &tile : l.choices)
        if (ids.contains(tile.id))
            preview.append({tile.id, tile.frame});
    if (!ids.isEmpty())
        restack(&l);
}
void Stack::toggle(const Layer &l, const QStringList &ids) {
    const bool all =
        std::all_of(ids.begin(), ids.end(), [&](const QString &id) { return findCue(preview, id); });
    if (all)
        preview.removeIf([&](const Cue &cue) { return ids.contains(cue.choice); });
    else
        for (const auto &id : ids)
            if (auto *tile = l.find(id); tile && !findCue(preview, id))
                preview.append({id, tile->frame});
    restack(&l);
}
int Stack::unsavableLane() const {
    for (int i = 0; i < layers.size(); ++i) {
        const auto &l = layers.at(i);
        if (l.independent)
            continue;
        for (const auto &id : l.removed.keys())
            if (findCue(preview, id))
                return i;
    }
    return -1;
}
Layout Stack::memory() const {
    Layout m;
    if (unsavableLane() < 0)
        for (const auto &l : layers)
            if (!l.independent && !l.choices.isEmpty())
                m[l.id] = visible(l, preview);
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
    for (const auto &l : layers) {
        if (!active.contains(l.id))
            continue;
        const auto ids = visible(l, bus);
        const auto &expected = active.value(l.id);
        if (ids.size() != expected.size() ||
            !std::all_of(ids.begin(), ids.end(), [&](const QString &id) { return expected.contains(id); }))
            return false;
    }
    return !active.isEmpty();
}
void Stack::recall(const Layout &m) {
    for (const auto &l : std::as_const(layers)) {
        if (l.independent || !m.contains(l.id))
            continue;
        choose(l, m.value(l.id));
    }
}
// A gap is measured before removing the original tiles. Gather in display
// order, regardless of the order in which the operator selected them.
QString Stack::moveTiles(const QSet<QString> &selected, int row, int gap, const QString &into) {
    const auto ids = leaves(selected);
    if (row < 0 || row >= layers.size() || layers.at(row).collapsed || gap < 0 ||
        gap > layers.at(row).choices.size())
        return "Drop on an expanded layer.";
    const auto dest = layers.at(row);
    const auto target = dest.id;
    QList<Choice> moving;
    int insert = gap;
    for (const auto &l : std::as_const(layers))
        for (int i = 0; i < l.choices.size(); ++i) {
            const auto &tile = l.choices.at(i);
            if (!ids.contains(tile.id))
                continue;
            moving << tile;
            if (l.id == target && i < gap)
                --insert;
        }
    if (moving.size() != ids.size())
        return "Selection changed. Select the tiles again.";

    QList<TileGroup> movingGroups;
    for (auto &l : layers)
        l.groups.removeIf([&](const TileGroup &g) {
            if (!selected.contains(g.id))
                return false;
            movingGroups << g;
            return true;
        });
    // A child dropped on another expanded group joins it. Moving a
    // whole group keeps its identity, including across layers.
    for (auto &l : layers)
        for (auto &g : l.groups) {
            g.members.removeIf([&](const QString &id) { return ids.contains(id); });
            if (l.id == target && g.id == into && movingGroups.isEmpty())
                g.members.append(ids.values());
        }
    layers[row].groups.append(movingGroups);
    for (auto &l : layers) {
        const int count = l.choices.removeIf([&](const Choice &c) { return ids.contains(c.id); });
        if (!count || l.id == target)
            continue;
        for (auto &preset : presets) {
            auto &layout = preset.layout;
            if (!layout.contains(l.id))
                continue;
            for (const auto &id : layout.value(l.id))
                if (ids.contains(id)) {
                    layout[target].append(id);
                    layout[l.id].removeAll(id);
                }
            if (dest.choices.isEmpty() && !layout.contains(target))
                layout[target] = QStringList{};
            if (l.choices.isEmpty())
                layout.remove(l.id);
        }
    }
    for (const auto &c : moving)
        layers[row].choices.insert(insert++, c);
    for (auto &l : layers)
        l.syncGroups();
    if (std::any_of(moving.begin(), moving.end(), [&](const Choice &c) { return findCue(preview, c.id); }))
        restack(&layers.at(row));
    return {};
}
QString Stack::removeTiles(const QSet<QString> &ids) {
    int found = 0;
    for (const auto &l : std::as_const(layers))
        for (const auto &c : l.choices)
            found += ids.contains(c.id);
    if (found != ids.size())
        return "Selection changed. Select the tiles again.";

    for (auto &l : layers) {
        for (const auto &c : std::as_const(l.choices)) {
            if (!ids.contains(c.id))
                continue;
            if (findCue(program, c.id))
                l.removed[c.id] = c.name;
        }
        l.choices.removeIf([&](const Choice &c) { return ids.contains(c.id); });
        l.syncGroups();
    }
    preview.removeIf([&](const Cue &cue) { return ids.contains(cue.choice); });
    for (auto &preset : presets)
        for (auto &selection : preset.layout)
            selection.removeIf([&](const QString &id) { return ids.contains(id); });
    return {};
}
void Stack::erase(const QString &id) {
    for (const auto &l : std::as_const(layers))
        if (l.id == id) {
            if (!visible(l, program).isEmpty())
                return;
            choose(l, {});
        }
    layers.removeIf([&](auto &l) { return id == l.id; });
    for (auto &p : presets)
        p.layout.remove(id);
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
static QJsonArray encode(const Bus &bus) {
    QJsonArray array;
    for (const auto &cue : bus)
        array.append(QJsonArray{cue.choice, cue.frame.encode()});
    return array;
}
struct LegacyCue {
    QString choice;
    bool visible;
    Frame frame;
};
static QMap<QString, LegacyCue> legacy(QJsonObject o, QSize size) {
    QMap<QString, LegacyCue> m;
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
        QJsonObject row{
            {"id", l.id}, {"choices", choices}, {"independent", l.independent}, {"collapsed", l.collapsed}};
        if (!l.color.isEmpty())
            row["color"] = l.color;
        if (!l.groups.isEmpty()) {
            QJsonArray groups;
            for (const auto &g : l.groups)
                groups.append(QJsonObject{{"id", g.id},
                                          {"name", g.name},
                                          {"members", QJsonArray::fromStringList(g.members)},
                                          {"expanded", g.expanded}});
            row["groups"] = groups;
        }
        if (!l.removed.isEmpty()) {
            QJsonObject labels;
            for (auto it = l.removed.cbegin(); it != l.removed.cend(); ++it)
                labels[it.key()] = it.value();
            row["removed"] = labels;
        }
        rows.append(row);
    }
    for (const auto &p : presets) {
        QJsonObject ids;
        for (auto it = p.layout.cbegin(); it != p.layout.cend(); ++it)
            ids[it.key()] = QJsonArray::fromStringList(it.value());
        memories.append(QJsonObject{{"name", p.name}, {"layout", ids}});
    }
    return QJsonDocument(QJsonObject{{"version", 5},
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
    if ((version < 1 || version > 5) || !root["layers"].isArray())
        return false;
    Stack s;
    s.scenes[0] = root["sceneA"].toString();
    s.scenes[1] = root["sceneB"].toString();
    if (version < 3) {
        s.scenes[0].clear();
        s.scenes[1].clear();
    }
    s.thumbnailScale = qBound(minScale, root["thumbnailScale"].toInt(s.thumbnailScale), maxScale);
    s.live = root["live"].toInt() == 1 ? 1 : 0;
    s.fresh = root["fresh"].toBool();
    QSet<QString> tileIds;
    for (auto r : root["layers"].toArray()) {
        auto o = r.toObject();
        Layer l{o["id"].toString()};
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
                tileIds.contains(ch.id))
                return false;
            tileIds.insert(ch.id);
            ch.frame = Frame::decode(c["frame"].toArray());
            ch.graphic = c["graphic"].toString();
            if (!ch.graphic.isEmpty() && (QUuid(ch.graphic).isNull() ||
                                          QUuid(ch.graphic).toString(QUuid::WithoutBraces) != ch.graphic))
                return false;
            ch.pending = c["pending"].toBool();
            ch.nativeAudio = c["mediaAudio"].toBool();
            l.choices << ch;
        }
        l.color = o["color"].toString();
        for (QJsonValue item : o["groups"].toArray()) {
            TileGroup g{item["name"].toString(), {}, item["id"].toString(), item["expanded"].toBool()};
            for (auto id : item["members"].toArray())
                g.members << id.toString();
            const QSet<QString> members(g.members.begin(), g.members.end());
            if (!QUuid(g.id).isNull() && !tileIds.contains(g.id) && l.canGroup(members)) {
                tileIds.insert(g.id);
                l.groups << g;
            }
        }
        l.syncGroups();
        const auto labels = o["removed"].toObject();
        for (auto it = labels.begin(); it != labels.end(); ++it) {
            auto id = it.key();
            if (QUuid(id).isNull() || tileIds.contains(id))
                return false;
            tileIds.insert(id);
            l.removed[id] = it.value().toString();
        }
        s.layers << l;
    }
    auto decode = [&](const QJsonValue &data) {
        Bus bus;
        if (version < 5) {
            for (auto &cue : legacy(data.toObject(), size))
                if (cue.visible)
                    bus.append({cue.choice, cue.frame});
        } else {
            for (const auto &item : data.toArray()) {
                auto a = item.toArray();
                if (a.size() == 2 && tileIds.contains(a.at(0).toString()))
                    bus.append({a.at(0).toString(), Frame::decode(a.at(1).toArray())});
            }
        }
        return bus;
    };
    s.preview = decode(root["preview"]);
    s.program = decode(root["program"]);
    for (auto id : root["order"].toArray())
        s.programOrder << id.toString();
    if (version < 5) {
        s.restack();
        if (version < 3) {
            auto old = legacy(root["preview"].toObject(), size);
            for (auto &l : s.layers)
                for (auto &c : l.choices)
                    c.frame = old.value(l.id).frame;
        }
    }
    // Older layouts could store several crops of one tile. Preserve each
    // distinct framing once, using the same OBS input or immutable graphic.
    QMap<QString, QStringList> variants;
    for (QJsonValue value : root["presets"].toArray()) {
        Preset preset{value["name"].toString(), {}};
        auto saved = value["layout"].toObject();
        if (version >= 4) {
            for (auto it = saved.begin(); it != saved.end(); ++it) {
                auto &selection = preset.layout[it.key()];
                if (version == 4) {
                    if (!it.value().toString().isEmpty())
                        selection << it.value().toString();
                } else {
                    if (!it.value().isArray())
                        return false;
                    for (auto id : it.value().toArray())
                        selection << id.toString();
                }
            }
        } else {
            const auto old = legacy(saved, size);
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
                        auto tile = base->duplicate(base->name + " (" + preset.name + ")");
                        tile.frame = cue.frame;
                        tile.pending = true;
                        id = tile.id;
                        ids << id;
                        l.choices << tile;
                    }
                }
                preset.layout[l.id] = cue.visible ? QStringList{id} : QStringList{};
            }
        }
        s.presets << preset;
    }
    *this = s;
    return true;
}
} // namespace plate
