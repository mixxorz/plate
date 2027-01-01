#include "surface.hpp"
#include "reorder.hpp"
#include <QApplication>
#include <QColorDialog>
#include <QDialogButtonBox>
#include <QDockWidget>
#include <QDropEvent>
#include <QFileInfo>
#include <QGraphicsOpacityEffect>
#include <QInputDialog>
#include <QKeyEvent>
#include <QLineEdit>
#include <QMainWindow>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QPainter>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QTextDocument>
#include <QToolButton>
#include <QToolTip>
#include <QVariantAnimation>
#include <algorithm>
#include <obs-frontend-api.h>
#include <type_traits>

namespace plate {
namespace {
// Paint over the native button so the host keeps its hover, focus and pressed states.
template <class Base> class Tally final : public Base {
    QString name;
    bool preview = false, program = false;
    void paintEvent(QPaintEvent *event) override {
        Base::paintEvent(event);
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        QColor color = this->palette().color(QPalette::Text);
        color.setAlpha(65);
        if (program)
            color = QColor(240, 75, 75);
        else if (preview)
            color = QColor(65, 203, 113);
        qreal width = preview || program ? 2.5 : 1;
        p.setPen(QPen(color, width));
        p.drawRoundedRect(QRectF(this->rect()).adjusted(width / 2, width / 2, -width / 2, -width / 2), 4, 4);
    }

  public:
    explicit Tally(const QString &name) : name(name) {}
    void setTally(bool pvw, bool pgm) {
        if (preview == pvw && program == pgm && !this->accessibleName().isEmpty())
            return;
        preview = pvw;
        program = pgm;
        this->update();
        constexpr bool shot = !std::is_same_v<Base, QPushButton>;
        QStringList labels{name};
        if (preview)
            labels << "Active in Preview";
        if (program)
            labels << "Live on Program";
        this->setAccessibleName(labels.join(", "));
        if constexpr (!shot)
            this->setToolTip(labels.join("\n"));
    }
};
// Reflow the same buttons as the dock resizes, including while a Take is
// locked. A single preset in a wide dock should still be button-sized.
class LayoutGrid final : public QWidget {
    QList<QWidget *> cells;
    void resizeEvent(QResizeEvent *) override {
        constexpr int gap = 4;
        const int columns = qMax(1, (width() + gap) / (144 + gap));
        const int w = qMin(216, (width() + gap) / columns - gap);
        const int h = qMax(38, fontMetrics().height() + 20);
        for (int i = 0; i < cells.size(); ++i)
            cells[i]->setGeometry(i % columns * (w + gap), i / columns * (h + gap), w, h);
        const int rows = (cells.size() + columns - 1) / columns;
        setFixedHeight(rows * (h + gap) - gap);
    }

  public:
    void add(QWidget *cell) {
        cell->setParent(this);
        cells.append(cell);
    }
};

class LayoutName final : public QLabel {
    QString name;
    void resizeEvent(QResizeEvent *) override {
        setText(fontMetrics().elidedText(name, Qt::ElideRight, width()));
    }

  public:
    explicit LayoutName(const QString &title) : name(title) {
        setObjectName("tileCaption");
        setTextFormat(Qt::PlainText);
        setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        setAttribute(Qt::WA_TransparentForMouseEvents);
    }
};

class Grip final : public QLabel {
    void keyPressEvent(QKeyEvent *e) override {
        if ((e->key() == Qt::Key_F10 && e->modifiers() == Qt::ShiftModifier) || e->key() == Qt::Key_Space) {
            customContextMenuRequested(rect().center());
            return;
        }
        QLabel::keyPressEvent(e);
    }
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        if (hasFocus()) {
            p.setPen(palette().color(QPalette::Highlight));
            p.setBrush(Qt::NoBrush);
            p.drawRoundedRect(rect().adjusted(1, 1, -1, -1), 3, 3);
        }
        p.setPen(Qt::NoPen);
        p.setBrush(palette().color(QPalette::WindowText));
        p.setOpacity(.58);
        for (int x : {-3, 3})
            for (int y : {-6, 0, 6})
                p.drawEllipse(rect().center() + QPoint(x, y), 2, 2);
    }
};

// Keep the lane layout stationary. Only the group's horizontal clipping
// edge moves, and the child controls retain their size and focus.
class Disclosure final : public QToolButton {
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        if (underMouse() || hasFocus()) {
            auto bg = palette().color(QPalette::Text);
            bg.setAlpha(isDown() ? 55 : 26);
            p.setPen(Qt::NoPen);
            p.setBrush(bg);
            p.drawRoundedRect(rect().adjusted(0, 2, 0, -2), 4, 4);
        }
        p.translate(rect().center());
        p.setPen(
            QPen(palette().color(QPalette::ButtonText), 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        if (isChecked())
            p.rotate(180);
        p.drawPolyline(QPolygonF{{-2, -4}, {2, 0}, {-2, 4}});
    }

  public:
    Disclosure(QWidget *parent) : QToolButton(parent) {
        setAutoRaise(true);
        setCheckable(true);
        setObjectName("expandGroup");
    }
};
// Every expanded lane reserves the same space for a group border.
constexpr int lanePadding = 6;
constexpr int tileGap = 10;
constexpr int groupInset = 4;
class GroupStrip final : public QWidget {
    QVariantAnimation motion;
    QList<QWidget *> children;
    int closed, open;
    void paintEvent(QPaintEvent *) override {
        if (!arrow->isChecked() && motion.state() != QAbstractAnimation::Running)
            return;
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        // Keep a neutral surface even over a tinted lane. Only the tiles
        // themselves use Preview and Program colors.
        const bool dark = palette().color(QPalette::Window).lightness() < 128;
        p.setPen(dark ? QColor(153, 158, 169) : QColor(111, 117, 129));
        p.setBrush(dark ? QColor(85, 90, 102) : QColor(194, 199, 209));
        auto frame = QRectF(rect()).adjusted(.5, .5, -.5, -.5);
        p.drawRoundedRect(frame, 8, 8);
    }
    void showMembers(bool on) {
        for (auto *w : children)
            w->setVisible(on);
    }

  public:
    Disclosure *arrow;
    GroupStrip(QToolButton *head, const QList<QWidget *> &members, bool expanded, QScrollArea *area)
        : children(members) {
        head->setParent(this);
        head->move(groupInset, lanePadding);
        // One native button owns the full card, including the tally. Reserve
        // space for the disclosure without resizing the canvas or its label.
        constexpr int gutter = 20;
        auto margins = head->layout()->contentsMargins();
        margins.setRight(margins.right() + gutter);
        head->layout()->setContentsMargins(margins);
        head->setFixedWidth(head->width() + gutter);
        arrow = new Disclosure(head);
        arrow->setGeometry(head->width() - gutter - 3, 3, gutter, head->height() - 6);
        setFixedHeight(head->height() + 2 * lanePadding);
        closed = head->width() + 2 * groupInset;
        open = closed;
        for (auto *child : members) {
            child->setParent(this);
            child->move(open - groupInset + tileGap, lanePadding);
            open += child->width() + tileGap;
        }
        motion.setDuration(155);
        motion.setEasingCurve(QEasingCurve::OutCubic);
        connect(&motion, &QVariantAnimation::valueChanged, this,
                [this](const QVariant &v) { setFixedWidth(v.toInt()); });
        connect(&motion, &QVariantAnimation::finished, this, [this, area] {
            showMembers(arrow->isChecked());
            if (arrow->isChecked() && isVisible() && parentWidget() == area->widget()) {
                const int available = area->viewport()->width();
                const int last = qMin(x() + open + 3, x() + arrow->x() + available - 1);
                auto *bar = area->horizontalScrollBar();
                if (last > bar->value() + available)
                    bar->setValue(last - available);
            }
            update();
        });
        auto label = [this](bool on) {
            arrow->setAccessibleName(on ? "Collapse group" : "Expand group");
            arrow->setToolTip(arrow->accessibleName());
        };
        arrow->setChecked(expanded);
        label(expanded);
        showMembers(expanded);
        setFixedWidth(expanded ? open : closed);
        connect(arrow, &QToolButton::toggled, this, [this, label](bool on) {
            label(on);
            motion.stop();
            showMembers(true);
            motion.setStartValue(width());
            motion.setEndValue(on ? open : closed);
            motion.start();
            update();
        });
    }
};
class Lanes final : public QWidget {
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        for (const auto &row : colors)
            p.fillRect(row.first->geometry(), row.second);
    }

