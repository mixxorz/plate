#include "reorder.hpp"
#include "surface.hpp"
#include <QAbstractButton>
#include <QApplication>
#include <QMouseEvent>
#include <QScrollBar>

namespace plate {
Reorder::Reorder(Surface &owner, QWidget *container)
    : QObject(container), surface(owner), body(container), scroll(owner.layers.scroll),
      marker(new QWidget(container)), rubber(new QRubberBand(QRubberBand::Rectangle, container)),
      bank(owner.mix->route.preview) {
    body->installEventFilter(this);
    body->setFocusPolicy(Qt::ClickFocus);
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
        auto step = [](QScrollBar *bar, int pos, int extent) {
            int d = pos < 18 ? -10 : pos >= extent - 18 ? 10 : 0;
            if (d)
                bar->setValue(bar->value() + d);
        };
        step(scroll->verticalScrollBar(), p.y(), view->height());
        if (gesture != LayerDrag)
            step(scroll->horizontalScrollBar(), p.x(), view->width());
        track();
    });
}
void Reorder::lane(QWidget *w) {
    rows.append(Row{w, nullptr, {}});
    w->installEventFilter(this);
    w->setCursor(Qt::OpenHandCursor);
}
void Reorder::tile(const QString &id, QWidget *w) {
    rows.last().tiles.append({id, w});
    w->installEventFilter(this);
}
void Reorder::tail(QWidget *w, QWidget *add) {
    rows.last().tail = w;
    w->installEventFilter(this);
    add->installEventFilter(this);
}
void Reorder::restore() {
    QSet<QString> visible;
    for (const auto &lane : rows)
        for (const auto &tile : lane.tiles)
            visible.insert(tile.id);
    if (!visible.contains(surface.anchor))
        surface.anchor.clear();
    select(surface.selection & visible);
}
void Reorder::select(const QSet<QString> &ids) {
    surface.selection = ids;
    for (const auto &lane : rows)
        for (const auto &tile : lane.tiles) {
            bool on = ids.contains(tile.id);
            auto *caption = tile.button->findChild<QLabel *>("tileCaption");
            if (caption->autoFillBackground() == on)
                continue;
            caption->setAutoFillBackground(on);
            caption->setForegroundRole(on ? QPalette::HighlightedText : QPalette::WindowText);
            tile.button->setAccessibleDescription(on ? "Selected. Thumbnail shows staged framing."
                                                     : "Thumbnail shows staged framing.");
        }
}
void Reorder::click() {
    if (gesture == Marquee) {
        surface.anchor.clear();
        select({});
    } else if (modifiers & Qt::ShiftModifier) {
        QStringList order;
        for (const auto &lane : rows)
            for (const auto &tile : lane.tiles)
                order << tile.id;
        if (surface.anchor.isEmpty())
            surface.anchor = key;
        auto first = order.indexOf(surface.anchor), last = order.indexOf(key);
        if (first > last)
            std::swap(first, last);
        auto range = modifiers & Qt::ControlModifier ? original : QSet<QString>{};
        for (auto i = first; i <= last; ++i)
            range.insert(order.at(i));
        select(range);
    } else {
        surface.anchor = key;
        if (!original.remove(key))
            original.insert(key);
        select(original);
    }
}
void Reorder::track() {
    marker->hide();
    row = -1;
    auto p = body->mapFromGlobal(pointer);
    if (gesture == Marquee) {
        auto box = QRect(start, p).normalized();
        auto ids = modifiers ? original : QSet<QString>{};
        for (const auto &lane : rows)
            for (const auto &tile : lane.tiles)
                if (box.intersects(tile.button->geometry())) {
                    if ((modifiers & Qt::ControlModifier) && original.contains(tile.id))
                        ids.remove(tile.id);
                    else
                        ids.insert(tile.id);
                }
        if (ids != surface.selection)
            select(ids);
        rubber->setGeometry(box);
        rubber->raise();
        rubber->show();
        return;
    }
    auto *view = scroll->viewport();
    if (!view->rect().contains(view->mapFromGlobal(pointer)))
        return;
    const auto visible = body->visibleRegion().boundingRect();
    if (gesture == LayerDrag) {
        gap = 0;
        for (const auto &lane : rows) {
            if (p.y() < lane.grip->geometry().center().y())
                break;
            ++gap;
        }
        int to = gap > from ? gap - 1 : gap;
        if (to == from)
            return;
        row = to;
        int y = gap ? rows.at(gap - 1).grip->geometry().bottom() + 1 : 0;
        marker->setGeometry(1, qBound(visible.top(), y, visible.bottom() - 2), body->width() - 2, 3);
    } else {
        for (int i = 0; i < rows.size(); ++i) {
            const auto &lane = rows.at(i);
            if (!lane.tail)
                continue;
            auto rect = (lane.tiles.isEmpty() ? lane.tail : lane.tiles.first().button)->geometry();
            if (p.y() < rect.top() || p.y() > rect.bottom() || p.x() < rect.left() - 3)
                continue;
            row = i;
            gap = 0;
            int x = rect.left() - 3;
            for (const auto &tile : lane.tiles) {
                auto r = tile.button->geometry();
                if (p.x() < r.center().x())
                    break;
                x = r.right() + 1;
                ++gap;
            }
            marker->setGeometry(qBound(visible.left(), x, visible.right() - 2), rect.top(), 3, rect.height());
            break;
        }
        if (row < 0)
            return;
    }
    marker->raise();
    marker->show();
}
void Reorder::cancel() {
    if (!pressed)
        return;
    pan.stop();
    marker->hide();
    rubber->hide();
    if (auto *button = qobject_cast<QAbstractButton *>(pressed))
        button->setDown(false);
    if (dragging) {
        if (gesture == LayerDrag)
            pressed->setCursor(Qt::OpenHandCursor);
        else
            pressed->unsetCursor();
    }
    pressed = nullptr;
    dragging = false;
}
bool Reorder::eventFilter(QObject *object, QEvent *event) {
    auto *w = static_cast<QWidget *>(object);
    auto type = event->type();
    if (type == QEvent::Hide || type == QEvent::UngrabMouse || type == QEvent::WindowDeactivate) {
        if (w == pressed || w == body)
            cancel();
        return false;
    }
    if (type == QEvent::ShortcutOverride || type == QEvent::KeyPress) {
        auto *e = static_cast<QKeyEvent *>(event);
        bool escape = e->key() == Qt::Key_Escape;
        if ((!escape && e->key() != Qt::Key_Delete && e->key() != Qt::Key_Backspace) ||
            (surface.selection.isEmpty() && !pressed) || !body->isVisible() || !w->hasFocus())
            return false;
        e->accept();
        if (type == QEvent::KeyPress && !e->isAutoRepeat()) {
            if (escape) {
                cancel();
                surface.anchor.clear();
                select({});
            } else if (!pressed)
                surface.removeTiles(surface.selection);
        }
        return true;
    }
    if (type != QEvent::MouseButtonPress && type != QEvent::MouseButtonDblClick &&
        type != QEvent::MouseMove && type != QEvent::MouseButtonRelease)
        return false;
    auto *mouse = static_cast<QMouseEvent *>(event);
    if (type == QEvent::MouseButtonPress || type == QEvent::MouseButtonDblClick) {
        if (mouse->button() != Qt::LeftButton || !w->isEnabled() || !surface.mix || !surface.mix->editable())
            return false;
        if (pressed)
            return false;
        pressed = w;
        start = body->mapFromGlobal(mouse->globalPosition().toPoint());
        original = surface.selection;
        modifiers = mouse->modifiers() & (Qt::ControlModifier | Qt::ShiftModifier);
        gesture = Marquee;
        for (int i = 0; i < rows.size(); ++i) {
            const auto &lane = rows.at(i);
            if (w == lane.grip) {
                gesture = LayerDrag;
                from = i;
                body->setFocus();
                return true;
            }
            for (const auto &tile : lane.tiles)
                if (tile.button == w) {
                    key = tile.id;
                    gesture = TileDrag;
                    w->setFocus();
                    return bool(modifiers);
                }
        }
        body->setFocus();
        return !qobject_cast<QAbstractButton *>(w);
    }
    if (w != pressed)
        return false;
    bool release = type == QEvent::MouseButtonRelease;
    if (release && mouse->button() != Qt::LeftButton)
        return false;
    pointer = mouse->globalPosition().toPoint();
    if (!dragging &&
        (body->mapFromGlobal(pointer) - start).manhattanLength() >= QApplication::startDragDistance()) {
        dragging = true;
        if (auto *b = qobject_cast<QAbstractButton *>(w))
            b->setDown(false);
        if (gesture == TileDrag && !original.contains(key)) {
            surface.anchor = key;
            select(modifiers ? original | QSet<QString>{key} : QSet<QString>{key});
        }
        w->setCursor(gesture == Marquee ? Qt::CrossCursor : Qt::ClosedHandCursor);
        pan.start();
    }
    if (dragging)
        track();
    if (!release)
        return dragging;
    bool drop = dragging && gesture != Marquee && row >= 0;
    bool modified = gesture == TileDrag && modifiers;
    bool consume = dragging || modified || gesture == LayerDrag || !qobject_cast<QAbstractButton *>(w);
    if (!dragging && (modified || (gesture == Marquee && consume)))
        click();
    if (dragging && gesture == Marquee) {
        surface.anchor.clear();
        for (const auto &lane : rows)
            for (const auto &tile : lane.tiles)
                if (surface.anchor.isEmpty() && surface.selection.contains(tile.id))
                    surface.anchor = tile.id;
    }
    if (!consume)
        pressed = nullptr; // Native button handles its own release and click.
    cancel();
    if (drop && body == scroll->widget() && body->isVisible())
        surface.reorder(bank, gesture == LayerDrag ? from : -1, row, gap);
    return consume;
}
} // namespace plate
