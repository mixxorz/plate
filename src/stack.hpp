#pragma once

#include <QJsonArray>
#include <QList>
#include <QMap>
#include <QSet>
#include <QSize>
#include <QString>
#include <QUuid>

namespace plate {
inline QString uid() { return QUuid::createUuid().toString(QUuid::WithoutBraces); }

// Absolute OBS canvas coordinates. Keep enum values in the saved format.
struct Frame {
    float x = 0, y = 0, sx = 1, sy = 1, rotation = 0;
    int align = 5, bounds = 0, anchor = 0;
    float width = 0, height = 0;
    bool clip = false;
    int left = 0, top = 0, right = 0, bottom = 0, filter = 0, blend = 0, method = 0;
    bool operator==(const Frame &) const;
    QJsonArray encode() const;
    static Frame decode(QJsonArray);
};
struct Choice {
    QString name, source, id = uid();
    Frame frame;
    bool operator==(const Choice &o) const {
        return id == o.id && name == o.name && source == o.source && frame == o.frame;
    }
    Choice duplicate(QString label) const;
};
struct TileGroup {
    QString name;
    QStringList members;
    QString id = uid();
    bool expanded = false;
    bool operator==(const TileGroup &o) const {
        return id == o.id && name == o.name && expanded == o.expanded && members == o.members;
    }
};
struct Layer {
    QString id = uid();
    QList<Choice> choices;
    QList<TileGroup> groups;
    QString color;
    const TileGroup *group(const QString &key) const;
    bool canGroup(const QSet<QString> &) const;
    void syncGroups();
    // Keep the persisted flag in its original sense. New layers participate in layouts.
    bool independent = false;
    bool collapsed = false;
    // Native scene items may outlive the tile on a bus. Keep just the tally labels.
    QMap<QString, QString> removed; // tile ID to caption
    bool operator==(const Layer &o) const {
        return id == o.id && color == o.color && independent == o.independent && collapsed == o.collapsed &&
               choices == o.choices && groups == o.groups && removed == o.removed;
    }
    bool owns(const QString &id) const { return find(id) || removed.contains(id); }
    const Choice *find(const QString &key) const;
};
struct Cue {
    QString choice;
    Frame frame;
    bool operator==(const Cue &other) const { return choice == other.choice && frame == other.frame; }
};
// Visible native items, bottom first. A Take can return an earlier stacking order.
using Bus = QList<Cue>;
const Cue *findCue(const Bus &, const QString &);
QStringList visible(const Layer &, const Bus &);
// An empty list explicitly clears a lane. An omitted lane stays unchanged.
using Layout = QMap<QString, QStringList>;
struct Preset {
    QString name;
    Layout layout;
    QString id = uid(); // Session identity for selection across reorder and rename.
    bool operator==(const Preset &o) const { return id == o.id && name == o.name && layout == o.layout; }
};
struct Stack {
    QList<Layer> layers; // top first
    QList<Preset> presets;
    Bus preview, program;
    QStringList programOrder;
    QString scenes[2];
    // Dock preferences never participate in cues or layout recall.
    static constexpr int minScale = 4, maxScale = 9;
    int thumbnailScale = 6; // 16 x 9 pixel units
    int live = 1;
    QStringList order() const;
    void take();
    void reset();
    void restoreOrder(const QStringList &);
    void choose(const Layer &, const QStringList &);
    void toggle(const Layer &, const QStringList &);
    QSet<QString> leaves(QSet<QString>) const;
    void restack(const Layer *only = nullptr);
    bool completeGroups();
    bool retireRemoved();
    Layout memory() const;
    bool matches(const Layout &, const Bus &) const;
    Layout included(const Layout &) const;
    void recall(const Layout &);
    bool moveTiles(const QSet<QString> &, int row, int gap, const QString &into = {});
    bool removeTiles(const QSet<QString> &);
    void erase(const QString &layer);
    QByteArray save() const;
    bool load(const QByteArray &);
};
} // namespace plate