  public:
    QList<QPair<QLayout *, QColor>> colors;
};
// Reserve the button's space even when hidden. The whole unused end of a
// lane owns hover, including the button, so crossing into it never closes it.
QIcon controlIcon(bool plus) {
    QPixmap pix(40, 40);
    pix.fill(Qt::transparent);
    pix.setDevicePixelRatio(2);
    QPainter p(&pix);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QPen(QApplication::palette().color(QPalette::ButtonText), 1.8, Qt::SolidLine, Qt::RoundCap,
                  Qt::RoundJoin));
    if (plus) {
        p.drawLine(3, 10, 17, 10);
        p.drawLine(10, 3, 10, 17);
    } else {
        p.drawRoundedRect(QRectF(1.5, 3.5, 17, 13), 2, 2);
        p.drawEllipse(QPoint(6, 8), 1, 1);
        p.drawPolyline(QPolygon{{3, 15}, {8, 11}, {10, 13}, {14, 9}, {18, 13}});
    }
    return QIcon(pix);
}
class SourceTail final : public QLabel {
    QScrollArea *scroll;
    void alignButton() {
        // A longer neighbouring lane may have scrolled this lane to the left.
        const int left = scroll->horizontalScrollBar()->value() - x();
        const int first = qMax(0, left);
        const int last = qMin(width(), left + scroll->viewport()->width());
        // Keep the plus centered in a narrow sliver of visible lane.
        const int inset = qMin(4, (last - first - add->width()) / 2);
        add->move(first + inset, (height() - add->height()) / 2);
    }
    void resizeEvent(QResizeEvent *) override { alignButton(); }
    void enterEvent(QEnterEvent *) override {
        alignButton();
        add->show();
    }
    void leaveEvent(QEvent *) override { add->setVisible(hasFocus()); }
    void focusInEvent(QFocusEvent *) override { add->show(); }
    void focusOutEvent(QFocusEvent *) override { add->setVisible(underMouse()); }
    void keyPressEvent(QKeyEvent *e) override {
        if (e->key() == Qt::Key_Space || e->key() == Qt::Key_Return)
            add->click();
        else
            QLabel::keyPressEvent(e);
    }

  public:
    QPushButton *add;
    SourceTail(QScrollArea *area) : scroll(area) {
        setFocusPolicy(Qt::TabFocus);
        setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        add = new QPushButton(controlIcon(true), QString(), this);
        add->setToolTip("Add source");
        add->setFlat(true);
        add->setStyleSheet("border: none; background: transparent; padding: 0;");
        add->setFixedSize(34, 34);
        add->setIconSize(QSize(20, 20));
        add->setFocusPolicy(Qt::NoFocus);
        add->hide();

        setMinimumSize(add->size() + QSize(8, 0));
        connect(scroll->horizontalScrollBar(), &QScrollBar::valueChanged, this, [this] { alignButton(); });
        connect(scroll->horizontalScrollBar(), &QScrollBar::rangeChanged, this, [this] { alignButton(); });
    }
};

