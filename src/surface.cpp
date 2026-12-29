#include "surface.hpp"
#include "reorder.hpp"
#include <QApplication>
#include <QCheckBox>
#include <QDialogButtonBox>
#include <QDockWidget>
#include <QDropEvent>
#include <QFileInfo>
#include <QInputDialog>
#include <QKeyEvent>
#include <QMainWindow>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QPainter>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QToolButton>
#include <QToolTip>
#include <algorithm>
#include <obs-frontend-api.h>
#include <type_traits>

namespace plate {
namespace {
// Paint over the native button so the host keeps its hover, focus and pressed states.
template <class Base> class Tally final : public Base {
    const bool preview, program;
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
    Tally(const QString &name, bool pvw, bool pgm, bool clear = false) : preview(pvw), program(pgm) {
        constexpr bool shot = !std::is_same_v<Base, QPushButton>;
        QStringList labels{name};
        if (preview)
            labels << (shot ? "Used in Preview" : "Matches Preview");
        if (program)
            labels << (shot ? "Used in Program" : "Matches Program");
        if constexpr (std::is_same_v<Base, QToolButton>)
            if (!clear)
                labels << "Thumbnail shows staged framing";
        auto description = labels.join(" · ");
        this->setAccessibleName(description);
        this->setToolTip(description);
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

// Reserve the button's space even when hidden. The whole unused end of a
// lane owns hover, including the button, so crossing into it never closes it.
class SourceTail final : public QLabel {
    QScrollArea *scroll;
    void alignButton() {
        // A longer neighbouring lane may have scrolled this lane to the left.
        int left = scroll->horizontalScrollBar()->value() - x();
        int offset = qBound(4, left + 4, width() - add->width());
        add->move(offset, (height() - add->height()) / 2);
        setIndent(offset);
    }
    void resizeEvent(QResizeEvent *) override { alignButton(); }
    void enterEvent(QEnterEvent *) override { add->show(); }
    void leaveEvent(QEvent *) override { add->setVisible(hasFocus()); }
    void focusInEvent(QFocusEvent *) override { add->show(); }
    void focusOutEvent(QFocusEvent *) override { add->setVisible(underMouse()); }
    void keyPressEvent(QKeyEvent *e) override {
        if (e->key() == Qt::Key_Space || e->key() == Qt::Key_Return)
            add->click();
        else
            QLabel::keyPressEvent(e);
    }
    void paintEvent(QPaintEvent *e) override {
        if (add->isHidden())
            QLabel::paintEvent(e);
    }

  public:
    QPushButton *add;
    SourceTail(QScrollArea *area, bool empty) : scroll(area) {
        setFocusPolicy(Qt::TabFocus);
        setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        if (empty) {
            setText("Hover to add");
            setForegroundRole(QPalette::PlaceholderText);
        }
        add = new QPushButton("Add Source", this);
        add->setFocusPolicy(Qt::NoFocus);
        add->hide();
        add->adjustSize();
        setMinimumSize(add->size() + QSize(8, 0));
        connect(scroll->horizontalScrollBar(), &QScrollBar::valueChanged, this, [this] { alignButton(); });
    }
};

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
    button->setFixedWidth(28);
    button->setAccessibleName(name + " options");
    button->setToolTip(button->accessibleName());
    return button;
}
QLabel *caption(QBoxLayout *layout, const QString &text, int width) {
    auto *name = new QLabel;
    name->setTextFormat(Qt::PlainText);
    name->setAttribute(Qt::WA_TransparentForMouseEvents);
    name->setText(name->fontMetrics().elidedText(text, Qt::ElideRight, width));
    layout->addWidget(name, 1);
    return name;
}
QVBoxLayout *content(QScrollArea *scroll) {
    auto *body = new QWidget;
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
    caption(body, name, picture->width())->setAlignment(Qt::AlignCenter);
    btn->setFixedSize(body->sizeHint());
    return picture;
}

bool isMovie(const QString &path) {
    static const QStringList video{"mp4", "mov", "mkv", "m4v", "avi", "webm"};
    return video.contains(QFileInfo(path).suffix().toLower());
}
const Bus *bus(const Stack &s, int id) {
    if (id < 0)
        return nullptr;
    return id == s.live ? &s.program : &s.preview;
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
    layouts = panel("Save Layout");
    layers = panel("Add Layer");
    layouts.root->setObjectName("plate-layouts");
    layers.root->setObjectName("plate-layers");
    mode = static_cast<QAction *>(obs_frontend_add_tools_menu_qaction("Plate Mode"));
    if (!mode)
        return;
    mode->setObjectName("plateMode");
    mode->setCheckable(true);
    connect(mode, &QAction::toggled, this, &Surface::setMode);
    thumbnailLabel = new QLabel("Thumbnails");
    thumbnailSize = new QSlider(Qt::Horizontal);
    thumbnailSize->setRange(Stack::minScale, Stack::maxScale);
    thumbnailSize->setMaximumWidth(150);
    thumbnailSize->setPageStep(1);
    thumbnailSize->setObjectName("thumbnailSize");
    thumbnailSize->setAccessibleName("Thumbnail size");
    thumbnailSize->setToolTip("Resize shot thumbnails in Plate Layers");
    thumbnailLabel->setBuddy(thumbnailSize);
    layers.bar->addWidget(thumbnailLabel);
    layers.bar->addWidget(thumbnailSize, 2);
    connect(thumbnailSize, &QSlider::valueChanged, this, [this](int scale) {
        if (!mix)
            return;
        mix->state.thumbnailScale = scale;
        draw();
        obs_frontend_save();
    });
    layers.add->setObjectName("addLayer");
    returnScene = new QPushButton("Preview Original");
    returnScene->setObjectName("returnScene");
    returnScene->setToolTip("Stage your previous OBS scene. Use Transition to take it.");
    layouts.bar->addWidget(returnScene);
    connect(returnScene, &QPushButton::clicked, this, [this] {
        if (mix) {
            mix->leave();
            draw();
        }
    });
    layouts.add->setObjectName("saveLayout");
    connect(layers.add, &QPushButton::clicked, this, [this] {
        ask("Layer name", {}, [this](QString n) {
            stage([&](Stack &s) { s.layers.prepend(Layer{n}); });
            reveal(layers.scroll, "sourceTail0");
        });
    });
    connect(layouts.add, &QPushButton::clicked, this, [this] {
        ask("Layout name", {}, [this](QString n) {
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
void Surface::arrangeFooter() {
    int minimum = layouts.add->sizeHint().width() + returnScene->sizeHint().width() + 20;
    layouts.bar->setDirection(!returnScene->isHidden() && layouts.root->width() < minimum
                                  ? QBoxLayout::TopToBottom
                                  : QBoxLayout::LeftToRight);
}
// Do not take ownership of OBS's scene list or source model. They must
// remain connected to the canvas and retain their original QObject parents.
bool Surface::eventFilter(QObject *object, QEvent *event) {
    if ((event->type() == QEvent::Enter || event->type() == QEvent::FocusIn) &&
        object->objectName().startsWith("sourceTail") &&
        (!mix || mix->route.busy || !layers.add->isEnabled()))
        return true;
    if (object == layouts.root && event->type() == QEvent::Resize)
        arrangeFooter();
    if (mix && mix->route.busy &&
        (qobject_cast<QAbstractButton *>(object) || object->property("plateLayerId").isValid()) &&
        (event->type() == QEvent::MouseButtonPress || event->type() == QEvent::MouseButtonDblClick ||
         event->type() == QEvent::KeyPress || event->type() == QEvent::ContextMenu))
        return true;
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
        if (!mix->editable() || !unavailable.isEmpty() || (!paths.isEmpty() && paths.size() != urls.size())) {
            if (event->type() != QEvent::DragMove)
                QToolTip::showText(
                    pos,
                    mix->editable()
                        ? "Drop images and video separately from other files."
                        : "Set up an editable Studio Mode Preview in Plate Layers before dropping files.",
                    layers.root);
            drop->ignore();
            return true;
        }
        if (paths.isEmpty())
            return false; // Native OBS media handling keeps the input's audio.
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
        if (mix && unavailable.isEmpty() && (!mix->state.scenes[0].isEmpty() || !mix->state.layers.isEmpty()))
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
        QMessageBox::warning(main, "Plate Mode", "Could not locate both OBS Scenes and Sources panels.");
        return;
    }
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
    main->installEventFilter(this);
    layers.root->installEventFilter(this);
    layouts.root->installEventFilter(this);
    attach(layouts, scenes, "Plate Layouts");
    attach(layers, sources, "Plate Layers");
    mix = std::make_unique<Mixer>();
    if (!saved.isEmpty() && !mix->state.load(saved, canvas()))
        unavailable = saved;
    else {
        mix->initialize();
        message = mix->error;
    }
    draw();
    timer.start(125);
}
Surface::~Surface() {
    detach();
    delete layers.root.data();
    delete layouts.root.data();
    delete mode.data();
}
void Surface::detach() {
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
    message.clear();
    cache.clear();
    thumbnails.clear();
    unavailable.clear();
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
    if (!unavailable.isEmpty())
        return unavailable;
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
    if (mix->route.busy)
        return;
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
        auto frames = monitor->poll();
        for (auto it = frames.cbegin(); it != frames.cend(); ++it) {
            auto &old = cache[it.key()];
            if (old.sourceSize == it->sourceSize && old.pixels == it->pixels)
                continue;
            old = it.value();
            for (auto &tile : thumbnails)
                if (tile.key == it.key())
                    updatePicture(tile);
        }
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
    auto sample = cache.value(tile.key);
    if (!sample.sourceSize.isEmpty()) {
        auto placement = mix->placement(tile.choice, sample.sourceSize);
        const auto &r = placement.pixels;
        if (!r.isEmpty()) {
            p.setRenderHint(QPainter::SmoothPixmapTransform);
            p.scale(double(size.width()) / videoSize.width(), double(size.height()) / videoSize.height());
            p.setTransform(placement.matrix, true);
            double sx = double(sample.pixels.width()) / sample.sourceSize.width();
            double sy = double(sample.pixels.height()) / sample.sourceSize.height();
            p.drawImage(QRectF(QPointF(), r.size()), sample.pixels,
                        QRectF(r.x() * sx, r.y() * sy, r.width() * sx, r.height() * sy));
        }
    }
    p.end();
    tile.picture->setPixmap(pix);
}
void Surface::stage(const std::function<void(Stack &)> &edit) {
    if (!mix || !unavailable.isEmpty() || mix->route.busy)
        return;
    message = mix->stage(edit) ? mix->error : "Preview unavailable. Check Studio Mode and the transition.";
    draw();
}
void Surface::editLayer(QString id, const std::function<void(Layer &, Cue &)> &edit) {
    stage([&](Stack &s) {
        for (auto &l : s.layers)
            if (l.id == id)
                edit(l, s.preview[id]);
    });
}
void Surface::reorder(int bank, const QString &layer, int from, int to) {
    if (!mix)
        return;
    // A hotkey can start a transition between mouse press and release.
    if (mix->sync() || !mix->editable() || mix->route.preview != bank || !unavailable.isEmpty()) {
        draw();
        return;
    }
    if (layer.isEmpty()) {
        stage([=](Stack &s) { s.layers.move(from, to); });
    } else {
        // Shot order is presentation only. Keep the native item selection intact.
        const auto row = mix->state.order().indexOf(layer);
        if (row < 0)
            return;
        mix->state.layers[row].choices.move(from, to);
        draw();
    }
    obs_frontend_save();
}
void Surface::draw() {
    if (!layers.root || !layouts.root || !mix || (configured && mix->route.busy))
        return;
    configured = mix->ready();
    videoSize = canvas();
    thumbnails.clear();
    auto *rows = content(layers.scroll), *list = content(layouts.scroll);
    const auto &s = mix->state;
    auto r = mix->route;
    bool enabled = mix->editable() && unavailable.isEmpty();
    layers.add->setVisible(configured);
    layouts.add->setVisible(configured);
    layers.add->setEnabled(enabled);
    {
        QSignalBlocker block(thumbnailSize);
        thumbnailSize->setValue(s.thumbnailScale);
        thumbnailSize->setAccessibleDescription(
            QString("%1 × %2 pixels").arg(16 * s.thumbnailScale).arg(9 * s.thumbnailScale));
    }
    const bool hasLayers = !s.memory().isEmpty();
    const bool held = std::any_of(s.layers.begin(), s.layers.end(),
                                  [](const Layer &l) { return l.independent && !l.choices.isEmpty(); });
    thumbnailSize->setVisible(hasLayers || held);
    thumbnailLabel->setVisible(hasLayers || held);
    layouts.add->setEnabled(enabled && hasLayers);
    QString info = message;
    layers.status->setObjectName("plateStatus");
    layers.status->setTextFormat(Qt::PlainText);
    layouts.status->setTextFormat(Qt::PlainText);
    if (!unavailable.isEmpty())
        info = "Cannot read this Plate version. Turn off Plate Mode and check for an update. Your data is "
               "unchanged.";
    else if (!mix->conflict.isEmpty())
        info = mix->conflict + " Check Sources with Plate Mode off.";
    else if (!mix->missingNative.isEmpty())
        info = "Only on Program: " + mix->missingNative + ". Restore in Preview before taking.";
    else if (!mix->warning.isEmpty())
        info = mix->warning;
    else if (!r.studio)
        info = "Use Studio Mode to stage changes before taking them live.";
    else if (!r.duplicate)
        info = "In Studio Mode options, enable Duplicate Scene before staging.";
    else if (r.copies)
        info = "Turn off Duplicate Sources in Studio Mode options and restart OBS before staging.";
    else if (!configured)
        info = "Set up two OBS scenes for Preview and Program. Your current scene stays on air.";
    else if (!enabled)
        info = "Start Plate in Preview to edit layers.";
    else if (!mix->nativeWarning.isEmpty())
        info = mix->nativeWarning;
    else if (s.layers.isEmpty())
        info = "Drop an image or video here, or start with Add Layer.";
    layers.status->setText(info);
    layers.status->setVisible(!info.isEmpty());
    QString hint = unavailable.isEmpty() ? mix->warning : info;
    if (hint.isEmpty()) {
        if (!enabled)
            hint = "Start in Plate Layers.";
        else if (!hasLayers && !held)
            hint = "Add sources in Plate Layers, then save Preview as a layout.";
        else if (!hasLayers)
            hint = "Choose which held layers to include in layouts.";
        else if (s.presets.isEmpty())
            hint = "Save the current tile selections. Click a layout to recall them in Preview.";
    }
    layouts.status->setText(hint);
    layouts.status->setVisible(!hint.isEmpty());
    if (enabled && !hasLayers && held) {
        auto *choose = new QPushButton("Choose Layers…");
        list->addWidget(choose);
        connect(choose, &QPushButton::clicked, this, &Surface::chooseLayers);
    }
    if (!layers.root->isVisible() && unavailable.isEmpty()) {
        auto *open = new QPushButton("Show Layers");
        list->addWidget(open);
        connect(open, &QPushButton::clicked, this, [this] {
            if (auto *dock = qobject_cast<QDockWidget *>(layers.root->parentWidget())) {
                dock->show();
                dock->raise();
            }
        });
    }
    if (!r.studio && unavailable.isEmpty()) {
        auto *studio = new QPushButton("Enable Studio Mode");
        studio->setObjectName("enableStudio");
        rows->addWidget(studio, 0, Qt::AlignLeft);
        connect(studio, &QPushButton::clicked, this, [] { obs_frontend_set_preview_program_mode(true); });
    } else if (!mix->missingNative.isEmpty() && mix->conflict.isEmpty() && unavailable.isEmpty()) {
        auto *recover = new QPushButton("Restore in Preview");
        recover->setObjectName("restoreNative");
        rows->addWidget(recover, 0, Qt::AlignLeft);
        connect(recover, &QPushButton::clicked, this, [this] {
            if (mix) {
                mix->restoreNative();
                draw();
            }
        });
    } else if ((!configured || (!enabled && !r.busy)) && unavailable.isEmpty() && mix->conflict.isEmpty()) {
        auto *create = new QPushButton(configured ? "Start Plate Preview" : "Set Up Plate");
        create->setObjectName("setup");
        create->setEnabled(r.duplicate && !r.copies && !r.busy);
        rows->addWidget(create, 0, Qt::AlignLeft);
        connect(create, &QPushButton::clicked, this, [this] {
            if (mix) {
                mix->setup();
                message = mix->error;
                draw();
            }
        });
    }
    returnScene->setVisible(enabled && r.program >= 0 && mix->canReturn());
    arrangeFooter();
    auto *preview = bus(s, r.preview), *program = bus(s, r.program);
    const auto &draft = s.fresh ? s.program : s.preview;
    auto *body = rows->parentWidget();
    Reorder *order = nullptr;
    if (enabled && s.layers.size() > 1)
        order = new Reorder(body, layers.scroll, Qt::Vertical,
                            [this, bank = r.preview](int from, int to) { reorder(bank, {}, from, to); });
    for (int row = 0; row < s.layers.size(); ++row) {
        const auto &l = s.layers.at(row);
        const auto id = l.id;
        const auto cue = draft.value(id);
        auto *line = new QHBoxLayout;
        line->setSpacing(4);
        auto *group = new QVBoxLayout;
        group->setSpacing(2);
        group->addLayout(line);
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
        grip->setAccessibleName(l.name + " layer options");
        grip->setToolTip(l.name + (l.independent ? " · Held across layouts" : " · Included in layouts") +
                         "\nRight-click for layer options" + (order ? " · Drag to reorder" : ""));
        grip->setObjectName("layerGrip" + QString::number(row));
        grip->setProperty("plateLayerId", id);
        grip->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(grip, &QWidget::customContextMenuRequested, this,
                [=](QPoint pt) { layerMenu(id, grip->mapToGlobal(pt)); });
        if (order)
            order->add(grip);
        grip->installEventFilter(this);
        line->addWidget(grip);
        const auto next = preview ? preview->value(id) : cue;
        const auto live = program ? program->value(id) : Cue{};
        const auto staged = next.visible ? next.choice : QString{};
        const auto onAir = live.visible ? live.choice : QString{};
        if (l.collapsed) {
            auto summary = [&](const QString &key) {
                auto *choice = l.find(key);
                auto name = choice ? choice->name : QString("Clear");
                auto *label = new Tally<QLabel>(name, preview && key == staged, program && key == onAir);
                label->setObjectName("summary" + QString::number(row));
                label->setTextFormat(Qt::PlainText);
                label->setText(label->fontMetrics().elidedText(name, Qt::ElideRight, 104));
                label->setAlignment(Qt::AlignCenter);
                label->setMinimumHeight(label->fontMetrics().height() + 8);
                label->setFixedWidth(label->fontMetrics().horizontalAdvance(label->text()) + 20);
                line->addWidget(label);
            };
            summary(staged);
            if (program && onAir != staged)
                summary(onAir);
            line->addStretch();
            continue;
        }
        auto *clear = new Tally<QToolButton>("Clear " + l.name, preview && staged.isEmpty(),
                                             program && onAir.isEmpty(), true);
        clear->setObjectName("clearLayer" + QString::number(row));
        auto *icon = tileFace(clear, "Clear", s.thumbnailScale);
        icon->setPixmap(clearIcon(icon->size()));
        line->addWidget(clear);
        connect(clear, &QToolButton::clicked, this,
                [this, id] { editLayer(id, [](Layer &, Cue &next) { next.visible = false; }); });
        Reorder *shots = nullptr;
        if (enabled && l.choices.size() > 1)
            shots =
                new Reorder(body, layers.scroll, Qt::Horizontal,
                            [this, id, bank = r.preview](int from, int to) { reorder(bank, id, from, to); });
        for (const auto &choice : l.choices) {
            const auto key = choice.source.isEmpty() ? choice.asset() : choice.source;
            auto *btn = new Tally<QToolButton>(choice.name, preview && staged == choice.id,
                                               program && onAir == choice.id);
            btn->setObjectName(QString("shot%1_%2").arg(row).arg(choice.id));

            if (auto src = mix->choices().value(choice.id)) {
                QString source = obs_source_get_name(src);
                if (source != choice.name)
                    btn->setToolTip(btn->toolTip() + " · Source: " + source);
                if (obs_source_get_output_flags(src) & (OBS_SOURCE_AUDIO | OBS_SOURCE_SUBMIX))
                    btn->setToolTip(
                        btn->toolTip() +
                        (choice.nativeAudio
                             ? " · Audio uses shared OBS mixer settings"
                             : " · Legacy video only. Use Add Existing Source to include OBS audio."));
            }
            if (shots) {
                btn->setToolTip(btn->toolTip() + " · Drag to reorder tiles");
                shots->add(btn);
            }
            btn->setToolTip(btn->toolTip() + " · Right-click for tile options");
            auto *picture = tileFace(btn, choice.name, s.thumbnailScale);
            thumbnails.append({key, choice.id, picture});
            updatePicture(thumbnails.last());
            line->addWidget(btn);
            connect(btn, &QToolButton::clicked, this, [this, id, choiceId = choice.id] {
                editLayer(id, [&](Layer &l, Cue &c) {
                    if (auto *ch = l.find(choiceId))
                        c.frame = ch->frame;
                    c.choice = choiceId;
                    c.visible = true;
                });
                if (mix)
                    mix->select(choiceId);
            });
            btn->setContextMenuPolicy(Qt::CustomContextMenu);
            connect(btn, &QWidget::customContextMenuRequested, this,
                    [=, key = choice.id](QPoint pt) { tileMenu(id, btn->mapToGlobal(pt), key); });
        }
        auto *tail = new SourceTail(layers.scroll, enabled && l.choices.isEmpty());
        tail->setObjectName("sourceTail" + QString::number(row));
        tail->setEnabled(enabled);
        tail->installEventFilter(this);
        tail->setAccessibleName("Add Source to " + l.name);
        auto *add = tail->add;
        add->setObjectName("addSource" + QString::number(row));
        add->setAccessibleName(tail->accessibleName());
        connect(add, &QPushButton::clicked, this,
                [=] { sourceMenu(id, add->mapToGlobal(add->rect().bottomLeft())); });
        line->addWidget(tail, 1);
    }
    layers.scroll->setWidget(rows->parentWidget());
    if (configured && !enabled) {
        for (auto *b : layers.scroll->widget()->findChildren<QAbstractButton *>())
            if (b->objectName() != "setup" && b->objectName() != "restoreNative" &&
                b->objectName() != "enableStudio")
                b->setEnabled(false);
    }
    if (monitor)
        monitor->update(*mix);
    auto *grid = s.presets.isEmpty() ? nullptr : new LayoutGrid;
    if (grid)
        list->addWidget(grid);
    for (int i = 0; i < s.presets.size(); ++i) {
        auto &preset = s.presets.at(i);
        const auto active = s.included(preset.layout);
        auto *btn = new Tally<QPushButton>(preset.name, preview && s.matches(preset.layout, *preview),
                                           program && s.matches(preset.layout, *program));
        auto *body = new QHBoxLayout(btn);
        body->setContentsMargins(12, 3, 5, 3);
        btn->setObjectName("layout" + QString::number(i));
        btn->setEnabled(enabled && !active.isEmpty());
        body->addWidget(new LayoutName(preset.name), 1);
        auto *options = optionsButton(preset.name);
        if (active.isEmpty()) {
            // A layout may outlive its last layer. Keep management accessible.
            auto *cell = new QWidget;
            auto *row = new QHBoxLayout(cell);
            row->setContentsMargins(0, 0, 0, 0);
            row->addWidget(btn, 1);
            row->addWidget(options);
            options->setEnabled(enabled);
            grid->add(cell);
        } else {
            grid->add(btn);
            body->addWidget(options);
        }
        connect(options, &QPushButton::clicked, this,
                [=] { presetMenu(i, options->mapToGlobal(options->rect().bottomLeft())); });
        if (active.isEmpty())
            btn->setToolTip("None of this layout’s saved layers are included.");
        connect(btn, &QPushButton::clicked, this,
                [this, m = preset.layout] { stage([&](Stack &s) { s.recall(m); }); });
        btn->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(btn, &QWidget::customContextMenuRequested, this,
                [=](QPoint pt) { presetMenu(i, btn->mapToGlobal(pt)); });
    }
    layouts.scroll->setWidget(list->parentWidget());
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
    if (!names.isEmpty()) {
        auto *reuse = m->addAction("Add Existing Source…", this, [=] {
            auto *d = new QInputDialog(layers.root);
            editor = d;
            d->setAttribute(Qt::WA_DeleteOnClose);
            d->setWindowTitle("Add Existing Source");
            d->setLabelText("Choose a source. Properties, filters and audio are shared.");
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
    m->setToolTipsVisible(true);
    auto selected = s.preview.value(id);
    if (auto *ch = s.layers.at(i).find(choice)) {
        const bool staged = selected.visible && choice == selected.choice;
        menuAction(m, "geometry", staged ? "Edit Transform…" : "Edit Transform (select in Preview)", [=] {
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
        auto *duplicate = menuAction(m, "duplicate", "Duplicate Tile…", [=, label = ch->name] {
            ask("New tile name (same source, separate framing)", label + " copy", [=](QString n) {
                editLayer(id, [&](Layer &l, Cue &cue) {
                    if (auto *base = l.find(choice)) {
                        auto copy = base->duplicate(n);
                        l.choices << copy;
                        l.collapsed = false;
                        cue = {copy.id, true, copy.frame};
                    }
                });
                selectNewTile(id);
            });
        });
        duplicate->setToolTip("Reuse this OBS source with separate positioning and crop.");
        menuAction(m, "renameTile", "Rename Tile…", [=, label = ch->name] {
            ask("Tile name", label, [=](QString n) {
                editLayer(id, [&](Layer &l, Cue &) {
                    for (auto &c : l.choices)
                        if (c.id == choice)
                            c.name = n;
                });
            });
        });
        const bool live = s.program.value(id).visible && s.program.value(id).choice == choice;
        QString layout;
        for (const auto &p : s.presets)
            if (p.layout.value(id) == choice) {
                layout = p.name;
                break;
            }
        auto *remove = menuAction(m, "removeChoice", "Remove Tile…", [=, label = ch->name] {
            confirmRemoval("Remove tile “" + label + "” from this layer?", [=](Stack &stack) {
                for (auto &l : stack.layers)
                    if (l.id == id) {
                        if (stack.program.value(id).visible && stack.program.value(id).choice == choice)
                            return;
                        l.choices.removeIf([&](auto &c) { return c.id == choice; });
                        if (stack.preview.value(id).choice == choice)
                            stack.preview.remove(id);
                    }
            });
        });
        if (live || !layout.isEmpty()) {
            remove->setEnabled(false);
            remove->setText(live ? "Remove Tile (on Program)" : "Remove Tile (used by layout)");
            remove->setToolTip(live ? "Take this tile off Program first."
                                    : "Update or remove layout “" + layout + "” first.");
        }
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
    // Some OBS styles render addSection as a nameless separator.
    m->addAction(QString(s.layers.at(i).name).replace("&", "&&"))->setEnabled(false);
    m->addSeparator();
    menuAction(m, "collapse", s.layers.at(i).collapsed ? "Expand Layer" : "Collapse Layer", [this, id] {
        if (!mix || !mix->editable())
            return;
        int row = mix->state.order().indexOf(id);
        if (row < 0)
            return;
        auto &layer = mix->state.layers[row];
        layer.collapsed = !layer.collapsed;
        draw();
        obs_frontend_save();
    });
    auto *include = menuAction(m, "include", "Hold Across Layouts", [=] {
        editLayer(id, [](Layer &l, Cue &) { l.independent = !l.independent; });
    });
    include->setCheckable(true);
    include->setChecked(s.layers.at(i).independent);
    m->addSeparator();
    menuAction(m, "rename", "Rename Layer…", [=, name = s.layers.at(i).name] {
        ask("Layer name", name, [=](QString n) { editLayer(id, [&](Layer &l, Cue &) { l.name = n; }); });
    });
    auto move = [=](int by) {
        stage([&](Stack &s) {
            int from = s.order().indexOf(id);
            if (from >= 0 && from + by >= 0 && from + by < s.layers.size())
                s.layers.move(from, from + by);
        });
    };
    menuAction(m, "up", "Move Up", [=] { move(-1); })->setEnabled(i > 0);
    menuAction(m, "down", "Move Down", [=] { move(1); })->setEnabled(i + 1 < s.layers.size());
    menuAction(m, "remove", s.program.value(id).visible ? "Remove Layer (on Program)" : "Remove Layer…",
               [=, label = s.layers.at(i).name] {
                   confirmRemoval("Remove layer “" + label + "” and its tiles from all layouts?",
                                  [=](Stack &s) { s.erase(id); });
               })
        ->setEnabled(!s.program.value(id).visible);
    m->popup(point);
}
void Surface::presetMenu(int i, QPoint point) {
    auto *m = new QMenu(layouts.root);
    m->setAttribute(Qt::WA_DeleteOnClose);
    editor = m;
    m->addAction("Update from Preview", this, [=] {
         stage([&](Stack &s) { s.presets[i].layout = s.memory(); });
     })->setEnabled(!mix->state.memory().isEmpty());
    m->addAction("Rename Layout…", this, [=] {
        ask("Layout name", mix->state.presets.at(i).name,
            [=](QString n) { stage([&](Stack &s) { s.presets[i].name = n; }); });
    });
    m->addAction("Move Up", this, [=] {
         stage([&](Stack &s) { s.presets.move(i, i - 1); });
     })->setEnabled(i > 0);
    m->addAction("Move Down", this, [=] {
         stage([&](Stack &s) { s.presets.move(i, i + 1); });
     })->setEnabled(i + 1 < mix->state.presets.size());
    m->addAction("Remove Layout…", this, [=] {
        confirmRemoval("Remove layout “" + mix->state.presets.at(i).name +
                           "”? Its tiles will stay in Layers.",
                       [=](Stack &s) { s.presets.removeAt(i); });
    });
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
    ask("New source name (" + label + ")", name, [=](QString n) {
        if (!mix)
            return;
        mix->sync();
        if (!mix->editable())
            return;
        OBSSourceAutoRelease existing = obs_get_source_by_name(n.toUtf8());
        if (existing) {
            message = "Name in use. Choose Add Existing Source or enter another name.";
            draw();
            return;
        }
        OBSSourceAutoRelease src = obs_source_create(type.toUtf8(), n.toUtf8(), nullptr, nullptr);
        if (!supported(src)) {
            message = "Could not create “" + n + "”. Check the OBS log for details.";
            draw();
            return;
        }
        Choice choice{n, obs_source_get_uuid(src)};
        addChoice(id, choice);
        if (mix->item(choice.id) && obs_source_configurable(src))
            obs_frontend_open_source_properties(src);
    });
}
void Surface::sourceDialog(QString key, QString action) {
    auto *warning = new QMessageBox(QMessageBox::Warning, "Shared OBS source",
                                    "Source changes apply to every use immediately, including Program. For a "
                                    "staged replacement, create a new source instead.",
                                    QMessageBox::Open | QMessageBox::Cancel, layers.root);
    warning->setDefaultButton(QMessageBox::Cancel);
    warning->setAttribute(Qt::WA_DeleteOnClose);
    editor = warning;
    connect(warning, &QMessageBox::finished, this, [=](int result) {
        if (!mix || result != QMessageBox::Open)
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
    });
    warning->open();
}
void Surface::confirmRemoval(QString question, std::function<void(Stack &)> remove) {
    auto *d = new QMessageBox(QMessageBox::Question, "Plate", question,
                              QMessageBox::Yes | QMessageBox::Cancel, layers.root);
    d->setTextFormat(Qt::PlainText);
    d->button(QMessageBox::Yes)->setText("Remove");
    d->setDefaultButton(QMessageBox::Cancel);
    d->setAttribute(Qt::WA_DeleteOnClose);
    editor = d;
    connect(d, &QMessageBox::finished, this, [this, remove](int answer) {
        if (answer == QMessageBox::Yes)
            stage(remove);
    });
    d->open();
}
void Surface::ask(QString title, QString value, std::function<void(QString)> done) {
    auto *d = new QInputDialog(layers.root);
    editor = d;
    d->setAttribute(Qt::WA_DeleteOnClose);
    d->setWindowTitle("Plate");
    d->setLabelText(title);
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
    stage([&](Stack &s) {
        if (id.isEmpty()) {
            Layer layer{QFileInfo(c.name).completeBaseName()};
            id = layer.id;
            s.layers.prepend(layer);
        }
        const int row = s.order().indexOf(id);
        if (row < 0)
            return;
        auto &l = s.layers[row];
        OBSSourceAutoRelease src = c.source.isEmpty() ? nullptr : obs_get_source_by_uuid(c.source.toUtf8());
        if (!src || !qstrcmp(obs_source_get_unversioned_id(src), "ffmpeg_source")) {
            c.frame.bounds = OBS_BOUNDS_SCALE_INNER;
            c.frame.width = canvas().width();
            c.frame.height = canvas().height();
        } else {
            auto w = obs_source_get_width(src), h = obs_source_get_height(src);
            if (w && h)
                c.frame.sx = c.frame.sy = qMin(float(canvas().width()) / w, float(canvas().height()) / h);
        }
        l.choices << c;
        l.collapsed = false;
        s.preview[id] = {c.id, true, c.frame};
    });
    selectNewTile(id);
}
void Surface::selectNewTile(const QString &layer) {
    if (!mix || !mix->editable())
        return;
    auto choice = mix->state.preview.value(layer).choice;
    mix->select(choice);
    reveal(layers.scroll, QString("shot%1_%2").arg(mix->state.order().indexOf(layer)).arg(choice));
}
void Surface::chooseLayers() {
    if (!mix)
        return;
    auto *d = new QDialog(layouts.root);
    editor = d;
    d->setAttribute(Qt::WA_DeleteOnClose);
    d->setWindowTitle("Layers to recall in layouts");
    auto *v = new QVBoxLayout(d);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    buttons->button(QDialogButtonBox::Ok)->setEnabled(false);
    for (const auto &l : mix->state.layers) {
        auto *check = new QCheckBox(l.name);
        check->setObjectName(l.id);
        v->addWidget(check);
        connect(check, &QCheckBox::toggled, d, [d, buttons] {
            bool any = false;
            for (auto *box : d->findChildren<QCheckBox *>())
                any |= box->isChecked();
            buttons->button(QDialogButtonBox::Ok)->setEnabled(any);
        });
    }
    v->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, d, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, d, &QDialog::reject);
    connect(d, &QDialog::accepted, this, [this, d] {
        stage([&](Stack &s) {
            for (auto &l : s.layers)
                if (auto *check = d->findChild<QCheckBox *>(l.id); check && check->isChecked())
                    l.independent = false;
        });
    });
    d->open();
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
        if (!source || (!movie && (!obs_source_get_width(source) || !obs_source_get_height(source)))) {
            message = "Cannot open “" + file.fileName() + "”. Check the file and format.";
            draw();
            continue;
        }
        Choice c{obs_source_get_name(source), obs_source_get_uuid(source)};
        addChoice(target, c);
    }
    obs_frontend_save();
}
} // namespace plate
