#include "reorder.hpp"
#include "surface.hpp"
#include <QApplication>
#include <QMouseEvent>
#include <QPainter>
#include <QScrollBar>

namespace plate {
class DropMarker final : public QWidget {
    bool join = false;
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        auto ink = palette().color(QPalette::WindowText);
        if (!join) {
            p.fillRect(rect(), ink);
            return;
        }
        // The ring sits in the group's padding, outside the tally.
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(QPen(ink, 2));
        p.drawRoundedRect(QRectF(rect()).adjusted(1, 1, -1, -1), 8, 8);
    }

  public:
    explicit DropMarker(QWidget *body) : QWidget(body) {
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setObjectName("plateDropIndicator");
        hide();
    }
    void place(QRect r, bool append = false) {
        if (isVisible() && join == append && geometry() == r)
            return;
        join = append;
        setGeometry(r);
        raise();
        show();
    }
};

Reorder::Reorder(Surface &owner, QWidget *container, QWidget *layoutGrid)
    : QObject(container), surface(owner), body(container),
      scroll(layoutGrid ? owner.layouts.scroll : owner.layers.scroll), grid(layoutGrid),
      selection(grid ? owner.layoutSelection : owner.selection),
      anchor(grid ? owner.layoutAnchor : owner.anchor), marker(new DropMarker(container)),
      rubber(new QRubberBand(QRubberBand::Rectangle, container)) {
    if (layoutGrid) {
        layoutGrid->installEventFilter(this);
        rows.append(Row{nullptr, nullptr, {}});
    }
    body->installEventFilter(this);
    body->setFocusPolicy(Qt::ClickFocus);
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
void Reorder::tile(const QString &id, QAbstractButton *w, int index, int after, QString parent, bool group) {
    w->setCheckable(true);
    rows.last().tiles.append({id, w, w->accessibleDescription(), index, after, parent, group});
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
            if (tile.exposed(body))
                visible.insert(tile.id);
    if (!visible.contains(anchor))
        anchor.clear();
    select(selection & visible);
}
void Reorder::select(const QSet<QString> &ids) {
    selection = ids;
    for (const auto &lane : rows)
        for (const auto &tile : lane.tiles) {
            bool on = ids.contains(tile.id);
            tile.button->setChecked(on);
            tile.button->setAccessibleDescription(on ? ("Selected. " + tile.description).trimmed()
                                                     : tile.description);
        }
}
void Reorder::click() {
    if (gesture == Marquee) {
        anchor.clear();
        select({});
    } else if (modifiers & Qt::ShiftModifier) {
        QStringList order;
        for (const auto &lane : rows)
            for (const auto &tile : lane.tiles)
                if (tile.exposed(body))
                    order << tile.id;
        if (anchor.isEmpty())
            anchor = key;
        auto first = order.indexOf(anchor), last = order.indexOf(key);
        if (first > last)
            std::swap(first, last);
        auto range = modifiers & Qt::ControlModifier ? original : QSet<QString>{};
        for (auto i = first; i <= last; ++i)
            range.insert(order.at(i));
        select(range);
    } else {
        anchor = key;
        if (!original.remove(key))
            original.insert(key);
        select(original);
    }
}
void Reorder::track() {
    row = -1;
    auto p = body->mapFromGlobal(pointer);
    if (gesture == Marquee) {
        auto box = QRect(start, p).normalized();
        auto ids = modifiers ? original : QSet<QString>{};
        for (const auto &lane : rows)
            for (const auto &tile : lane.tiles)
                if (tile.exposed(body) && box.intersects(tile.bounds(body))) {
                    if ((modifiers & Qt::ControlModifier) && original.contains(tile.id))
                        ids.remove(tile.id);
                    else
                        ids.insert(tile.id);
                }
        if (ids != selection)
            select(ids);
        rubber->setGeometry(box);
        rubber->raise();
        rubber->show();
        return;
    }
    auto *view = scroll->viewport();
    if (!view->rect().contains(view->mapFromGlobal(pointer)))
        return marker->hide();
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
            return marker->hide();
        row = to;
        int y = gap ? rows.at(gap - 1).grip->geometry().bottom() + 1 : 0;
        marker->place({1, qBound(visible.top(), y, visible.bottom() - 2), body->width() - 2, 3});
    } else if (grid) {
        // Use the actual wrapped button positions. The trailing space on
        // each line inserts after that line, even on a partial last row.
        const auto &buttons = rows.first().tiles;
        if (buttons.isEmpty())
            return marker->hide();
        row = 0;
        gap = 0;
        QRect target;
        for (const auto &tile : buttons) {
            auto r = tile.bounds(body);
            if (p.y() < r.top() - 2 && gap)
                break;
            target = r;
            if (p.y() <= r.bottom() + 2 && p.x() < r.center().x())
                break;
            ++gap;
        }
        int x = gap && buttons.at(gap - 1).bounds(body) == target ? target.right() + 1 : target.left() - 3;
        marker->place({qBound(visible.left(), x, visible.right() - 2), target.top(), 3, target.height()});
    } else {
        for (int i = 0; i < rows.size(); ++i) {
            const auto &lane = rows.at(i);
            if (!lane.tail)
                continue;
            auto rect = lane.tiles.isEmpty() ? lane.tail->geometry() : lane.tiles.first().bounds(body);
            if (p.y() < rect.top() || p.y() > rect.bottom() || p.x() < rect.left() - 3)
                continue;
            row = i;
            gap = 0;
            into.clear();
            int x = rect.left() - 3;
            bool unit = false;
            for (const auto &source : rows)
                for (const auto &t : source.tiles)
                    unit |= t.group && selection.contains(t.id);
            for (const auto &tile : lane.tiles) {
                if (!tile.exposed(body) || (unit && !tile.parent.isEmpty()))
                    continue;
                auto r = tile.bounds(body);
                if (unit && tile.group)
                    r.setRight(tile.button->parentWidget()->geometry().right());
                else if (tile.group) {
                    const int edge = qBound(14, r.width() / 6, 26);
                    if (r.adjusted(edge, 0, -edge, 0).contains(p)) {
                        // Hidden children still have their catalog indices. Members
                        // can be interleaved with unrelated tiles in the stack.
                        int append = -1;
                        for (const auto &child : lane.tiles)
                            if (child.parent == tile.id && !child.exposed(body))
                                append = child.after;
                        if (append >= 0) {
                            gap = append;
                            into = tile.id;
                            return marker->place(r.adjusted(-5, -5, 5, 5), true);
                        }
                    }
                }
                if (p.x() < r.center().x()) {
                    if (!tile.parent.isEmpty()) {
                        into = tile.parent;
                        gap = tile.index;
                        x = r.left() - 3;
                    }
                    break;
                }
                x = r.right() + 1;
                gap = tile.after;
                into = tile.parent;
                if (!into.isEmpty() && p.x() > r.right() + 3) {
                    // Outside the last member, draw beyond the group border.
                    x = tile.button->parentWidget()->geometry().right() + 1;
                    into.clear();
                }
            }
            return marker->place(
                {qBound(visible.left(), x, visible.right() - 2), rect.top(), 3, rect.height()});
        }
        marker->hide();
    }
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
            (selection.isEmpty() && !pressed) || !body->isVisible() || !w->hasFocus())
            return false;
        e->accept();
        if (type == QEvent::KeyPress && !e->isAutoRepeat()) {
            if (escape) {
                cancel();
                anchor.clear();
                select({});
            } else if (!pressed) {
                if (grid)
                    surface.removeLayouts(selection);
                else
                    surface.removeTiles(selection);
            }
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
        bank = surface.mix->route.preview;
        pressed = w;
        start = body->mapFromGlobal(mouse->globalPosition().toPoint());
        original = selection;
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
            anchor = key;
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
    if (!dragging && modified && !grid && modifiers == Qt::ShiftModifier) {
        const auto id = key;
        cancel();
        if (body == scroll->widget() && surface.mix && surface.mix->route.preview == bank)
            surface.cueTile(id, true);
        return true;
    }
    if (!dragging && (modified || (gesture == Marquee && consume)))
        click();
    if (dragging && gesture == Marquee) {
        anchor.clear();
        for (const auto &lane : rows)
            for (const auto &tile : lane.tiles)
                if (anchor.isEmpty() && selection.contains(tile.id))
                    anchor = tile.id;
    }
    if (!consume)
        pressed = nullptr; // Native button handles its own release and click.
    cancel();
    if (drop && body == scroll->widget() && body->isVisible()) {
        if (grid)
            surface.reorderLayouts(bank, gap);
        else
            surface.reorder(bank, gesture == LayerDrag ? from : -1, row, gap, into);
    }
    return consume;
}
} // namespace plate
