#pragma once
#include <QAbstractButton>
#include <QRubberBand>
#include <QScrollArea>
#include <QSet>
#include <QTimer>

namespace plate {
class Surface;
class DropMarker;
// One gesture owner for the whole scrollable stack. Positions are in
// content coordinates so a selection stays anchored while the view scrolls.
class Reorder final : public QObject {
    Surface &surface;
    QWidget *body;
    QScrollArea *scroll;
    bool grid;
    QSet<QString> &selection;
    QString &anchor;
    DropMarker *marker;
    QWidget *pressed = nullptr;
    QRubberBand *rubber;
    QTimer pan;
    int bank;
    struct Tile {
        QString id;
        QAbstractButton *button;
        QString description;
        int index = 0, after = 0;
        QString parent;
        bool group = false;
        bool exposed(QWidget *body) const { return button->isVisibleTo(body); }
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
    QString key, into;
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
    void tile(const QString &, QAbstractButton *, int index = 0, int after = 0, QString parent = {},
              bool group = false);
    void tail(QWidget *, QWidget *);
    void restore();
    void cancel();
};
} // namespace plate
