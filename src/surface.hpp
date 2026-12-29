#pragma once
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
class Surface : public QObject {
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
    void setMode(bool);
    void detach();
    bool eventFilter(QObject *, QEvent *) override;
    QPushButton *returnScene = nullptr;
    void arrangeFooter();
    QLabel *thumbnailLabel = nullptr;
    QSlider *thumbnailSize = nullptr;
    std::unique_ptr<Mixer> mix;
    std::unique_ptr<Monitor> monitor;
    QByteArray unavailable;
    QTimer timer;
    Frames cache;
    struct Thumbnail {
        QString key;
        QString choice;
        QLabel *picture;
    };
    QList<Thumbnail> thumbnails;
    QSize videoSize;
    QPointer<QWidget> editor;
    QString message;
    bool configured = false, refresh = false;
    void dropFiles(const QStringList &, const QPoint &);
    void chooseLayers();
    Panel panel(QString);
    void poll();
    void draw();
    void reorder(int bank, const QString &layer, int from, int to);
    void updatePicture(const Thumbnail &);
    void stage(const std::function<void(Stack &)> &);
    void editLayer(QString, const std::function<void(Layer &, Cue &)> &);
    void confirmRemoval(QString, std::function<void(Stack &)>);
    void ask(QString, QString, std::function<void(QString)>);
    void sourceMenu(QString, QPoint);
    void layerMenu(QString, QPoint);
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
