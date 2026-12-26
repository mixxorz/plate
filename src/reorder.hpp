#pragma once

#include <QList>
#include <QScrollArea>
#include <QTimer>
#include <functional>

namespace plate {
// One ordered group per axis: the layer names, or the shots of a single layer.
// Keep the gesture inside the dock so native buttons retain normal click,
// keyboard and context menu behavior without starting a nested drag event loop.
class Reorder final : public QObject {
    QWidget *body;
    QScrollArea *scroll;
    Qt::Orientation axis;
    std::function<void(int, int)> move;
    QList<QWidget *> handles;
    QWidget *marker;
    QTimer pan;
    QPoint start, pointer;
    int from = -1;
    bool dragging = false;

    bool eventFilter(QObject *, QEvent *) override;
    int destination();
    void cancel();

  public:
    Reorder(QWidget *, QScrollArea *, Qt::Orientation, std::function<void(int, int)>);
    void add(QWidget *);
};
} // namespace plate
