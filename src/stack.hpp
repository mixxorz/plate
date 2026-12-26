#pragma once

#include <QList>
#include <QMap>
#include <QRectF>
#include <QString>
#include <QUuid>

namespace plate {
inline QString uid() { return QUuid::createUuid().toString(QUuid::WithoutBraces); }

// A choice is immutable. Revisions receive new IDs even if the label is unchanged.
struct Choice {
    QString name, source, subtitle, id = uid();
    bool title = false;
};
struct Layer {
    QString name, id = uid();
    QList<Choice> choices;
    // Keep the persisted flag in its original sense. Only new layers default to independent.
    bool independent = true;
    const Choice *find(const QString &key) const;
};
struct Cue {
    QString choice;
    bool visible = false;
    QRectF box{0, 0, 100, 100};
    bool fill = false;
    bool operator==(const Cue &other) const {
        return choice == other.choice && visible == other.visible && box == other.box && fill == other.fill;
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
    QString scenes[2];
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
    bool load(const QByteArray &);
};
} // namespace plate
