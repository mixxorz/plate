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
    // Round-trip the original text metadata of legacy PNGs unchanged.
    QString name, source, subtitle, id = uid();
    bool title = false;
    Frame frame;
    QString graphic;      // Legacy PNG shared between tile framings.
    bool pending = false; // Migrated tile awaiting its first off-air write.
    // Preserve the routing of older video-only tiles on load.
    bool nativeAudio = true;
    QString asset() const { return graphic.isEmpty() ? id : graphic; }
    Choice duplicate(QString label) const;
};
struct TileGroup {
    QString name;
    QStringList members;
    QString id = uid();
    bool expanded = false;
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
    bool fresh = false;
    QStringList order() const;
    void take();
    void reset();
    void restoreOrder(const QStringList &);
    void choose(const Layer &, const QStringList &);
    void toggle(const Layer &, const QStringList &);
    QSet<QString> leaves(QSet<QString>) const;
    void restack(const Layer *only = nullptr);
    int unsavableLane() const;
    Layout memory() const;
    bool matches(const Layout &, const Bus &) const;
    Layout included(const Layout &) const;
    void recall(const Layout &);
    QString moveTiles(const QSet<QString> &, int row, int gap, const QString &into = {});
    QString removeTiles(const QSet<QString> &);
    void erase(const QString &layer);
    QByteArray save() const;
    bool load(const QByteArray &, QSize canvas = {1920, 1080});
};
} // namespace plate