QPixmap audioIcon(QSize size) {
    QPixmap canvas(size);
    canvas.fill(QApplication::palette().color(QPalette::Base));
    QPainter p(&canvas);
    p.setRenderHint(QPainter::Antialiasing);
    p.translate(canvas.rect().center());
    qreal scale = qBound(1., size.height() / 42., 2.);
    p.scale(scale, scale);
    p.setPen(
        QPen(QApplication::palette().color(QPalette::Text), 1.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.drawPolygon(QPolygon{{-11, -4}, {-7, -4}, {-1, -9}, {-1, 9}, {-7, 4}, {-11, 4}});
    for (int radius : {6, 11})
        p.drawArc(-radius, -radius, 2 * radius, 2 * radius, -45 * 16, 90 * 16);
    return canvas;
}

QPixmap clearIcon(QSize size) {
    QPixmap canvas(size);
    canvas.fill(Qt::black);
    QPainter p(&canvas);
    p.setRenderHint(QPainter::Antialiasing);
    p.translate(canvas.rect().center());
    p.setPen(QPen(QColor(210, 210, 210), 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.drawPolygon(QPolygon{{-11, -4}, {-1, -9}, {9, -4}, {-1, 1}});
    for (int y : {0, 4})
        p.drawPolyline(QPolygon{{-11, y}, {-1, y + 5}, {1, y + 4}});
    p.drawLine(5, 3, 11, 9);
    p.drawLine(11, 3, 5, 9);
    return canvas;
}

QAction *menuAction(QMenu *menu, const QString &key, const QString &text, std::function<void()> run) {
    auto *a = menu->addAction(text);
    a->setObjectName(key);
    QObject::connect(a, &QAction::triggered, menu, std::move(run));
    return a;
}
QPushButton *optionsButton(const QString &name) {
    auto *button = new QPushButton;
    button->setProperty("themeID", "menuIconSmall"); // OBS 30
    button->setProperty("class", "icon-dots-vert");
    // Let the layout button paint one continuous background beneath the menu icon.
    button->setStyleSheet(
        "QPushButton:!hover:!pressed:!focus { background: transparent; border-color: transparent; }");
    button->setFixedWidth(28);
    button->setAccessibleName(name + " options");
    button->setToolTip("Layout options");
    return button;
}
void tileCaption(QWidget *tile, QLabel *label, const QString &name, int width) {
    label->setTextFormat(Qt::PlainText);
    label->setText(label->fontMetrics().elidedText(name, Qt::ElideRight, width));
    label->setAlignment(Qt::AlignCenter);
    if (label->text() != name)
        tile->setToolTip(Qt::mightBeRichText(name) ? Qt::convertFromPlainText(name) : name);
}
QVBoxLayout *content(QScrollArea *scroll, QWidget *body = new QWidget) {
    auto *v = new QVBoxLayout(body);
    v->setSpacing(3);
    v->setContentsMargins(2, 2, 2, 2);
    v->setAlignment(Qt::AlignTop);
    int y = scroll->verticalScrollBar()->value(), x = scroll->horizontalScrollBar()->value();
    if (auto *old = scroll->takeWidget()) {
        old->hide();
        old->deleteLater();
    }

    QTimer::singleShot(0, body, [=] {
        scroll->verticalScrollBar()->setValue(y);
        scroll->horizontalScrollBar()->setValue(x);
    });
    return v;
}
// content() restores the scroll offsets after layout. Only a newly created
// item should override that position, never an unrelated redraw or Take.
void reveal(QScrollArea *scroll, const QString &name) {
    auto *body = scroll->widget();
    if (body)
        QTimer::singleShot(0, body, [=] {
            if (auto *item = body->findChild<QWidget *>(name))
                scroll->ensureWidgetVisible(item, 4, 4);
        });
}
QLabel *tileFace(QToolButton *btn, const QString &name, int scale) {
    btn->setAutoRaise(true);
    auto *body = new QVBoxLayout(btn);
    body->setContentsMargins(5, 4, 5, 4);
    body->setSpacing(2);
    auto *picture = new QLabel;
    picture->setObjectName("canvas");
    picture->setFixedSize(16 * scale, 9 * scale);
    picture->setAlignment(Qt::AlignCenter);
    body->addWidget(picture);
    picture->setAttribute(Qt::WA_TransparentForMouseEvents);
    auto *label = new QLabel;
    label->setAttribute(Qt::WA_TransparentForMouseEvents);
    label->setObjectName("tileCaption");
    tileCaption(btn, label, name, picture->width());
    body->addWidget(label, 1);
    btn->setFixedSize(body->sizeHint());
    return picture;
}

bool isMovie(const QString &path) {
    static const QStringList video{"mp4", "mov", "mkv", "m4v", "avi", "webm"};
    return video.contains(QFileInfo(path).suffix().toLower());
}
} // namespace
Surface::Panel Surface::panel(QString add) {
    Panel p{};
    p.root = new QWidget;
    p.root->setAutoFillBackground(true);
    p.root->setAcceptDrops(true);
    p.root->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
    auto *v = new QVBoxLayout(p.root);
    v->setSizeConstraint(QLayout::SetNoConstraint);
    v->setContentsMargins(4, 0, 4, 4);
    v->setSpacing(4);
    p.scroll = new QScrollArea;
    p.scroll->setWidgetResizable(true);
    v->addWidget(p.scroll, 1);
    p.status = new QLabel;
    p.status->setWordWrap(true);
    v->addWidget(p.status);
    p.bar = new QHBoxLayout;
    p.add = new QPushButton(add);
    p.bar->addWidget(p.add);
    p.bar->addStretch();
    v->addLayout(p.bar);
    return p;
}
Surface::Surface() {
    layouts = panel("Save layout");
    layers = panel("Add layer");
    layouts.root->setObjectName("plate-layouts");
    layers.root->setObjectName("plate-layers");
    mode = static_cast<QAction *>(obs_frontend_add_tools_menu_qaction("Plate Mode"));
    if (!mode)
        return;
    mode->setObjectName("plateMode");
    mode->setCheckable(true);
    connect(mode, &QAction::toggled, this, &Surface::setMode);
    layers.add->setIcon(controlIcon(true));
    thumbnailLabel = new QLabel;
    thumbnailLabel->setPixmap(controlIcon(false).pixmap(18, 18));
    thumbnailSize = new QSlider(Qt::Horizontal);
    thumbnailSize->setRange(0, 100);
    thumbnailSize->setSingleStep(20);
    thumbnailSize->setMaximumWidth(150);
    thumbnailSize->setPageStep(20);
    thumbnailSize->setObjectName("thumbnailSize");
    thumbnailSize->setAccessibleName("Tile size");
    thumbnailLabel->setBuddy(thumbnailSize);
    layers.bar->addWidget(thumbnailLabel);
    layers.bar->addWidget(thumbnailSize, 2);
    connect(thumbnailSize, &QSlider::valueChanged, this, [this](int scale) {
        if (!mix)
            return;
        const int step = qRound(scale / 20.);
        QSignalBlocker block(thumbnailSize);
        thumbnailSize->setValue(step * 20);
        if (mix->state.thumbnailScale == Stack::minScale + step)
            return;
        mix->state.thumbnailScale = Stack::minScale + step;
        QToolTip::showText(thumbnailSize->mapToGlobal(thumbnailSize->rect().center()),
                           QString::number(step * 20) + "%", thumbnailSize);
        draw();
        obs_frontend_save();
    });
    layers.add->setObjectName("addLayer");
    layouts.add->setObjectName("saveLayout");
    connect(layers.add, &QPushButton::clicked, this, [this] {
        stage([](Stack &s) { s.layers.prepend(Layer{}); });
        reveal(layers.scroll, "sourceTail0");
    });
    connect(layouts.add, &QPushButton::clicked, this, [this] {
        ask("Save layout", "Layout name", {}, [this](QString n) {
            stage([&](Stack &s) {
                auto saved = s.memory();
                if (!saved.isEmpty())
                    s.presets.append(Preset{n, saved});
            });
            if (mix)
                reveal(layouts.scroll, "layout" + QString::number(mix->state.presets.size() - 1));
        });
    });
    connect(&timer, &QTimer::timeout, this, &Surface::poll);
}
// Do not take ownership of OBS's scene list or source model. They must
// remain connected to the canvas and retain their original QObject parents.
bool Surface::eventFilter(QObject *object, QEvent *event) {
    if ((event->type() == QEvent::Enter || event->type() == QEvent::FocusIn) &&
        object->objectName().startsWith("sourceTail") &&
        (!mix || mix->route.busy || !layers.add->isEnabled()))
        return true;
    if ((event->type() == QEvent::MouseButtonPress || event->type() == QEvent::MouseButtonDblClick) &&
        object->objectName().startsWith("clearLayer") &&
        (static_cast<QMouseEvent *>(event)->modifiers() & (Qt::ControlModifier | Qt::ShiftModifier)))
        return true;
    if (mix && mix->route.busy && !mix->route.interruptible &&
        (qobject_cast<QAbstractButton *>(object) || object->property("plateLayerId").isValid()) &&
        (event->type() == QEvent::MouseButtonPress || event->type() == QEvent::MouseButtonDblClick ||
         event->type() == QEvent::KeyPress || event->type() == QEvent::ContextMenu)) {
        return true;
    }
    if (object == layers.root && (event->type() == QEvent::Show || event->type() == QEvent::Hide))
        refresh = true;
    if (mix && (event->type() == QEvent::DragEnter || event->type() == QEvent::DragMove ||
                event->type() == QEvent::Drop)) {
        auto *drop = static_cast<QDropEvent *>(event);
        const auto urls = drop->mimeData()->urls();
        if (urls.isEmpty())
            return false;
        const auto pos = static_cast<QWidget *>(object)->mapToGlobal(drop->position().toPoint());
        QStringList paths;
        for (const auto &url : urls) {
            auto path = url.toLocalFile();
            auto suffix = QFileInfo(path).suffix().toLower();
            if (isMovie(path) || QStringList{"png", "jpeg", "jpg", "gif", "webp", "bmp"}.contains(suffix))
                paths << path;
        }
        // OBS normally adds dropped files straight to the current scene,
        // which can be live. Never fall through outside an editable Preview.
        if (event->type() == QEvent::Drop)
            refresh |= mix->sync();
        if (!mix->editable() || paths.isEmpty()) {
            drop->ignore();
            return true;
        }
        if (!(drop->possibleActions() & Qt::CopyAction)) {
            drop->ignore();
            return true;
        }
        drop->setDropAction(Qt::CopyAction);
        drop->accept();
        if (event->type() == QEvent::Drop)
            dropFiles(paths, pos);
        return true;
    }
    if (event->type() == QEvent::Resize || event->type() == QEvent::Move || event->type() == QEvent::Show) {
        for (auto *p : {&layers, &layouts})
            if (p->original == object && p->root) {
                p->root->setGeometry(p->original->geometry());
                p->root->raise();
            }
    }
    return false;
}
void Surface::setMode(bool active) {
    if (!active) {
        if (mix && (!mix->state.scenes[0].isEmpty() || !mix->state.layers.isEmpty()))
            saved = mix->state.save();
        detach();
        return;
    }
    auto *main = static_cast<QMainWindow *>(obs_frontend_get_main_window());
    if (!main) {
        mode->setChecked(false);
        return;
    }
    auto *scenes = main->findChild<QDockWidget *>("scenesDock");
    auto *sources = main->findChild<QDockWidget *>("sourcesDock");
    if (!scenes || !sources || !scenes->widget() || !sources->widget() || !layers.root || !layouts.root) {
        mode->setChecked(false);
        blog(LOG_ERROR, "[Plate 01] OBS Scenes or Sources dock unavailable");
        QMessageBox::warning(main, "Enable Plate Mode",
                             "Something went wrong when initializing Plate. Error code: 01.");
        return;
    }
    auto session = std::make_unique<Mixer>();
    if (!saved.isEmpty() && !session->state.load(saved)) {
        mode->setChecked(false);
        if (recover(main, saved, this)) {
            saved.clear();
            obs_frontend_save();
        }
        return;
    }
    if (!session->ready() &&
        !confirm(main, "Set up Plate",
                 "Plate uses two OBS scenes, [Plate] Scene A and [Plate] Scene B, to manage Preview and "
                 "Program. These scenes will be created in your current scene collection.")) {
        mode->setChecked(false);
        return;
    }
    if (!mode->isChecked())
        return;
    if (!session->setup()) {
        mode->setChecked(false);
        QMessageBox::warning(main, "Set up Plate", session->error);
        return;
    }
    mix = std::move(session);
    auto attach = [this](Panel &p, QDockWidget *dock, QString title) {
        p.dock = dock;
        p.original = dock->widget();
        p.title = dock->windowTitle();
        p.action = dock->toggleViewAction()->text();
        p.wasDisabled = p.original->testAttribute(Qt::WA_ForceDisabled);
        p.root->setParent(dock);
        p.original->setEnabled(false);
        p.original->installEventFilter(this);
        dock->setWindowTitle(title);
        dock->toggleViewAction()->setText(title);
        p.root->setGeometry(p.original->geometry());
        p.root->show();
        p.root->raise();
    };
    options.watch(mode, main);
    main->installEventFilter(this);
    layers.root->installEventFilter(this);
    layouts.root->installEventFilter(this);
    attach(layouts, scenes, "Plate Layouts");
    attach(layers, sources, "Plate Layers");
    if (!ensureOptions())
        return;
    mix->sync();
    draw();
    timer.start(125);
}
bool Surface::ensureOptions() {
    if (!obs_frontend_preview_program_mode_active()) {
        studioChecked = false;
        return true;
    }
    if (studioChecked || mix->route.busy)
        return true;
    studioChecked = true;
    auto *main = static_cast<QWidget *>(obs_frontend_get_main_window());
    if (options.apply())
        return true;
    blog(LOG_ERROR, "[Plate 13] Cannot access OBS Studio Mode duplication actions");
    mode->setChecked(false);
    QMessageBox::warning(main, "Enable Plate Mode", "Could not configure Studio Mode. Error code: 13.");
    return false;
}
void Surface::fail(QString title, QString text) {
    if (auto *open = qobject_cast<QMessageBox *>(editor.data()); open && open->text() == text)
        return;
    auto *d = new QMessageBox(QMessageBox::Warning, title, text, QMessageBox::Ok, layers.root);
    d->setTextFormat(Qt::PlainText);
    editor = d;
    d->setAttribute(Qt::WA_DeleteOnClose);
    d->open();
}
Surface::~Surface() {
    detach();
    delete layers.root.data();
    delete layouts.root.data();
    delete mode.data();
}
void Surface::detach() {
    options.stop();
    studioChecked = false;
    meters.begin();
    meters.end();
    selection.clear();
    anchor.clear();
    gestures = nullptr;
    gridGestures = nullptr;
    layoutSelection.clear();
    layoutAnchor.clear();
    timer.stop();
    if (layers.dock && layers.dock->parentWidget())
        layers.dock->parentWidget()->removeEventFilter(this);
    refresh = false;
    if (mode) {
        QSignalBlocker block(mode);
        mode->setChecked(false);
    }
    for (auto *p : {&layers, &layouts}) {
        if (!p->dock)
            continue;
        if (p->root)
            p->root->hide();
        if (p->original) {
            p->original->removeEventFilter(this);
            p->original->setEnabled(!p->wasDisabled);
        }
        p->dock->setWindowTitle(p->title);
        p->dock->toggleViewAction()->setText(p->action);
        p->dock = nullptr;
        p->original = nullptr;
    }
    if (editor)
        editor->close();
    monitor.reset();
    mix.reset();

    cache.clear();
    thumbnails.clear();
    drawnLayers.clear();
    drawnPresets.clear();
    drawnSummaries.clear();
    tallies.clear();

    configured = false;
}
void Surface::clear() {
    detach();
    saved.clear();
}
void Surface::load(const QByteArray &data) {
    clear();
    saved = data;
}
QByteArray Surface::save() {
    if (!mix)
        return saved;

    if (mix->state.scenes[0].isEmpty() && mix->state.layers.isEmpty())
        return {};
    // OBS autosaves can observe a transition or native edit before poll().
    // Don't consume the only change notification and leave disabled controls.
    refresh |= mix->sync();
    return mix->state.save();
}
void Surface::tbarMoved() {
    if (mix)
        mix->tbarMoved();
}
void Surface::transitionStopped() {
    if (!mix)
        return;
    if (mix->route.studio) {
        if (gestures)
            gestures->cancel();
        if (gridGestures)
            gridGestures->cancel();
    }
    mix->transitionStopped();
    // The video-stop event sometimes precedes the final audio mix.
    // Wait for both buses to settle before changing either tally.
    timer.start(16);
    refresh = true;
}
void Surface::poll() {
    if (!layers.root || !layouts.root || !mix)
        return;
    bool changed = mix->sync() || refresh;
    if (!ensureOptions())
        return;
    if (!mix->error.isEmpty())
        fail("Prepare scene", std::exchange(mix->error, QString()));
    if (mix->route.busy) {
        if (mix->route.interruptible)
            return;
        if (gestures)
            gestures->cancel();
        if (gridGestures)
            gridGestures->cancel();
        return;
    }
    if (timer.interval() != 125)
        timer.start(125);
    refresh = false;
    if (!layers.root->isVisible() && !layouts.root->isVisible()) {
        if (changed)
            configured = false;
        monitor.reset();
        return;
    }
    if (changed || configured != mix->ready() || canvas() != videoSize)
        draw();
    if (layers.root->isVisible()) {
        if (!monitor) {
            monitor = std::make_unique<Monitor>();
            monitor->update(*mix);
        }
        const auto frames = monitor->poll();
        QSet<QString> updated;
        for (auto it = frames.cbegin(); it != frames.cend(); ++it) {
            auto &old = cache[it.key()];
            if (old.sourceSize != it->sourceSize || old.pixels != it->pixels) {
                old = it.value();
                updated.insert(it.key());
            }
        }
        if (!updated.isEmpty())
            for (const auto &tile : thumbnails)
                if (tile.picture->isVisibleTo(layers.root) &&
                    std::any_of(tile.keys.begin(), tile.keys.end(),
                                [&](const auto &key) { return updated.contains(key); }))
                    updatePicture(tile);
    } else
        monitor.reset();
}
void Surface::updatePicture(const Thumbnail &tile) {
    auto size = videoSize.scaled(tile.picture->size(), Qt::KeepAspectRatio);
    if (size.isEmpty())
        return;
    QPixmap pix(size);
    pix.fill(Qt::transparent);
    QPainter p(&pix);
    // A shot may be drawn before Qt polishes its label. Use the same
    // opaque host palette for first paint and all later video samples.
    auto palette = QApplication::palette();
    auto base = palette.color(QPalette::Base);
    base.setAlpha(255);
    auto alt = palette.color(QPalette::Text);
    alt.setAlpha(16);
    p.fillRect(pix.rect(), base);
    for (int y = 0; y < size.height(); y += 6)
        for (int x = (y / 6 % 2) * 6; x < size.width(); x += 12)
            p.fillRect(x, y, 6, 6, alt);
    for (int i = 0; i < tile.keys.size(); ++i) {
        auto sample = cache.value(tile.keys.at(i));
        if (!sample.sourceSize.isEmpty()) {
            auto placement = mix->placement(tile.choices.at(i), sample.sourceSize);
            const auto &r = placement.pixels;
            if (!r.isEmpty()) {
                p.save();
                p.setRenderHint(QPainter::SmoothPixmapTransform);
                p.scale(double(size.width()) / videoSize.width(), double(size.height()) / videoSize.height());
                p.setTransform(placement.matrix, true);
                double sx = double(sample.pixels.width()) / sample.sourceSize.width();
                double sy = double(sample.pixels.height()) / sample.sourceSize.height();
                p.drawImage(QRectF(QPointF(), r.size()), sample.pixels,
                            QRectF(r.x() * sx, r.y() * sy, r.width() * sx, r.height() * sy));
                p.restore();
            }
        }
    }
    if (tile.removed) {
        if (tile.keys.isEmpty())
            p.drawPixmap(pix.rect(), audioIcon(size));
        int h = pix.height() / 2;
        p.translate(pix.width() / 2, pix.height() / 2);
        p.scale(h / 24., h / 24.);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(QPen(QColor(248, 61, 68), 2.5, Qt::SolidLine, Qt::RoundCap));
        p.drawRoundedRect(QRect(-7, -6, 14, 16), 2, 2);
        p.drawLine(-9, -9, 9, -9);
        p.drawLine(-2, -12, 2, -12);
        p.drawLine(-2, -2, -2, 6);
        p.drawLine(2, -2, 2, 6);
    }
    p.end();
    tile.picture->setPixmap(pix);
}
void Surface::stage(const std::function<void(Stack &)> &edit, bool cue) {
    if (!mix)
        return;
    if (mix->stage(edit, cue) && !mix->route.busy)
        obs_frontend_save();
    if (!mix->error.isEmpty())
        fail("Edit tiles", std::exchange(mix->error, QString()));
    draw();
}
void Surface::editLayer(QString id, const std::function<void(Layer &, Stack &)> &edit, bool cue) {
    stage(
        [&](Stack &s) {
            for (auto &l : s.layers)
                if (l.id == id)
                    edit(l, s);
        },
        cue);
}
void Surface::cueTile(QString id, bool toggle) {
    selection = {id};
    anchor = id;
    stage(
        [&](Stack &s) {
            for (const auto &l : std::as_const(s.layers)) {
                auto *group = l.group(id);
                if (!group && !l.find(id))
                    continue;
                if (group && group->id != id) {
                    if (!findCue(s.preview, id))
                        s.choose(l, group->members);
                } else if (toggle)
                    s.toggle(l, group ? group->members : QStringList{id});
                else
                    s.choose(l, group ? group->members : QStringList{id});
                break;
            }
        },
        true);
    if (mix && findCue(mix->state.preview, id))
        mix->select(id);
}
void Surface::reorder(int bank, int from, int row, int gap, QString into) {
    if (!mix)
        return;
    // A hotkey can start a transition between mouse press and release.
    if (mix->sync() || !mix->editable() || mix->route.preview != bank) {
        draw();
        return;
    }
    if (from >= 0) {
        stage([=](Stack &s) {
            s.layers.move(from, row);
            s.restack();
        });
    } else {
        auto next = mix->state;
        if (!next.moveTiles(selection, row, gap, into)) {
            draw();
            return;
        }
        if (next.preview == mix->state.preview) {
            mix->state = next;
            draw();
        } else
            stage([&](Stack &s) { s = next; });
    }
    obs_frontend_save();
}
void Surface::removeTiles(QSet<QString> ids) {
    if (!mix || !mix->editable() || ids.isEmpty())
        return;
    ids = mix->state.leaves(ids);
    QString question = QString("Remove %1 selected tiles?").arg(ids.size());
    if (ids.size() == 1)
        for (const auto &l : mix->state.layers)
            if (const auto *tile = l.find(*ids.begin()))
                question = "Remove tile “" + tile->name + "”?";
    confirmRemoval(ids.size() == 1 ? "Remove tile" : "Remove tiles", question,
                   [this, ids] { stage([&](Stack &s) { s.removeTiles(ids); }); });
}
void Surface::draw() {
    if (!layers.root || !layouts.root || !mix || (configured && mix->route.busy))
        return;
    const auto &s = mix->state;
    const auto &r = mix->route;
    const bool enabled = mix->editable();
    auto *preview = r.studio && r.preview >= 0 && r.duplicate ? &s.preview : nullptr;
    auto *program = r.program >= 0 ? &s.program : nullptr;
    layouts.add->setEnabled(enabled && !s.layers.isEmpty() && (r.studio || r.program >= 0));
    // Compact lanes show only the current selections, including Clear.
    QMap<int, QStringList> summaries;
    for (int row = 0; row < s.layers.size(); ++row) {
        const auto &layer = s.layers.at(row);
        if (!layer.collapsed)
            continue;
        auto &keys = summaries[row];
        auto append = [&](const Bus *bus) {
            auto ids = bus ? visible(layer, *bus) : QStringList{};
            keys << (ids.isEmpty() ? QStringList{QString{}} : ids);
        };
        append(r.studio ? preview : program);
        if (r.studio && program)
            append(program);
        keys.removeDuplicates();
    }
    // A cue or Take usually changes only tallies and framing. Keep the
    // actual controls, focus, meters and scroll positions in that case.
    if (configured && enabled && gestures && videoSize == canvas() && drawnScale == s.thumbnailScale &&
        drawnLayers == s.layers && drawnPresets == s.presets && drawnSummaries == summaries) {
        for (const auto &set : tallies)
            set(preview, program);
        for (const auto &tile : thumbnails)
            if (tile.picture->isVisibleTo(layers.root))
                updatePicture(tile);
        gestures->restore();
        if (gridGestures)
            gridGestures->restore();
        return;
    }
    drawnScale = s.thumbnailScale;
    drawnLayers = s.layers;
    drawnPresets = s.presets;
    drawnSummaries = summaries;
    tallies.clear();
    auto bind = [&](auto *button, auto matches) {
        auto set = [button, matches](const Bus *pv, const Bus *pg) {
            button->setTally(pv && matches(*pv), pg && matches(*pg));
        };
        set(preview, program);
        tallies.append(set);
    };
    configured = mix->ready();
    videoSize = canvas();
    thumbnails.clear();
    bool focused = layers.scroll->isAncestorOf(QApplication::focusWidget()) && !selection.isEmpty();
    bool gridFocused =
        layouts.scroll->isAncestorOf(QApplication::focusWidget()) && !layoutSelection.isEmpty();
    gestures = nullptr;
    gridGestures = nullptr;
    auto *lanes = new Lanes;
    auto *rows = content(layers.scroll, lanes), *list = content(layouts.scroll);
    layers.add->setVisible(configured);
    layouts.add->setVisible(configured);
    layers.add->setEnabled(enabled);
    {
        QSignalBlocker block(thumbnailSize);
        const int pct = (s.thumbnailScale - Stack::minScale) * 20;
        thumbnailSize->setValue(pct);
        thumbnailSize->setToolTip(QString::number(pct) + "%");
        thumbnailSize->setAccessibleDescription(thumbnailSize->toolTip());
    }
    thumbnailSize->setVisible(!s.layers.isEmpty());
    thumbnailLabel->setVisible(!s.layers.isEmpty());
    layers.status->setText("Drop an image or video, or add a new layer.");
    layers.status->setVisible(s.layers.isEmpty());
    layouts.status->hide();
    auto *body = rows->parentWidget();
    meters.begin();
    if (enabled)
        gestures = new Reorder(*this, body);
    else {
        selection.clear();
        anchor.clear();
    }
    for (int row = 0; row < s.layers.size(); ++row) {
        const auto &l = s.layers.at(row);
        const auto id = l.id;
        auto *line = new QHBoxLayout;
        line->setSpacing(4);
        auto *group = new QVBoxLayout;
        group->setSpacing(2);
        group->addLayout(line);
        if (!l.color.isEmpty()) {
            QColor tint(l.color);
            tint.setAlpha(48);
            lanes->colors.append({line, tint});
        }
        rows->addLayout(group);
        if (row) {
            auto *separator = new QFrame;
            separator->setFrameShape(QFrame::HLine);
            separator->setFixedHeight(1);
            separator->setForegroundRole(QPalette::Mid);
            group->insertWidget(0, separator);
        }
        auto *grip = new Grip;
        grip->setFixedWidth(24);
        grip->setEnabled(enabled);
        grip->setFocusPolicy(Qt::TabFocus);
        grip->setAccessibleName(QString("Layer %1 options").arg(row + 1));
        grip->setToolTip("Right-click for layer options");
        grip->setObjectName("layerGrip" + QString::number(row));
        grip->setProperty("plateLayerId", id);
        grip->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(grip, &QWidget::customContextMenuRequested, this,
                [=](QPoint pt) { layerMenu(id, grip->mapToGlobal(pt)); });
        if (gestures)
            gestures->lane(grip);
        grip->installEventFilter(this);
        line->addWidget(grip);
        auto cleared = [this, row](const Bus &bus) { return visible(drawnLayers.at(row), bus).isEmpty(); };
        if (l.collapsed) {
            for (const auto &key : summaries.value(row)) {
                auto *choice = l.find(key);
                const auto name = choice          ? choice->name
                                  : key.isEmpty() ? QString("Clear")
                                                  : l.removed.value(key);
                auto *label = new Tally<QLabel>(name);
                bind(label, [key, cleared](const Bus &bus) {
                    return key.isEmpty() ? cleared(bus) : findCue(bus, key) != nullptr;
                });
                label->setObjectName("summary" + QString::number(row));
                tileCaption(label, label, name, 104);
                label->setMinimumHeight(label->fontMetrics().height() + 8);
                label->setFixedWidth(label->fontMetrics().horizontalAdvance(label->text()) + 20);
                if (l.removed.contains(key)) {
                    auto *opacity = new QGraphicsOpacityEffect(label);
                    opacity->setOpacity(0.55);
                    label->setGraphicsEffect(opacity);
                }
                line->addWidget(label, 0, Qt::AlignVCenter);
            }
            line->addStretch();
            continue;
        }
        auto *clear = new Tally<QToolButton>(QString("Clear layer %1").arg(row + 1));
        bind(clear, cleared);
        clear->setObjectName("clearLayer" + QString::number(row));
        auto *icon = tileFace(clear, "Clear", s.thumbnailScale);
        icon->setPixmap(clearIcon(icon->size()));
        line->addStrut(clear->height() + 2 * lanePadding);
        // Count the enclosure inside the gap between visible card edges.
        const int controlGap = line->spacing();
        line->setSpacing(0);
        int previousInset = 0;
        auto addCard = [&](QWidget *card, int inset = 0) {
            line->addSpacing(tileGap - previousInset - inset);
            line->addWidget(card);
            previousInset = inset;
        };
        line->addSpacing(controlGap);
        line->addWidget(clear);
        connect(clear, &QToolButton::clicked, this, [this, id] {
            selection.clear();
            anchor.clear();
            stage(
                [&](Stack &s) {
                    for (auto &l : s.layers)
                        if (l.id == id)
                            s.choose(l, {});
                },
                true);
        });
        for (const auto &key : l.removed.keys()) {
            if (!program || !findCue(*program, key))
                continue;
            auto *ghost = new Tally<QToolButton>(l.removed.value(key));
            ghost->setTally(false, true);
            ghost->setObjectName("removed" + QString::number(row));
            auto *pic = tileFace(ghost, l.removed.value(key), s.thumbnailScale);
            auto item = mix->item(key);
            auto *src = item ? obs_sceneitem_get_source(item) : nullptr;
            Thumbnail t{{}, {}, pic, true};
            if (hasVideo(src)) {
                t.keys << QString::fromUtf8(obs_source_get_uuid(src));
                t.choices << key;
            }
            thumbnails.append(t);
            updatePicture(thumbnails.last());
            for (auto *child : ghost->findChildren<QLabel *>()) {
                auto *opacity = new QGraphicsOpacityEffect(child);
                opacity->setOpacity(.6);
                child->setGraphicsEffect(opacity);
            }
            ghost->setFocusPolicy(Qt::NoFocus);
            ghost->setAttribute(Qt::WA_TransparentForMouseEvents);
            addCard(ghost);
        }
        auto shot = [&](QString key, QString name, QStringList ids, int first, int after,
                        QString parent = {}) {
            bool header = ids.size() > 1;
            auto *btn = new Tally<QToolButton>(name);
            bind(btn, [ids](const Bus &bus) {
                return std::all_of(ids.begin(), ids.end(), [&](const auto &id) { return findCue(bus, id); });
            });
            btn->setObjectName((header ? "group" : "shot") + QString::number(row) + "_" + key);
            auto *picture = tileFace(btn, name, s.thumbnailScale);
            Thumbnail thumbnail{{}, {}, picture};
            QSet<obs_source_t *> audio;
            for (const auto &k : ids) {
                auto *c = l.find(k);
                if (!c)
                    continue;
                auto src = mix->choices().value(k);
                if (src && (obs_source_get_output_flags(src) & OBS_SOURCE_AUDIO) && !audio.contains(src)) {
                    meters.bind(src, picture, audio.size());
                    audio.insert(src);
                }
                if (hasVideo(src)) {
                    thumbnail.choices << k;
                    thumbnail.keys << (c->source);
                }
            }
            if (thumbnail.keys.isEmpty() && !audio.isEmpty()) {
                picture->setPixmap(audioIcon(picture->size()));
                btn->setAccessibleDescription("Audio only");
            } else {
                thumbnails.append(thumbnail);
                updatePicture(thumbnails.last());
            }
            if (gestures)
                gestures->tile(key, btn, first, after, parent, header);
            connect(btn, &QToolButton::clicked, this, [this, key] { cueTile(key, false); });
            btn->setContextMenuPolicy(Qt::CustomContextMenu);
            connect(btn, &QWidget::customContextMenuRequested, this, [=](QPoint pt) {
                auto at = btn->mapToGlobal(pt);
                if (header)
                    groupMenu(id, at, key);
                else
                    tileMenu(id, at, key);
            });
            return btn;
        };
        for (int i = 0; i < l.choices.size(); ++i) {
            const auto &c = l.choices.at(i);
            const auto *g = l.group(c.id);
            if (!g) {
                addCard(shot(c.id, c.name, {c.id}, i, i + 1));
                continue;
            }
            if (g->members.first() != c.id)
                continue;
            int after = i + 1;
            while (after < l.choices.size() && g->members.contains(l.choices.at(after).id))
                ++after;
            auto *head = shot(g->id, g->name, g->members, i, after);
            QList<QWidget *> members;
            for (int j = i; j < l.choices.size(); ++j) {
                const auto &member = l.choices.at(j);
                if (g->members.contains(member.id))
                    members << shot(member.id, member.name, {member.id}, j, j + 1, g->id);
            }
            auto *strip = new GroupStrip(head, members, g->expanded, layers.scroll);
            addCard(strip, groupInset);
            connect(strip->arrow, &QToolButton::toggled, this, [this, groupId = g->id, strip](bool on) {
                if (!mix)
                    return;
                if (on)
                    for (const auto &t : thumbnails)
                        if (strip->isAncestorOf(t.picture))
                            updatePicture(t);
                for (auto &layer : mix->state.layers)
                    for (auto &g : layer.groups)
                        if (g.id == groupId) {
                            g.expanded = on;
                            if (!on && gestures) {
                                for (const auto &child : g.members)
                                    selection.remove(child);
                                if (g.members.contains(anchor))
                                    anchor.clear();
                                gestures->restore();
                            }
                            obs_frontend_save();
                            return;
                        }
            });
        }
        auto *tail = new SourceTail(layers.scroll);
        tail->setObjectName("sourceTail" + QString::number(row));
        tail->setEnabled(enabled);
        tail->installEventFilter(this);
        tail->setAccessibleName(QString("Add source to layer %1").arg(row + 1));
        auto *add = tail->add;
        add->setObjectName("addSource" + QString::number(row));
        add->setAccessibleName("Add source");
        connect(add, &QPushButton::clicked, this,
                [=] { sourceMenu(id, add->mapToGlobal(add->rect().bottomLeft())); });
        if (gestures)
            gestures->tail(tail, add);
        line->addSpacing(controlGap - previousInset);
        line->addWidget(tail, 1);
    }
    meters.end();
    layers.scroll->setWidget(body);
    if (gestures) {
        gestures->restore();
        if (focused && !selection.isEmpty())
            body->setFocus();
    }
    if (monitor)
        monitor->update(*mix);
    auto *grid = s.presets.isEmpty() ? nullptr : new LayoutGrid;
    if (grid) {
        list->setContentsMargins(6, 2, 6, 2);
        list->addWidget(grid);
    }
    if (grid && enabled)
        gridGestures = new Reorder(*this, list->parentWidget(), grid);
    else {
        layoutSelection.clear();
        layoutAnchor.clear();
    }
    for (int i = 0; i < s.presets.size(); ++i) {
        auto &preset = s.presets.at(i);
        const auto active = s.included(preset.layout);
        auto *btn = new Tally<QPushButton>(preset.name);
        bind(btn, [this, i](const Bus &bus) { return mix->state.matches(drawnPresets.at(i).layout, bus); });
        auto *body = new QHBoxLayout(btn);
        body->setContentsMargins(12, 3, 5, 3);
        btn->setObjectName("layout" + QString::number(i));
        btn->setEnabled(enabled);
        auto *label = new LayoutName(preset.name);
        label->setEnabled(!active.isEmpty());
        body->addWidget(label, 1);
        auto *options = optionsButton(preset.name);
        body->addWidget(options);
        grid->add(btn);
        if (gridGestures)
            gridGestures->tile(preset.id, btn);
        connect(options, &QPushButton::clicked, this,
                [=] { presetMenu(i, options->mapToGlobal(options->rect().bottomLeft())); });

        connect(btn, &QPushButton::clicked, this, [this, id = preset.id, m = preset.layout] {
            layoutSelection = {id};
            layoutAnchor = id;
            if (mix && !mix->state.included(m).isEmpty())
                stage([&](Stack &s) { s.recall(m); }, true);
            else if (gridGestures)
                gridGestures->restore();
        });
        btn->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(btn, &QWidget::customContextMenuRequested, this,
                [=](QPoint pt) { presetMenu(i, btn->mapToGlobal(pt)); });
    }
    layouts.scroll->setWidget(list->parentWidget());
    if (gridGestures) {
        gridGestures->restore();
        if (gridFocused && !layoutSelection.isEmpty())
            list->parentWidget()->setFocus();
    }
    // Keep the normal paint, focus and geometry during a Take. Suppress
    // activation here; Mixer also validates the actual output on every edit.
    for (auto *panel : {layers.root.data(), layouts.root.data()})
        for (auto *b : panel->findChildren<QAbstractButton *>())
            b->installEventFilter(this);
}
void Surface::sourceMenu(QString id, QPoint point) {
    if (!mix || !mix->editable())
        return;
    auto *m = new QMenu(layers.root);
    m->setAttribute(Qt::WA_DeleteOnClose);
    editor = m;
    QMap<QString, QString> names;
    obs_enum_sources(
        [](void *opaque, obs_source_t *src) {
            if (supported(src))
                (*static_cast<QMap<QString, QString> *>(
                    opaque))[QString::fromUtf8(obs_source_get_name(src))] =
                    QString::fromUtf8(obs_source_get_uuid(src));
            return true;
        },
        &names);
    // OBS global devices already feed the mix independently of the scene.
    for (uint32_t channel = 1; channel < MAX_CHANNELS; ++channel) {
        OBSSourceAutoRelease global = obs_get_output_source(channel);
        if (global)
            names.remove(QString::fromUtf8(obs_source_get_name(global)));
    }
    if (!names.isEmpty()) {
        auto *reuse = m->addAction("Add existing source…", this, [=] {
            auto *d = new QInputDialog(layers.root);
            editor = d;
            d->setAttribute(Qt::WA_DeleteOnClose);
            d->setWindowTitle("Add existing source");
            d->setLabelText("Choose a source");
            d->setComboBoxItems(names.keys());
            connect(d, &QInputDialog::textValueSelected, this, [=](QString n) {
                if (names.contains(n))
                    addChoice(id, {n, names.value(n)});
            });
            d->open();
        });
        reuse->setObjectName("source");
        m->addSeparator();
    }
    QList<QPair<QString, QString>> types;
    const char *type = nullptr;
    for (size_t j = 0; obs_enum_input_types(j, &type); ++j)
        if (supportedType(type))
            types.emplaceBack(obs_source_get_display_name(type), type);
    std::sort(types.begin(), types.end());
    for (const auto &entry : types) {
        auto *a = m->addAction(entry.first, this, [=] { createSource(id, entry.second, entry.first); });
        a->setObjectName(entry.second);
    }
    m->popup(point);
}
void Surface::changeLane(QString id, const std::function<void(Layer &)> &edit) {
    if (!mix || !mix->editable())
        return;
    const int row = mix->state.order().indexOf(id);
    if (row < 0)
        return;
    edit(mix->state.layers[row]);
    draw();
    obs_frontend_save();
}
void Surface::groupMenu(QString id, QPoint point, QString key) {
    if (!mix || !mix->editable())
        return;
    const int row = mix->state.order().indexOf(id);
    if (row < 0)
        return;
    const auto *g = mix->state.layers.at(row).group(key);
    if (!g)
        return;
    auto *m = new QMenu(layers.root);
    m->setAttribute(Qt::WA_DeleteOnClose);
    editor = m;
    menuAction(m, "renameGroup", "Rename group…", [=, name = g->name] {
        ask("Rename group", "Group name", name, [=](QString name) {
            changeLane(id, [&](Layer &l) {
                for (auto &item : l.groups)
                    if (item.id == key)
                        item.name = name;
            });
        });
    });
    menuAction(m, "ungroup", "Ungroup", [=] {
        changeLane(id, [&](Layer &l) {
            l.groups.removeIf([&](const TileGroup &item) {
                if (item.id != key)
                    return false;
                selection = QSet<QString>(item.members.begin(), item.members.end());
                anchor = item.members.first();
                return true;
            });
        });
    });
    m->addSeparator();
    const auto ids = selection.contains(key) ? selection : QSet<QString>{key};
    menuAction(m, "removeChoice", QString("Remove %1 tiles…").arg(mix->state.leaves(ids).size()),
               [this, ids] { removeTiles(ids); });
    m->popup(point);
}
void Surface::tileMenu(QString id, QPoint point, QString choice) {
    if (!mix)
        return;
    auto &s = mix->state;
    int i = s.order().indexOf(id);
    if (i < 0)
        return;
    auto *m = new QMenu(layers.root);
    m->setAttribute(Qt::WA_DeleteOnClose);
    editor = m;

    auto selected = visible(s.layers.at(i), s.preview);
    if (auto *ch = s.layers.at(i).find(choice)) {
        const bool staged = selected.contains(choice) &&
                            (!mix->route.studio || (mix->route.preview >= 0 && mix->route.duplicate));
        const bool video = hasVideo(mix->choices().value(choice));
        if (video)
            menuAction(m, "geometry", "Edit Transform…", [=] {
                if (!mix)
                    return;
                mix->sync();
                if (!mix->editable())
                    return;
                mix->select(choice);
                if (auto it = mix->item(choice))
                    obs_frontend_open_sceneitem_edit_transform(it);
            })->setEnabled(staged);
        if (auto src = mix->choices().value(choice)) {
            if (obs_source_configurable(src))
                menuAction(m, "properties", "Properties…", [=] { sourceDialog(choice, "properties"); });
            menuAction(m, "filters", "Filters…", [=] { sourceDialog(choice, "filters"); });
            if (obs_source_get_output_flags(src) & OBS_SOURCE_INTERACTION)
                menuAction(m, "interact", "Interact…", [=] { sourceDialog(choice, "interact"); });
        }
        m->addSeparator();
        menuAction(m, "duplicate", "Duplicate tile…", [=, label = ch->name] {
            ask("Duplicate tile", "New tile name", label + " copy", [=](QString n) {
                editLayer(
                    id,
                    [&](Layer &l, Stack &s) {
                        if (auto *base = l.find(choice)) {
                            auto copy = base->duplicate(n);
                            l.choices << copy;
                            l.collapsed = false;
                            if (mix->route.studio)
                                s.choose(l, {copy.id});
                        }
                    },
                    true);
                selectNewTile(id);
            });
        });

        menuAction(m, "renameTile", "Rename tile…", [=, label = ch->name] {
            ask("Rename tile", "Tile name", label, [=](QString n) {
                editLayer(id, [&](Layer &l, Stack &) {
                    for (auto &c : l.choices)
                        if (c.id == choice)
                            c.name = n;
                });
            });
        });
        const auto ids = selection.contains(choice) ? selection : QSet<QString>{choice};
        if (s.layers.at(i).canGroup(ids)) {
            m->addSeparator();
            menuAction(m, "groupTiles", "Group tiles…", [=] {
                ask("Group tiles", "Group name", {}, [=](QString name) {
                    editLayer(id, [&](Layer &l, Stack &s) {
                        if (!l.canGroup(ids))
                            return;
                        TileGroup g{name, ids.values()};
                        l.groups << g;
                        l.syncGroups();
                        s.completeGroups();
                        selection = {g.id};
                        anchor = g.id;
                    });
                });
            });
        }
        const int count = s.leaves(ids).size();
        const auto label = count == 1 ? QString("Remove tile…") : QString("Remove %1 tiles…").arg(count);
        menuAction(m, "removeChoice", label, [this, ids] { removeTiles(ids); });
    }
    m->popup(point);
}
void Surface::layerMenu(QString id, QPoint point) {
    if (!mix || !mix->editable())
        return;
    auto &s = mix->state;
    int i = s.order().indexOf(id);
    if (i < 0)
        return;
    auto *m = new QMenu(layers.root);
    m->setAttribute(Qt::WA_DeleteOnClose);
    editor = m;
    menuAction(m, "collapse", s.layers.at(i).collapsed ? "Expand layer" : "Collapse layer",
               [this, id] { changeLane(id, [](Layer &l) { l.collapsed = !l.collapsed; }); });
    auto *include = menuAction(m, "include", "Ignore this layer on layout changes", [=] {
        editLayer(id, [](Layer &l, Stack &) { l.independent = !l.independent; });
    });
    include->setCheckable(true);
    include->setChecked(s.layers.at(i).independent);
    m->addSeparator();
    const auto current = s.layers.at(i).color;
    menuAction(m, "layerColor", "Layer color…", [=] {
        auto *d = new QColorDialog(current.isEmpty() ? layers.root->palette().color(QPalette::Highlight)
                                                     : QColor(current),
                                   layers.root);
        editor = d;
        d->setAttribute(Qt::WA_DeleteOnClose);
        d->setWindowTitle("Layer color");
        connect(d, &QColorDialog::colorSelected, this,
                [=](QColor color) { changeLane(id, [&](Layer &l) { l.color = color.name(); }); });
        d->open();
    });
    if (!current.isEmpty())
        menuAction(m, "resetColor", "Reset layer color",
                   [=] { changeLane(id, [](Layer &l) { l.color.clear(); }); });
    m->addSeparator();
    menuAction(m, "remove", "Remove layer…", [this, id] {
        if (!mix || !mix->editable())
            return;
        mix->sync();
        for (const auto &l : std::as_const(mix->state.layers)) {
            if (l.id != id)
                continue;
            if (!visible(l, mix->state.program).isEmpty()) {
                blog(LOG_INFO, "[Plate 02] Refused live layer removal %s", qPrintable(id));
                fail("Remove layer", "Can’t remove this layer because it’s currently live. Error code: 02.");
                return;
            }
            auto erase = [this, id] { stage([&](Stack &s) { s.erase(id); }); };
            if (l.choices.isEmpty())
                erase();
            else
                confirmRemoval("Remove layer", "Remove this layer and all its tiles from every layout?",
                               erase);
            return;
        }
    });
    m->popup(point);
}
void Surface::reorderLayouts(int bank, int gap) {
    if (!mix || mix->sync() || !mix->editable() || mix->route.preview != bank) {
        draw();
        return;
    }
    auto &presets = mix->state.presets;
    QList<Preset> moved, rest;
    int at = gap;
    for (int i = 0; i < presets.size(); ++i) {
        const auto &preset = presets.at(i);
        if (layoutSelection.contains(preset.id)) {
            moved.append(preset);
            if (i < gap)
                --at;
        } else
            rest.append(preset);
    }
    presets = rest.mid(0, at) + moved + rest.mid(at);
    obs_frontend_save();
    draw();
}
void Surface::removeLayouts(QSet<QString> ids) {
    if (!mix || !mix->editable() || ids.isEmpty())
        return;
    QString question = QString("Remove %1 selected layouts?").arg(ids.size());
    if (ids.size() == 1)
        for (const auto &p : std::as_const(mix->state.presets))
            if (ids.contains(p.id))
                question = "Remove layout “" + p.name + "”?";
    confirmRemoval(ids.size() == 1 ? "Remove layout" : "Remove layouts", question, [this, ids] {
        if (!mix || !mix->editable())
            return;
        mix->state.presets.removeIf([&](const Preset &p) { return ids.contains(p.id); });
        obs_frontend_save();
        draw();
    });
}
void Surface::presetMenu(int i, QPoint point) {
    auto *m = new QMenu(layouts.root);
    m->setAttribute(Qt::WA_DeleteOnClose);
    editor = m;
    m->addAction(mix->route.studio ? "Replace layout with current Preview"
                                   : "Replace layout with current Program",
                 this,
                 [=] {
                     stage([&](Stack &s) {
                         auto saved = s.memory();
                         if (!saved.isEmpty())
                             s.presets[i].layout = saved;
                     });
                 })
        ->setEnabled(!mix->state.memory().isEmpty() && (mix->route.studio || mix->route.program >= 0));
    m->addAction("Rename layout…", this, [=] {
        ask("Rename layout", "Layout name", mix->state.presets.at(i).name,
            [=](QString n) { stage([&](Stack &s) { s.presets[i].name = n; }); });
    });
    const auto id = mix->state.presets.at(i).id;
    const auto ids = layoutSelection.contains(id) ? layoutSelection : QSet<QString>{id};
    m->addAction(ids.size() == 1 ? QString("Remove layout…") : QString("Remove %1 layouts…").arg(ids.size()),
                 this, [this, ids] { removeLayouts(ids); });
    m->popup(point);
}
void Surface::createSource(QString id, QString type, QString label) {
    QString name = label;
    for (int n = 2;; n++) {
        OBSSourceAutoRelease found = obs_get_source_by_name(name.toUtf8());
        if (!found)
            break;
        name = label + " " + QString::number(n);
    }
    ask(
        "Add source", "New source name (" + label + ")", name,
        [=](QString n) {
            if (!mix)
                return;
            mix->sync();
            if (!mix->editable())
                return;
            OBSSourceAutoRelease src = obs_source_create(type.toUtf8(), n.toUtf8(), nullptr, nullptr);
            if (!supported(src)) {
                blog(LOG_ERROR, "[Plate 03] Source creation failed %s type=%s", qPrintable(n),
                     qPrintable(type));
                fail("Add source", "Could not create “" + n + "”. Error code: 03.");
                return;
            }
            Choice choice{n, obs_source_get_uuid(src)};
            addChoice(id, choice);
            if (mix->item(choice.id) && obs_source_configurable(src))
                obs_frontend_open_source_properties(src);
        },
        true);
}
void Surface::sourceDialog(QString key, QString action) {
    if (!mix)
        return;
    auto open = [this, key, action] {
        if (!mix)
            return;
        auto src = mix->choices().value(key);
        if (!src || obs_source_removed(src))
            return;
        if (action == "properties")
            obs_frontend_open_source_properties(src);
        else if (action == "filters")
            obs_frontend_open_source_filters(src);
        else
            obs_frontend_open_source_interaction(src);
    };
    if (!obs_frontend_preview_program_mode_active() || !mix->onProgram(key)) {
        open();
        return;
    }
    QString title = action == "properties" ? "Properties" : action == "filters" ? "Filters" : "Interact";
    auto *warning =
        new QMessageBox(QMessageBox::Warning, title,
                        "This source is currently live. Changes to this source will also affect Program.",
                        QMessageBox::Open | QMessageBox::Cancel, layers.root);
    warning->button(QMessageBox::Open)->setText("Continue");
    warning->setDefaultButton(QMessageBox::Cancel);
    warning->setAttribute(Qt::WA_DeleteOnClose);
    editor = warning;
    connect(warning, &QMessageBox::finished, this, [open](int result) {
        if (result == QMessageBox::Open)
            open();
    });
    warning->open();
}
void Surface::confirmRemoval(QString title, QString question, std::function<void()> remove) {
    auto *d = new QMessageBox(QMessageBox::Question, title, question, QMessageBox::Yes | QMessageBox::Cancel,
                              layers.root);
    d->setTextFormat(Qt::PlainText);
    d->button(QMessageBox::Yes)->setText("Remove");
    d->setDefaultButton(QMessageBox::Cancel);
    d->setAttribute(Qt::WA_DeleteOnClose);
    editor = d;
    connect(d, &QMessageBox::finished, this, [this, remove](int answer) {
        if (answer == QMessageBox::Yes)
            remove();
    });
    d->open();
}
class SourceNameDialog final : public QInputDialog {
  public:
    using QInputDialog::QInputDialog;
    void done(int result) override {
        if (result == Accepted) {
            OBSSourceAutoRelease src = obs_get_source_by_name(textValue().trimmed().toUtf8());
            if (src) {
                QMessageBox::warning(this, windowTitle(), "The name is already in use.");
                if (auto *field = findChild<QLineEdit *>())
                    field->selectAll();
                return;
            }
        }
        QInputDialog::done(result);
    }
};
void Surface::ask(QString title, QString label, QString value, std::function<void(QString)> done,
                  bool uniqueSource) {
    auto *d = uniqueSource ? new SourceNameDialog(layers.root) : new QInputDialog(layers.root);
    editor = d;
    d->setAttribute(Qt::WA_DeleteOnClose);
    d->setWindowTitle(title);
    d->setLabelText(label);
    d->setTextValue(value);
    connect(d, &QInputDialog::textValueSelected, this, [done](QString n) {
        if (!n.trimmed().isEmpty())
            done(n.trimmed());
    });
    d->open();
    if (auto *box = d->findChild<QDialogButtonBox *>()) {
        auto *ok = box->button(QDialogButtonBox::Ok);
        ok->setEnabled(!value.trimmed().isEmpty());
        connect(d, &QInputDialog::textValueChanged, ok,
                [ok](const QString &n) { ok->setEnabled(!n.trimmed().isEmpty()); });
    }
}
void Surface::addChoice(QString id, Choice c) {
    stage(
        [&](Stack &s) {
            if (id.isEmpty()) {
                Layer layer;
                id = layer.id;
                s.layers.prepend(layer);
            }
            const int row = s.order().indexOf(id);
            if (row < 0)
                return;
            auto &l = s.layers[row];
            OBSSourceAutoRelease src = obs_get_source_by_uuid(c.source.toUtf8());
            if (!src || !qstrcmp(obs_source_get_unversioned_id(src), "ffmpeg_source")) {
                c.frame.bounds = OBS_BOUNDS_SCALE_INNER;
                c.frame.width = canvas().width();
                c.frame.height = canvas().height();
            } else {
                auto w = obs_source_get_width(src), h = obs_source_get_height(src);
                if (w && h)
                    c.frame.sx = c.frame.sy = qMin(float(canvas().width()) / w, float(canvas().height()) / h);
            }
            selection.clear();
            anchor.clear();
            l.choices << c;
            l.collapsed = false;
            if (mix->route.studio)
                s.choose(l, {c.id});
        },
        mix && mix->route.studio);
    selectNewTile(id);
}
void Surface::selectNewTile(const QString &layer) {
    if (!mix || !mix->editable())
        return;
    const auto row = mix->state.order().indexOf(layer);
    if (row < 0)
        return;
    if (mix->state.layers.at(row).choices.isEmpty())
        return;
    const auto choice = mix->state.layers.at(row).choices.last().id;
    if (mix->route.studio)
        mix->select(choice);
    reveal(layers.scroll, QString("shot%1_%2").arg(row).arg(choice));
}
void Surface::dropFiles(const QStringList &paths, const QPoint &pos) {
    QString target;
    auto *view = layers.scroll->viewport();
    if (view->isVisible() && view->rect().contains(view->mapFromGlobal(pos))) {
        auto *body = layers.scroll->widget();
        int y = body->mapFromGlobal(pos).y();
        for (auto *label : body->findChildren<QLabel *>()) {
            auto id = label->property("plateLayerId").toString();
            if (id.isEmpty())
                continue;
            int row = mix->state.order().indexOf(id);
            auto *line = row < 0 ? nullptr : body->layout()->itemAt(row);
            if (line && line->geometry().contains(QPoint(label->x(), y))) {
                if (mix->state.layers.at(row).collapsed)
                    return;
                target = id;
                break;
            }
        }
    }
    for (const auto &path : paths) {
        QFileInfo file(path);
        OBSDataAutoRelease data = obs_data_create();
        const bool movie = isMovie(path);
        obs_data_set_string(data, movie ? "local_file" : "file", path.toUtf8());
        if (movie)
            obs_data_set_bool(data, "is_local_file", true);
        auto name = file.fileName();
        for (int n = 2;; ++n) {
            OBSSourceAutoRelease found = obs_get_source_by_name(name.toUtf8());
            if (!found)
                break;
            name = file.fileName() + " " + QString::number(n);
        }
        OBSSourceAutoRelease source =
            obs_source_create(movie ? "ffmpeg_source" : "image_source", name.toUtf8(), data, nullptr);
        if (!source || !file.isFile() || !file.isReadable() ||
            (!movie && (!obs_source_get_width(source) || !obs_source_get_height(source)))) {
            blog(LOG_ERROR, "[Plate 04] Cannot load %s", qPrintable(path));
            fail("Add source", "Cannot open “" + file.fileName() + "”. Error code: 04.");
            continue;
        }
        Choice c{obs_source_get_name(source), obs_source_get_uuid(source)};
        addChoice(target, c);
    }
    obs_frontend_save();
}
} // namespace plate
