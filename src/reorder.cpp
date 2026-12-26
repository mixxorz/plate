#include "reorder.hpp"
#include <QAbstractButton>
#include <QApplication>
#include <QMouseEvent>
#include <QScrollBar>

namespace plate {
Reorder::Reorder(QWidget *container, QScrollArea *area, Qt::Orientation orientation,
                 std::function<void(int, int)> drop)
    : QObject(container), body(container), scroll(area), axis(orientation), move(std::move(drop)),
      marker(new QWidget(container)) {
    marker->setAttribute(Qt::WA_TransparentForMouseEvents);
    marker->setAutoFillBackground(true);
    marker->setBackgroundRole(QPalette::WindowText);
    marker->setObjectName("plateDropIndicator");
    marker->hide();
    pan.setInterval(35);
    connect(&pan, &QTimer::timeout, this, [this] {
        auto *view = scroll->viewport();
        auto p = view->mapFromGlobal(pointer);
        if (!view->rect().contains(p))
            return;
        bool vertical = axis == Qt::Vertical;
        int pos = vertical ? p.y() : p.x(), extent = vertical ? view->height() : view->width();
        int step = pos < 18 ? -10 : pos >= extent - 18 ? 10 : 0;
        if (!step)
            return;
        auto *bar = vertical ? scroll->verticalScrollBar() : scroll->horizontalScrollBar();
        bar->setValue(bar->value() + step);
        destination();
    });
}
void Reorder::add(QWidget *w) {
    handles.append(w);
    w->installEventFilter(this);
    if (axis == Qt::Vertical)
        w->setCursor(Qt::OpenHandCursor);
}
int Reorder::destination() {
    marker->hide();
    auto *view = scroll->viewport();
    if (!view->rect().contains(view->mapFromGlobal(pointer)))
        return -1;
    const auto p = body->mapFromGlobal(pointer);
    const auto first = handles.first()->geometry();
    bool vertical = axis == Qt::Vertical;
    if (!vertical && (p.y() < first.top() || p.y() > first.bottom() || p.x() < first.left() - 2))
        return -1;
    int gap = 0;
    for (auto *h : handles) {
        auto mid = h->geometry().center();
        if (vertical ? p.y() < mid.y() : p.x() < mid.x())
            break;
        ++gap;
    }
    int to = gap > from ? gap - 1 : gap;
    if (to == from)
        return -1;
    const auto previous = gap ? handles.at(gap - 1)->geometry() : QRect();
    // A partially visible last tile can extend beyond the viewport.
    const auto visible = body->visibleRegion().boundingRect();
    if (vertical) {
        int y = gap ? previous.bottom() + 1 : first.top() - 3;
        marker->setGeometry(1, qBound(visible.top(), y, visible.bottom() - 2), body->width() - 2, 3);
    } else {
        int x = gap ? previous.right() + 1 : first.left() - 3;
        marker->setGeometry(qBound(visible.left(), x, visible.right() - 2), first.top(), 3, first.height());
    }
    marker->raise();
    marker->show();
    return to;
}
void Reorder::cancel() {
    pan.stop();
    marker->hide();
    if (dragging) {
        auto *h = handles.at(from);
        if (axis == Qt::Vertical)
            h->setCursor(Qt::OpenHandCursor);
        else
            h->unsetCursor();
    }
    from = -1;
    dragging = false;
}
bool Reorder::eventFilter(QObject *watched, QEvent *event) {
    auto *handle = static_cast<QWidget *>(watched);
    if (event->type() == QEvent::MouseButtonPress) {
        auto *mouse = static_cast<QMouseEvent *>(event);
        if (mouse->button() != Qt::LeftButton || !handle->isEnabled())
            return false;
        start = mouse->globalPosition().toPoint();
        from = handles.indexOf(handle);
        return axis == Qt::Vertical;
    }
    if (from < 0 || handles.at(from) != handle)
        return false;
    if (event->type() == QEvent::Hide || event->type() == QEvent::UngrabMouse ||
        event->type() == QEvent::WindowDeactivate) {
        cancel();
        return false;
    }
    if (event->type() != QEvent::MouseMove && event->type() != QEvent::MouseButtonRelease)
        return false;
    auto *mouse = static_cast<QMouseEvent *>(event);
    bool release = event->type() == QEvent::MouseButtonRelease;
    if (release && mouse->button() != Qt::LeftButton)
        return false;
    pointer = mouse->globalPosition().toPoint();
    if (!dragging && (pointer - start).manhattanLength() >= QApplication::startDragDistance()) {
        dragging = true;
        if (auto *b = qobject_cast<QAbstractButton *>(handle))
            b->setDown(false);
        handle->setCursor(Qt::ClosedHandCursor);
        pan.start();
    }
    if (!release) {
        if (dragging)
            destination();
        return dragging;
    }
    const int index = from, to = dragging ? destination() : -1;
    bool consume = dragging || axis == Qt::Vertical;
    cancel();
    if (to >= 0 && body == scroll->widget() && body->isVisible())
        move(index, to);
    return consume;
}
} // namespace plate
