#pragma once
#include "monitor.hpp"
#include <QBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QScrollArea>
#include <QWidget>
#include <memory>

namespace plate {
class Screen;
class Shot;
class Surface : public QWidget {
    Mixer &mix;
    Stack &s;
    std::unique_ptr<Monitor> monitor;
    QTimer timer;
    QMap<QString, QImage> cache;
    QList<Shot *> shots;
    Screen *preview, *program;
    QPushButton *live, *build, *cut, *fade, *add, *store;
    QScrollArea *rows, *layouts;
    QHBoxLayout *body;
    QWidget *inspector = nullptr;
    QLabel *output, *status, *previewTitle, *programTitle;
    QString selected, message;
    bool editing = false;
    int duration = 400;
    Layer *layer();
    void updateScreens();
    void changed();
    void redraw();
    void drawLayers();
    void drawLayouts();
    void inspect();
    void addChoice(Choice);
    void pickSource();
    void pickImage();
    void title();
    void ask(QString label, QString value, std::function<void(QString)> done);
    void switchBus(int ms);
    void showEvent(QShowEvent *) override;
    void hideEvent(QHideEvent *) override;

  public:
    explicit Surface(Mixer &m, QWidget *owner);
};
} // namespace plate
