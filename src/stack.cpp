#include "stack.hpp"
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

namespace plate {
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
        if (!l.independent)
            m[l.id] = preview.value(l.id);
    return m;
}
Layout Stack::included(const Layout &saved) const {
    Layout active;
    for (const auto &l : layers)
        if (!l.independent && saved.contains(l.id))
            active[l.id] = saved.value(l.id);
    return active;
}
void Stack::recall(const Layout &m) { preview.insert(included(m)); }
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

static QJsonObject encode(const Layout &m) {
    QJsonObject o;
    for (auto it = m.begin(); it != m.end(); ++it) {
        auto &c = it.value();
        auto b = c.box;
        o[it.key()] = QJsonArray{c.choice, c.visible, b.x(), b.y(), b.width(), b.height(), c.fill};
    }
    return o;
}
static Layout decode(QJsonObject o) {
    Layout m;
    for (auto it = o.begin(); it != o.end(); ++it) {
        auto a = it.value().toArray();
        if (a.size() != 7)
            continue;
        QRectF box(qBound(0., a[2].toDouble(), 98.), qBound(0., a[3].toDouble(), 98.), 1, 1);
        box.setWidth(qBound(2., a[4].toDouble(), 100. - box.x()));
        box.setHeight(qBound(2., a[5].toDouble(), 100. - box.y()));
        m[it.key()] = {a[0].toString(), a[1].toBool(), box, a[6].toBool()};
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
                                       {"title", c.title}});
        rows.append(QJsonObject{
            {"name", l.name}, {"id", l.id}, {"choices", choices}, {"independent", l.independent}});
    }
    for (auto &p : presets)
        memories.append(QJsonObject{{"name", p.name}, {"layout", encode(p.layout)}});
    return QJsonDocument(QJsonObject{{"version", 2},
                                     {"sceneA", scenes[0]},
                                     {"sceneB", scenes[1]},
                                     {"live", live},
                                     {"fresh", fresh},
                                     {"layers", rows},
                                     {"presets", memories},
                                     {"preview", encode(preview)},
                                     {"program", encode(program)},
                                     {"order", QJsonArray::fromStringList(programOrder)}})
        .toJson(QJsonDocument::Compact);
}
bool Stack::load(const QByteArray &data) {
    auto root = QJsonDocument::fromJson(data).object();
    int version = root["version"].toInt();
    if ((version != 1 && version != 2) || !root["layers"].isArray())
        return false;
    Stack s;
    s.scenes[0] = root["sceneA"].toString();
    s.scenes[1] = root["sceneB"].toString();
    s.live = root["live"].toInt() == 1 ? 1 : 0;
    s.fresh = root["fresh"].toBool();
    for (auto r : root["layers"].toArray()) {
        auto o = r.toObject();
        Layer l{o["name"].toString(), o["id"].toString()};
        if (QUuid(l.id).isNull() || s.order().contains(l.id))
            return false;
        // Versions 1 and 2 treated an omitted flag as participating in layouts.
        l.independent = o["independent"].toBool(false);
        for (auto v : o["choices"].toArray()) {
            auto c = v.toObject();
            Choice ch{c["name"].toString(), c["source"].toString(), c["subtitle"].toString(),
                      c["id"].toString(), c["title"].toBool()};
            if (QUuid(ch.id).isNull() || ch.id != QUuid(ch.id).toString(QUuid::WithoutBraces) ||
                l.find(ch.id))
                return false;
            l.choices << ch;
        }
        s.layers << l;
    }
    for (QJsonValue p : root["presets"].toArray())
        s.presets.append(Preset{p["name"].toString(), decode(p["layout"].toObject())});
    s.preview = decode(root["preview"].toObject());
    s.program = decode(root["program"].toObject());
    for (auto id : root["order"].toArray())
        s.programOrder << id.toString();
    *this = s;
    return true;
}
} // namespace plate
