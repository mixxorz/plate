#pragma once
#include "activation.hpp"
#include "meters.hpp"
#include "monitor.hpp"
#include <QAction>
#include <QBoxLayout>
#include <QDockWidget>
#include <QLabel>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QSlider>
#include <QTimer>
#include <memory>

namespace plate {
class Reorder;
class Surface : public QObject {
    friend class Reorder;
    QPointer<Reorder> gestures, gridGestures;
    QSet<QString> selection, layoutSelection;
    QString anchor, layoutAnchor;
    struct Panel {
        QPointer<QWidget> root, original;
        QPointer<QDockWidget> dock;
        QString title, action;
        bool wasDisabled = false;
        QScrollArea *scroll;
        QLabel *status;
        QPushButton *add;
        QHBoxLayout *bar;
    } layers, layouts;
    QPointer<QAction> mode;
    QByteArray saved;
    StudioOptions options;
    bool studioChecked = false;
    bool ensureOptions();
    void fail(QString, QString);
    void setMode(bool);
    void detach();
    bool eventFilter(QObject *, QEvent *) override;
    QLabel *thumbnailLabel = nullptr;
    QSlider *thumbnailSize = nullptr;
    std::unique_ptr<Mixer> mix;
    std::unique_ptr<Monitor> monitor;
    Meters meters;

    QTimer timer;
    Frames cache;
    struct Thumbnail {
        QStringList keys, choices;
        QLabel *picture;
        bool removed = false;
    };
    QList<Thumbnail> thumbnails;
    QSize videoSize;
    // Implicitly shared catalog at the last rebuild. Bus state stays in Mixer.
    int drawnScale = 0;
    QList<Layer> drawnLayers;
    QList<Preset> drawnPresets;
    QMap<int, QStringList> drawnSummaries;
    QList<std::function<void(const Bus *, const Bus *)>> tallies;
    QPointer<QWidget> editor;

    bool configured = false, refresh = false;
    void dropFiles(const QStringList &, const QPoint &);
    Panel panel(QString);
    void poll();
    void draw();
    void reorder(int bank, int from, int row, int gap, QString into);
    void reorderLayouts(int bank, int gap);
    void removeLayouts(QSet<QString>);
    void removeTiles(QSet<QString> ids);
    void updatePicture(const Thumbnail &);
    void cueTile(QString, bool toggle);
    void stage(const std::function<void(Stack &)> &, bool cue = false);
    void editLayer(QString, const std::function<void(Layer &, Stack &)> &, bool cue = false);
    void confirmRemoval(QString, QString, std::function<void()>);
    void ask(QString, QString, QString, std::function<void(QString)>, bool uniqueSource = false);
    void sourceMenu(QString, QPoint);
    void layerMenu(QString, QPoint);
    void groupMenu(QString, QPoint, QString);
    void changeLane(QString, const std::function<void(Layer &)> &);
    void tileMenu(QString, QPoint, QString);
    void presetMenu(int, QPoint);
    void addChoice(QString, Choice);
    void selectNewTile(const QString &);
    void createSource(QString, QString, QString);
    void sourceDialog(QString, QString);

  public:
    Surface();
    void clear();
    void tbarMoved();
    void transitionStopped();
    ~Surface() override;
    void load(const QByteArray &);
    QByteArray save();
};
} // namespace plate
