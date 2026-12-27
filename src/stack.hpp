#pragma once

#include <QJsonArray>
#include <QList>
#include <QMap>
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
    QString name, source, subtitle, id = uid();
    bool title = false;
    Frame frame;
};
struct Layer {
    QString name, id = uid();
    QList<Choice> choices;
    // Keep the persisted flag in its original sense. Only new layers default to independent.
    bool independent = false;
    bool collapsed = false;
    const Choice *find(const QString &key) const;
};
struct Cue {
    QString choice;
    bool visible = false;
    Frame frame;
    bool operator==(const Cue &other) const {
        return choice == other.choice && visible == other.visible && frame == other.frame;
    }
};
using Layout = QMap<QString, Cue>;
struct Preset {
    QString name;
    Layout layout;
};
struct Stack {
    QList<Layer> layers; // top first
    QList<Preset> presets;
    Layout preview, program;
    QStringList programOrder;
    QString scenes[2], fallback;
    // Dock preferences never participate in cues or layout recall.
    static constexpr int minScale = 4, maxScale = 9;
    int thumbnailScale = 6; // 16 x 9 pixel units
    int live = 1;
    bool fresh = false;
    QStringList order() const;
    void take();
    void reset();
    void restoreOrder(const QStringList &);
    Layout memory() const;
    Layout included(const Layout &) const;
    void recall(const Layout &);
    void erase(const QString &layer);
    QByteArray save() const;
    bool load(const QByteArray &, QSize canvas = {1920, 1080});
};
} // namespace plate
