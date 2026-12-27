#pragma once
#include "monitor.hpp"
#include <QBoxLayout>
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
        QPointer<QWidget> root;
        QScrollArea *scroll;
        QLabel *status;
        QPushButton *add;
        QHBoxLayout *bar;
    } layers, layouts;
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
    bool configured = false;
    Panel panel(const char *, const char *, QString);
    void poll();
    void draw();
    void reorder(int bank, const QString &layer, int from, int to);
    void updatePicture(const Thumbnail &);
    void stage(const std::function<void(Stack &)> &);
    void editLayer(QString, const std::function<void(Layer &, Cue &)> &);
    void ask(QString, QString, std::function<void(QString)>);
    void layerMenu(QString, QPoint, QString choice = {});
    void presetMenu(int, QPoint);
    void addChoice(QString, Choice);
    void pickSource(QString);
    void pickImage(QString);
    void title(QString);
    void createSource(QString, QString, QString);
    void sourceDialog(QString, QString);

  public:
    Surface();
    void clear();
    void ensureLoaded() {
        if (!mix)
            load({});
    }
    void load(const QByteArray &);
    QByteArray save() const;
};
} // namespace plate
