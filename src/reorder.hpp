#pragma once
#include <QAbstractButton>
#include <QRubberBand>
#include <QScrollArea>
#include <QSet>
#include <QTimer>

namespace plate {
class Surface;
// One gesture owner for the whole scrollable stack. Positions are in
// content coordinates so a selection stays anchored while the view scrolls.
class Reorder final : public QObject {
    Surface &surface;
    QWidget *body;
    QScrollArea *scroll;
    bool grid;
    QSet<QString> &selection;
    QString &anchor;
    QWidget *marker, *pressed = nullptr;
    QRubberBand *rubber;
    QTimer pan;
    int bank;
    struct Tile {
        QString id;
        QAbstractButton *button;
        QString description;
        QRect bounds(QWidget *body) const { return {button->mapTo(body, QPoint()), button->size()}; }
    };
    struct Row {
        QWidget *grip;
        QWidget *tail = nullptr;
        QList<Tile> tiles;
    };
    QList<Row> rows;
    enum Gesture { LayerDrag, TileDrag, Marquee } gesture;
    int from, row, gap;
    QString key;
    QPoint start, pointer;
    bool dragging = false;
    Qt::KeyboardModifiers modifiers;
    QSet<QString> original;
    bool eventFilter(QObject *, QEvent *) override;
    void track();
    void select(const QSet<QString> &);
    void click();

  public:
    Reorder(Surface &, QWidget *, QWidget *layoutGrid = nullptr);
    void lane(QWidget *);
    void tile(const QString &, QAbstractButton *);
    void tail(QWidget *, QWidget *);
    void restore();
    void cancel();
};
} // namespace plate
